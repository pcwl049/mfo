#include "network.hpp"

#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <mswsock.h>
#include <winhttp.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>

namespace host {
namespace {

[[noreturn]] void fail(const char* operation, unsigned long code) {
    throw std::runtime_error(std::string(operation) + " failed (" + std::to_string(code) + ")");
}

sockaddr_in loopback(std::uint16_t port) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    return address;
}

struct HttpCloser {
    void operator()(void* handle) const { WinHttpCloseHandle(handle); }
};
using Http = std::unique_ptr<void, HttpCloser>;
Http checked_http(HINTERNET handle) {
    if (!handle) fail("OSCQuery HTTP", GetLastError());
    return Http(handle);
}

struct LocalHttp {
    Http session, connection;
    explicit LocalHttp(std::uint16_t port) {
        if (!port) throw std::invalid_argument("HTTP port must be in 1..65535");
        session = checked_http(WinHttpOpen(L"VRChat OSC Host/1", WINHTTP_ACCESS_TYPE_NO_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!WinHttpSetTimeouts(session.get(), 1000, 1000, 1000, 1500))
            fail("Setting OSCQuery timeouts", GetLastError());
        connection = checked_http(WinHttpConnect(session.get(), L"127.0.0.1", port, 0));
    }
};

nlohmann::json fetch(HINTERNET connection, const wchar_t* path, bool optional = false) {
    auto req = checked_http(WinHttpOpenRequest(connection, L"GET", path, nullptr,
                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
    DWORD disabled = WINHTTP_DISABLE_REDIRECTS;
    if (!WinHttpSetOption(req.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSendRequest(req.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.get(), nullptr))
        fail("OSCQuery request", GetLastError());

    DWORD status{}, length = sizeof(status);
    if (!WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &length, WINHTTP_NO_HEADER_INDEX))
        fail("OSCQuery response headers", GetLastError());
    if (status != HTTP_STATUS_OK && optional) return nullptr;
    if (status != HTTP_STATUS_OK)
        throw std::runtime_error("OSCQuery HTTP status " + std::to_string(status));

    std::string body;
    std::array<char, 8192> chunk;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    for (;;) {
        DWORD count{};
        if (!WinHttpReadData(req.get(), chunk.data(), static_cast<DWORD>(chunk.size()), &count))
            fail("OSCQuery read", GetLastError());
        if (!count) break;
        if (body.size() + count > 4 * 1024 * 1024 || std::chrono::steady_clock::now() > deadline)
            throw std::runtime_error("OSCQuery response exceeded size or time limit");
        body.append(chunk.data(), count);
    }
    return nlohmann::json::parse(body, [](int depth, auto, auto&) {
        if (depth > 128) throw std::runtime_error("OSCQuery tree exceeds depth limit");
        return true;
    });
}

// OSCQuery ?VALUE replies contain one array entry per OSC argument.
nlohmann::json optional_value(HINTERNET connection, const wchar_t* path) {
    const auto response = fetch(connection, path, true);
    const auto values = response.find("VALUE");
    if (values == response.end() || !values->is_array() || values->size() != 1)
        return nullptr;
    return values->front();
}

void collect_parameters(const nlohmann::json& node, std::vector<std::string>& paths) {
    const auto path = node.value("FULL_PATH", std::string{});
    if (path.starts_with("/avatar/parameters/") && node.contains("TYPE"))
        paths.push_back(path);
    if (auto contents = node.find("CONTENTS"); contents != node.end()) {
        if (!contents->is_object()) throw std::runtime_error("Invalid OSCQuery CONTENTS");
        for (const auto& child : *contents) collect_parameters(child, paths);
    }
}

bool vrchat_process(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    std::array<wchar_t, 32768> path;
    DWORD size = static_cast<DWORD>(path.size());
    BOOL success = QueryFullProcessImageNameW(process, 0, path.data(), &size);
    CloseHandle(process);
    if (!success) return false;
    const auto name = std::filesystem::path(std::wstring_view(path.data(), size)).filename();
    return _wcsicmp(name.c_str(), L"VRChat.exe") == 0;
}

std::set<std::uint16_t> vrchat_listeners() {
    ULONG size{};
    std::vector<BYTE> buffer;
    DWORD result;
    do {
        buffer.resize(size);
        result = GetExtendedTcpTable(buffer.empty() ? nullptr : buffer.data(), &size, FALSE,
                                     AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
    } while (result == ERROR_INSUFFICIENT_BUFFER);
    if (result != NO_ERROR) fail("Reading Windows TCP listeners", result);
    auto table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buffer.data());
    std::map<DWORD, bool> processes;
    std::set<std::uint16_t> ports;
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        const auto& row = table->table[i];
        if (row.dwLocalAddr != htonl(INADDR_LOOPBACK) && row.dwLocalAddr != INADDR_ANY) continue;
        auto [it, inserted] = processes.try_emplace(row.dwOwningPid, false);
        if (inserted) it->second = vrchat_process(row.dwOwningPid);
        if (it->second) ports.insert(ntohs(static_cast<u_short>(row.dwLocalPort)));
    }
    return ports;
}

} // namespace

struct UdpTransport::Impl {
    SOCKET socket = INVALID_SOCKET;
    sockaddr_in target{};
    std::uint16_t bound_port{};
    Impl() {
        WSADATA data{};
        if (auto error = WSAStartup(MAKEWORD(2, 2), &data)) fail("Starting Winsock", error);
    }
    ~Impl() {
        if (socket != INVALID_SOCKET) closesocket(socket);
        WSACleanup();
    }
};

UdpTransport::UdpTransport(std::uint16_t listen_port, std::uint16_t target_port,
                           bool fallback_to_dynamic_port)
    : impl_(std::make_unique<Impl>()) {
    set_target_port(target_port);
    auto& socket = impl_->socket;
    socket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket == INVALID_SOCKET) fail("Opening OSC UDP socket", WSAGetLastError());
    BOOL exclusive = TRUE;
    if (setsockopt(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                   reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) != 0)
        fail("Setting exclusive OSC port", WSAGetLastError());
    auto local = loopback(listen_port);
    if (bind(socket, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0) {
        const int err = WSAGetLastError();
        if (!fallback_to_dynamic_port || (err != WSAEADDRINUSE && err != WSAEACCES))
            fail("Binding OSC receive port", err);
        local = loopback(0);
        if (bind(socket, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0)
            fail("Binding alternate OSC receive port", WSAGetLastError());
    }
    int length = sizeof(local);
    if (getsockname(socket, reinterpret_cast<sockaddr*>(&local), &length) != 0)
        fail("Reading OSC receive port", WSAGetLastError());
    impl_->bound_port = ntohs(local.sin_port);
    u_long nonblocking = 1;
    if (ioctlsocket(socket, FIONBIO, &nonblocking) != 0)
        fail("Configuring nonblocking OSC", WSAGetLastError());
    // Sending to an offline VRChat client must not break later receives.
    BOOL reset = FALSE;
    DWORD returned{};
    if (WSAIoctl(socket, SIO_UDP_CONNRESET, &reset, sizeof(reset), nullptr, 0,
                 &returned, nullptr, nullptr) == SOCKET_ERROR)
        fail("Configuring OSC socket", WSAGetLastError());
}

UdpTransport::~UdpTransport() = default;
std::uint16_t UdpTransport::local_port() const { return impl_->bound_port; }
void UdpTransport::set_target_port(std::uint16_t port) {
    if (!port) throw std::invalid_argument("OSC target port must be in 1..65535");
    impl_->target = loopback(port);
}
void UdpTransport::send(std::span<const std::uint8_t> packet) {
    if (packet.empty() || packet.size() > 65507) throw std::invalid_argument("Invalid OSC datagram length");
    int sent = sendto(impl_->socket, reinterpret_cast<const char*>(packet.data()),
                      static_cast<int>(packet.size()), 0,
                      reinterpret_cast<const sockaddr*>(&impl_->target), sizeof(impl_->target));
    if (sent == SOCKET_ERROR) fail("Sending OSC", WSAGetLastError());
}
std::optional<std::vector<std::uint8_t>> UdpTransport::receive() {
    std::array<std::uint8_t, 65507> packet;
    int received = recv(impl_->socket, reinterpret_cast<char*>(packet.data()), static_cast<int>(packet.size()), 0);
    if (received == SOCKET_ERROR) {
        const auto error = WSAGetLastError();
        if (error == WSAEWOULDBLOCK) return std::nullopt;
        fail("Receiving OSC", error);
    }
    return std::vector<std::uint8_t>(packet.begin(), packet.begin() + received);
}

QuerySnapshot query_vrchat(std::uint16_t http_port) {
    LocalHttp http(http_port);
    const auto& connection = http.connection;
    const auto info = fetch(connection.get(), L"/?HOST_INFO");
    const auto& port = info.at("OSC_PORT");
    if (!port.is_number_unsigned() || port.get<std::uint64_t>() == 0 || port.get<std::uint64_t>() > 65535 ||
        info.value("OSC_TRANSPORT", std::string{"UDP"}) != "UDP")
        throw std::runtime_error("OSCQuery host requires a valid UDP OSC_PORT");
    QuerySnapshot result{info.at("NAME").get<std::string>(), http_port, port.get<std::uint16_t>(), {}, {}, {}};
    auto tree = fetch(connection.get(), L"/avatar/parameters");
    if (tree.value("FULL_PATH", std::string{}) != "/avatar/parameters")
        throw std::runtime_error("Unexpected OSCQuery parameter root");
    collect_parameters(tree, result.parameters);
    std::ranges::sort(result.parameters);
    result.parameters.erase(std::unique(result.parameters.begin(), result.parameters.end()), result.parameters.end());
    auto id = optional_value(connection.get(), L"/avatar/change?VALUE");
    if (id.is_string() && !id.get_ref<const std::string&>().empty())
        result.avatar_id = id.get<std::string>();
    auto capability = optional_value(connection.get(), L"/avatar/avatarfullfacetracking?VALUE");
    if (capability.is_boolean()) result.full_face_tracking = capability.get<bool>();
    return result;
}

std::string query_module_status(std::uint16_t http_port) {
    LocalHttp http(http_port);
    const auto doc = fetch(http.connection.get(), L"/?MODULES");
    bool valid = false;
    try {
        const auto& modules = doc.at("modules").get_ref<const nlohmann::json::array_t&>();
        const auto& issues = doc.at("issues").get_ref<const nlohmann::json::array_t&>();
        valid = doc.at("schema").is_number_integer() && doc.at("schema") == 1 &&
            doc.at("revision").is_number_unsigned() && doc.at("error").is_string() &&
            std::ranges::all_of(modules, [](const auto& m) {
                return m.at("id").is_string() && m.at("name").is_string() &&
                    m.at("version").is_string() && m.at("enabled").is_boolean() && m.at("path").is_string();
            }) &&
            std::ranges::all_of(issues, [](const auto& i) {
                return i.at("path").is_string() && i.at("message").is_string() && i.at("retained").is_boolean();
            });
    } catch (const nlohmann::json::exception&) {
        // Missing fields or a non-object response are incompatible with this command.
    }
    if (!valid) throw std::runtime_error("Endpoint did not return a supported host module-status document");
    return doc.dump(2);
}

QuerySnapshot discover_vrchat() {
    auto ports = vrchat_listeners();
    for (auto port : ports) {
        try { return query_vrchat(port); }
        catch (const std::exception&) { /* VRChat can have other local listeners. */ }
    }
    throw std::runtime_error(ports.empty() ? "No IPv4 listener owned by VRChat.exe found" :
                             "VRChat has no responding OSCQuery avatar tree");
}

} // namespace host
