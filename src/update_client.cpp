#include "update_client.hpp"
#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>
#include <shlobj.h>
#include <winhttp.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>

namespace host {
namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;
constexpr std::string_view repo = "https://github.com/pcwl049/mfo/releases/download/";
constexpr std::uint64_t max_installer = 512ull * 1024 * 1024;
constexpr size_t max_metadata = 2 * 1024 * 1024;
constexpr size_t max_feed = 4096;

[[noreturn]] void error(const std::string& operation, DWORD code = GetLastError()) {
    throw std::runtime_error(operation + " (Windows " + std::to_string(code) + ")");
}
void check_stop(std::stop_token stop) {
    if (stop.stop_requested()) throw std::runtime_error("已取消更新操作");
}
std::array<unsigned, 3> version_parts(std::string_view version) {
    if (version.starts_with('v')) version.remove_prefix(1);
    std::array<unsigned, 3> parts{};
    for (size_t i = 0; i < parts.size(); ++i) {
        auto dot = version.find('.');
        auto part = version.substr(0, dot);
        auto [end, ec] = std::from_chars(part.data(), part.data() + part.size(), parts[i]);
        if (part.empty() || (part.size() > 1 && part.starts_with('0')) || ec != std::errc{} ||
            end != part.data() + part.size() || (i == 2) != (dot == version.npos))
            throw std::runtime_error("版本号必须为 x.y.z");
        if (dot != version.npos) version.remove_prefix(dot + 1);
    }
    return parts;
}
std::string asset_name(std::string_view version) {
    return "MFO-Setup-" + std::string(version) + "-x64.exe";
}
bool hex_digit(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }
void validate_asset(const ReleaseInfo& info) {
    version_parts(info.version);
    if (info.version.starts_with('v') || (info.tag != info.version && info.tag != "v" + info.version) ||
        info.asset_name != asset_name(info.version) ||
        info.download_url != std::string(repo) + info.tag + "/" + info.asset_name)
        throw std::runtime_error("安装包路径与 pcwl049/mfo 的发布版本不匹配");
    if (!info.size || info.size > max_installer) throw std::runtime_error("安装包大小无效或超过 512 MiB");
    if (info.sha256.size() != 64 || !std::ranges::all_of(info.sha256, hex_digit))
        throw std::runtime_error("GitHub 发布未提供有效的 SHA-256 安装包摘要");
}

struct HttpCloser { void operator()(void* p) const noexcept { WinHttpCloseHandle(p); } };
using Http = std::unique_ptr<void, HttpCloser>;
Http http(HINTERNET handle) {
    if (!handle) error("打开更新服务 HTTPS 连接失败，请检查网络或系统代理");
    return Http(handle);
}
struct Response { Http connection, request; DWORD status{}; };
struct GitHubHttp {
    Http session = http(WinHttpOpen(L"MFO-Windows-Updater/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    GitHubHttp() {
        if (!WinHttpSetTimeouts(session.get(), 5000, 6000, 8000, 8000)) error("设置更新连接超时失败");
    }
    Response get(const std::wstring& url, const wchar_t* headers, std::stop_token stop) {
        check_stop(stop);
        if (url.size() > 16000 || std::ranges::any_of(url, [](wchar_t c) { return c <= 32 || c >= 127 || c == L'\\' || c == L'#'; }))
            throw std::runtime_error("无效的 HTTPS 更新地址");
        URL_COMPONENTS uri{};
        uri.dwStructSize = sizeof(uri);
        uri.dwHostNameLength = uri.dwUrlPathLength = uri.dwExtraInfoLength =
            uri.dwUserNameLength = uri.dwPasswordLength = static_cast<DWORD>(-1);
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uri) || uri.nScheme != INTERNET_SCHEME_HTTPS ||
            uri.nPort != INTERNET_DEFAULT_HTTPS_PORT || uri.dwUserNameLength || uri.dwPasswordLength)
            throw std::runtime_error("更新链接必须使用无凭据的 HTTPS 地址");
        std::wstring hostname(uri.lpszHostName, uri.dwHostNameLength);
        std::wstring target(uri.lpszUrlPath, uri.dwUrlPathLength);
        if (uri.dwExtraInfoLength) target.append(uri.lpszExtraInfo, uri.dwExtraInfoLength);
        auto conn = http(WinHttpConnect(session.get(), hostname.c_str(), uri.nPort, 0));
        auto req = http(WinHttpOpenRequest(conn.get(), L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_ESCAPE_DISABLE));
        DWORD disabled = WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
        if (!WinHttpSetOption(req.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)))
            error("设置更新请求失败");
        if (!WinHttpSendRequest(req.get(), headers, static_cast<DWORD>(-1), nullptr, 0, 0, 0) ||
            !WinHttpReceiveResponse(req.get(), nullptr))
            error("无法连接更新服务，请检查网络或系统代理");
        DWORD status{}, bytes = sizeof(status);
        if (!WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &bytes, WINHTTP_NO_HEADER_INDEX))
            error("无法读取更新服务响应");
        return {std::move(conn), std::move(req), status};
    }
};
std::optional<std::wstring> header(HINTERNET req, DWORD what) {
    DWORD size{};
    WinHttpQueryHeaders(req, what, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size, WINHTTP_NO_HEADER_INDEX);
    const auto result = GetLastError();
    if (result == ERROR_WINHTTP_HEADER_NOT_FOUND) return {};
    if (result != ERROR_INSUFFICIENT_BUFFER || !size || size > 32768)
        throw std::runtime_error("GitHub 响应头无效或过长");
    std::wstring text(size / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(req, what, WINHTTP_HEADER_NAME_BY_INDEX, text.data(), &size, WINHTTP_NO_HEADER_INDEX))
        error("无法读取更新服务响应头");
    text.resize(size / sizeof(wchar_t));
    return text;
}
void require_ok(DWORD status, bool metadata) {
    if (status == HTTP_STATUS_OK) return;
    if (status == 404 && metadata) throw std::runtime_error("GitHub 上未找到 pcwl049/mfo 的公开稳定版本（HTTP 404）");
    if (status == 403 || status == 429) throw std::runtime_error("GitHub 限制了此次请求，请稍后重试（HTTP " + std::to_string(status) + "）");
    throw std::runtime_error("GitHub 请求失败（HTTP " + std::to_string(status) + "）");
}
size_t read_http(HINTERNET request, std::span<std::uint8_t> chunk) {
    DWORD n{};
    if (!WinHttpReadData(request, chunk.data(), static_cast<DWORD>(chunk.size()), &n))
        error("读取更新数据失败，请重试");
    return n;
}
std::string read_metadata(HINTERNET request, size_t limit, std::stop_token stop) {
    const auto deadline = std::chrono::steady_clock::now() + 20s;
    std::array<std::uint8_t, 8192> buffer;
    std::string body;
    for (;;) {
        check_stop(stop);
        const auto n = read_http(request, buffer);
        if (!n) return body;
        if (n > limit - body.size() || std::chrono::steady_clock::now() > deadline)
            throw std::runtime_error("更新服务响应过大或超时");
        body.append(reinterpret_cast<const char*>(buffer.data()), n);
    }
}

Response asset_response(GitHubHttp& client, const ReleaseInfo& release, std::stop_token stop) {
    std::wstring origin(release.download_url.begin(), release.download_url.end());
    auto url = origin;
    for (int hops = 0; hops <= 4; ++hops) {
        auto response = client.get(url, L"Accept: application/octet-stream\r\n", stop);
        if (response.status != 301 && response.status != 302 && response.status != 303 &&
            response.status != 307 && response.status != 308) {
            require_ok(response.status, false);
            return response;
        }
        auto next = header(response.request.get(), WINHTTP_QUERY_LOCATION);
        if (!next || (*next != origin && !next->starts_with(L"https://release-assets.githubusercontent.com/") &&
                      !next->starts_with(L"https://objects.githubusercontent.com/")))
            throw std::runtime_error("安装包重定向到了未经认可的地址");
        url = std::move(*next);
    }
    throw std::runtime_error("GitHub 安装包重定向次数过多");
}

struct HandleCloser { void operator()(void* h) const noexcept { CloseHandle(h); } };
using Handle = std::unique_ptr<void, HandleCloser>;
Handle open_dir(const fs::path& path) {
    auto h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) error("无法打开更新缓存目录");
    Handle dir(h);
    FILE_ATTRIBUTE_TAG_INFO info{};
    if (!GetFileInformationByHandleEx(h, FileAttributeTagInfo, &info, sizeof(info))) error("无法检查更新缓存目录");
    if ((info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        throw std::runtime_error("更新缓存路径含有重解析点或非目录项");
    return dir;
}
std::vector<Handle> pin_cache(const fs::path& appdata) {
    if (!appdata.is_absolute() || appdata.native().starts_with(L"\\\\") || appdata != appdata.lexically_normal())
        throw std::runtime_error("更新缓存需要本机绝对路径");
    fs::path path = appdata.root_path();
    std::vector<Handle> pins;
    pins.push_back(open_dir(path));
    for (const auto& component : appdata.relative_path()) {
        path /= component;
        pins.push_back(open_dir(path));
    }
    for (const auto* component : {L"MFO", L"updates"}) {
        path /= component;
        if (!CreateDirectoryW(path.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
            error("无法创建更新缓存");
        pins.push_back(open_dir(path));
    }
    return pins;
}
struct LocalFreeDeleter { void operator()(void* p) const noexcept { LocalFree(p); } };
using Local = std::unique_ptr<void, LocalFreeDeleter>;
Local private_security() {
    HANDLE raw{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) error("无法读取当前 Windows 用户");
    Handle token(raw);
    DWORD size{};
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
    if (!size) error("无法读取当前 Windows 用户");
    std::vector<BYTE> buffer(size);
    if (!GetTokenInformation(token.get(), TokenUser, buffer.data(), size, &size)) error("无法读取当前 Windows 用户");
    LPWSTR text{};
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid, &text))
        error("无法设置私有更新目录");
    Local sid(text);
    std::wstring descriptor = L"O:" + std::wstring(text) + L"D:P(A;OICI;FA;;;" + text + L")(A;OICI;FA;;;SY)";
    PSECURITY_DESCRIPTOR sd{};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(descriptor.c_str(), SDDL_REVISION_1, &sd, nullptr))
        error("无法设置更新目录权限");
    return Local(sd);
}
std::string hex(std::span<const std::uint8_t> bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(2 * bytes.size());
    for (auto b : bytes) { out.push_back(digits[b >> 4]); out.push_back(digits[b & 15]); }
    return out;
}
struct Staging {
    fs::path dir, part;
    bool promoted = false;
    ~Staging() {
        if (!promoted) {
            if (!part.empty()) DeleteFileW(part.c_str());
            if (!dir.empty()) RemoveDirectoryW(dir.c_str());
        }
    }
};
struct Sha256 {
    BCRYPT_HASH_HANDLE handle{};
    Sha256() {
        if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &handle, nullptr, 0, nullptr, 0, 0) < 0)
            throw std::runtime_error("无法初始化 SHA-256");
    }
    ~Sha256() { BCryptDestroyHash(handle); }
    void add(std::span<std::uint8_t> bytes) {
        if (BCryptHashData(handle, bytes.data(), static_cast<ULONG>(bytes.size()), 0) < 0)
            throw std::runtime_error("无法计算 SHA-256");
    }
    std::string finish() {
        std::array<UCHAR, 32> result;
        if (BCryptFinishHash(handle, result.data(), static_cast<ULONG>(result.size()), 0) < 0)
            throw std::runtime_error("无法校验 SHA-256");
        return hex(result);
    }
};
void rename_verified(HANDLE handle, const fs::path& final) {
    auto bytes = static_cast<DWORD>(final.native().size() * sizeof(wchar_t));
    std::vector<BYTE> buffer(sizeof(FILE_RENAME_INFO) + bytes);
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
    rename->FileNameLength = bytes;
    std::memcpy(rename->FileName, final.c_str(), bytes);
    if (!SetFileInformationByHandle(handle, FileRenameInfo, rename, static_cast<DWORD>(buffer.size())))
        error("无法保存已校验的安装包");
}
} // namespace

namespace update_detail {
std::optional<std::string> candidate_version(std::string_view json, std::string_view current_version) {
    if (json.size() > max_feed) throw std::runtime_error("更新公告过大");
    size_t keys = 0;
    using Json = nlohmann::json;
    const auto doc = Json::parse(json, [&keys](int depth, Json::parse_event_t event, Json&) {
        if (depth > 1) throw std::runtime_error("更新公告包含嵌套数据");
        if (event == Json::parse_event_t::key) ++keys;
        return true;
    }, false);
    if (!doc.is_object() || keys != 2 || doc.size() != 2 || !doc.contains("schema") ||
        !doc["schema"].is_number_integer() || doc["schema"] != 1 || !doc.contains("version"))
        throw std::runtime_error("更新公告格式异常");
    if (doc["version"].is_null()) return std::nullopt;
    if (!doc["version"].is_string()) throw std::runtime_error("更新公告版本号无效");
    const auto version = doc["version"].get<std::string>();
    if (version.starts_with('v')) throw std::runtime_error("更新公告需要 x.y.z 版本号");
    if (version_parts(version) <= version_parts(current_version)) return std::nullopt;
    return version;
}

std::optional<ReleaseInfo> parse_latest(std::string_view json, std::string_view current_version) {
    auto current = version_parts(current_version);
    const auto doc = nlohmann::json::parse(json, [](int depth, auto, auto&) {
        if (depth > 64) throw std::runtime_error("GitHub 发布数据嵌套过深");
        return true;
    });
    if (doc.at("draft").get<bool>() || doc.at("prerelease").get<bool>()) return {};
    ReleaseInfo release;
    release.tag = doc.at("tag_name").get<std::string>();
    auto latest = version_parts(release.tag);
    if (latest <= current) return {};
    release.version = release.tag.starts_with('v') ? release.tag.substr(1) : release.tag;
    release.asset_name = asset_name(release.version);
    const auto& assets = doc.at("assets").get_ref<const nlohmann::json::array_t&>();
    bool found = false;
    for (const auto& asset : assets) {
        if (asset.at("name") != release.asset_name) continue;
        if (found) throw std::runtime_error("GitHub 发布包含重名安装包");
        found = true;
        if (asset.at("state") != "uploaded" || !asset.at("size").is_number_unsigned())
            throw std::runtime_error("GitHub 安装包尚未上传完成或大小无效");
        release.size = asset.at("size").get<std::uint64_t>();
        release.download_url = asset.at("browser_download_url").get<std::string>();
        const auto& digest = asset.at("digest");
        if (!digest.is_string() || !digest.get_ref<const std::string&>().starts_with("sha256:"))
            throw std::runtime_error("GitHub 发布缺少 SHA-256 安装包摘要");
        release.sha256 = digest.get_ref<const std::string&>().substr(7);
    }
    if (!found) throw std::runtime_error("GitHub 发布缺少 " + release.asset_name);
    validate_asset(release);
    return release;
}

fs::path store_verified(const fs::path& appdata, const ReleaseInfo& release, const ReadChunk& read,
                        std::stop_token stop) {
    validate_asset(release);
    check_stop(stop);
    auto parents = pin_cache(appdata);
    auto sd = private_security();
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), sd.get(), FALSE};
    std::array<UCHAR, 16> random;
    if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        throw std::runtime_error("无法生成私有下载目录名");
    auto dir = appdata / L"MFO" / L"updates" / hex(random);
    if (!CreateDirectoryW(dir.c_str(), &security)) error("无法创建私有下载目录");
    Staging stage{dir, dir / L"installer.part"};
    auto pinned = open_dir(dir);
    auto raw = CreateFileW(stage.part.c_str(), GENERIC_WRITE | DELETE, 0, &security, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (raw == INVALID_HANDLE_VALUE) error("无法创建安装包临时文件");
    Handle file(raw);
    Sha256 hash;
    std::array<std::uint8_t, 65536> buffer;
    std::uint64_t received = 0;
    for (;;) {
        check_stop(stop);
        auto n = read(buffer);
        if (!n) break;
        if (n > buffer.size() || n > release.size - received) throw std::runtime_error("安装包超过 GitHub 声明的大小");
        DWORD written{};
        if (!WriteFile(file.get(), buffer.data(), static_cast<DWORD>(n), &written, nullptr) || written != n)
            error("安装包写入缓存失败");
        hash.add(std::span(buffer).first(n));
        received += n;
    }
    if (received != release.size) throw std::runtime_error("安装包长度与 GitHub 发布不符，请重新下载");
    if (hash.finish() != release.sha256) throw std::runtime_error("安装包 SHA-256 校验失败，请重新下载");
    if (!FlushFileBuffers(file.get())) error("安装包缓存刷新失败");
    check_stop(stop);
    auto final = dir / release.asset_name;
    rename_verified(file.get(), final);
    stage.promoted = true;
    return final;
}
} // namespace update_detail

std::optional<ReleaseInfo> check_update(std::string_view current_version, std::stop_token stop) {
    GitHubHttp client;
    constexpr std::wstring_view feed = MFO_UPDATE_FEED_URL;
    std::optional<std::string> candidate;
    std::wstring endpoint = L"https://api.github.com/repos/pcwl049/mfo/releases/latest";
    if (!feed.empty()) {
        auto response = client.get(std::wstring(feed), L"Accept: application/json\r\n", stop);
        if (response.status != HTTP_STATUS_OK)
            throw std::runtime_error("更新服务器请求失败（HTTP " + std::to_string(response.status) + "）");
        candidate = update_detail::candidate_version(read_metadata(response.request.get(), max_feed, stop),
                                                    current_version);
        if (!candidate) return std::nullopt;
        // Only a validated x.y.z may enter this path. All domains, repository
        // identifiers and asset checks remain independent of the feed.
        endpoint = L"https://api.github.com/repos/pcwl049/mfo/releases/tags/v" +
                   std::wstring(candidate->begin(), candidate->end());
    }
    auto response = client.get(endpoint,
        L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n", stop);
    require_ok(response.status, true);
    try {
        auto release = update_detail::parse_latest(read_metadata(response.request.get(), max_metadata, stop),
                                                  current_version);
        if (candidate && (!release || release->tag != "v" + *candidate))
            throw std::runtime_error("更新公告与 GitHub 稳定版发布不一致");
        return release;
    } catch (const nlohmann::json::exception&) {
        throw std::runtime_error("GitHub 发布元数据格式异常");
    }
}

fs::path download_update(const ReleaseInfo& release, std::stop_token stop) {
    validate_asset(release);
    GitHubHttp client;
    auto response = asset_response(client, release, stop);
    if (auto size = header(response.request.get(), WINHTTP_QUERY_CONTENT_LENGTH)) {
        if (*size != std::to_wstring(release.size)) throw std::runtime_error("HTTP 安装包长度与 GitHub 发布不符");
    }
    PWSTR raw{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &raw)))
        throw std::runtime_error("找不到当前用户的本机缓存目录");
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> appdata(raw, &CoTaskMemFree);
    auto deadline = std::chrono::steady_clock::now() + 20min;
    return update_detail::store_verified(fs::path(appdata.get()), release, [&](std::span<std::uint8_t> out) {
        if (std::chrono::steady_clock::now() > deadline) throw std::runtime_error("安装包下载超时");
        return read_http(response.request.get(), out);
    }, stop);
}
} // namespace host
