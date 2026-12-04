#include "update_client.hpp"
#include <windows.h>
#include <nlohmann/json.hpp>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace host;
using namespace host::update_detail;
constexpr char abc_sha[] = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void rejected(const auto& operation, const char* message) {
    try { operation(); }
    catch (const std::exception&) { return; }
    throw std::runtime_error(message);
}
Json fixture() {
    return {{"tag_name", "v0.10.0"}, {"draft", false}, {"prerelease", false},
            {"assets", Json::array({{{"name", "archive.zip"}},
                {{"name", "MFO-Setup-0.10.0-x64.exe"}, {"state", "uploaded"}, {"size", 3},
                 {"digest", std::string("sha256:") + abc_sha},
                 {"browser_download_url", "https://github.com/pcwl049/mfo/releases/download/v0.10.0/MFO-Setup-0.10.0-x64.exe"}}})}};
}
void feed_tests() {
    check(candidate_version(R"({"schema":1,"version":"0.10.0"})", "0.9.20") == "0.10.0",
          "Announcement did not select newer numeric version");
    check(!candidate_version(R"({"schema":1,"version":"0.10.0"})", "0.10.0") &&
          !candidate_version(R"({"schema":1,"version":"0.10.0"})", "1.0.0") &&
          !candidate_version(R"({"schema":1,"version":null})", "1.0.0"),
          "Empty announcement or downgrade selected a release");
    for (auto bad : {R"({"schema":2,"version":"9.0.0"})",
                     R"({"schema":1,"version":"9.0.0","url":"https://example.invalid/other.exe"})",
                     R"({"schema":1,"version":"9.0.0","digest":"false"})",
                     R"({"schema":1,"version":"9.0.0","version":"10.0.0"})",
                     R"({"schema":1,"version":{"value":"9.0.0"}})",
                     R"({"schema":1,"version":"v9.0.0"})",
                     R"({"schema":1,"version":"9.0.0-beta"})",
                     R"({"schema":1,"version":"9.0.0/../../other"})", "broken"}) {
        rejected([&] { candidate_version(bad, "0.1.0"); }, "Invalid update announcement accepted");
    }
    rejected([] { candidate_version(std::string(4097, ' '), "0.1.0"); }, "Oversized feed accepted");
}

void release_tests() {
    auto doc = fixture();
    auto release = parse_latest(doc.dump(), "0.9.20");
    check(release && release->version == "0.10.0" && release->size == 3 && release->sha256 == abc_sha,
          "Release asset or numeric comparison failed");
    check(!parse_latest(doc.dump(), "0.10.0") && !parse_latest(doc.dump(), "1.0.0"), "Update would downgrade");
    doc["prerelease"] = true;
    doc["tag_name"] = "v0.11.0-beta.1";
    check(!parse_latest(doc.dump(), "0.9.0"), "Prerelease selected");
    doc["draft"] = true; doc["prerelease"] = false;
    check(!parse_latest(doc.dump(), "0.9.0"), "Draft selected");
    for (const char* bad : {"v1.2", "v1.2.3.4", "v1.02.3", "v1.-2.3", "v1.2.3/path"}) {
        doc = fixture(); doc["tag_name"] = bad;
        rejected([&] { parse_latest(doc.dump(), "0.0.1"); }, "Malformed release tag accepted");
    }
    for (auto [key, value] : std::array<std::pair<const char*, Json>, 7>{{
        {"digest", nullptr}, {"digest", "sha256:abc"}, {"size", 0}, {"size", -1}, {"state", "new"},
        {"name", "MFO-Setup-0.10.0-arm64.exe"},
        {"browser_download_url", "https://github.com/another/mfo/releases/download/v0.10.0/MFO-Setup-0.10.0-x64.exe"}
    }}) {
        doc = fixture(); doc["assets"][1][key] = value;
        rejected([&] { parse_latest(doc.dump(), "0.0.1"); }, "Invalid release asset accepted");
    }
    doc = fixture(); auto duplicate = doc["assets"][1]; doc["assets"].push_back(duplicate);
    rejected([&] { parse_latest(doc.dump(), "0.0.1"); }, "Duplicate installer accepted");
}
ReadChunk reader(std::string bytes) {
    return [bytes = std::move(bytes), pos = size_t{}](std::span<std::uint8_t> out) mutable {
        // One byte per chunk verifies incremental hashing as well as sizing.
        if (pos == bytes.size()) return size_t{};
        out.front() = static_cast<std::uint8_t>(bytes[pos++]);
        return size_t{1};
    };
}
void storage_tests(const fs::path& root) {
    auto release = *parse_latest(fixture().dump(), "0.1.0");
    auto first = store_verified(root, release, reader("abc"));
    check(first.filename() == release.asset_name && fs::file_size(first) == 3, "Verified output missing");
    std::ifstream in(first, std::ios::binary);
    check(std::string(std::istreambuf_iterator<char>(in), {}) == "abc", "Verified bytes differ");
    in.close();
    const auto cache = root / "MFO" / "updates";
    for (const std::string bytes : {"ab", "abcd", "xyz"}) {
        rejected([&] { store_verified(root, release, reader(bytes)); }, "Bad length or digest accepted");
        check(std::distance(fs::directory_iterator(cache), fs::directory_iterator{}) == 1,
              "Failed download left a staging directory");
    }
    // Previously cached bytes are never trusted or handed back by a new download.
    { std::ofstream stale(first, std::ios::binary | std::ios::trunc); stale << "bad"; }
    auto second = store_verified(root, release, reader("abc"));
    check(first != second && fs::file_size(second) == 3, "Unverified old cache was reused");
    std::stop_source cancel;
    rejected([&] {
        store_verified(root, release, [&](std::span<std::uint8_t> out) {
            cancel.request_stop(); out[0] = 'a'; return size_t{1};
        }, cancel.get_token());
    }, "Cancelled download was published");
    check(std::distance(fs::directory_iterator(cache), fs::directory_iterator{}) == 2, "Cancelled download leaked staging");
    release.asset_name = "../other.exe";
    rejected([&] { store_verified(root, release, reader("abc")); }, "Untrusted release filename accepted");
    auto real = root / "other";
    auto link = root / "linked";
    fs::create_directory(real);
    if (CreateSymbolicLinkW(link.c_str(), real.c_str(),
            SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        auto valid = *parse_latest(fixture().dump(), "0.1.0");
        rejected([&] { store_verified(link, valid, reader("abc")); }, "Reparse-point cache accepted");
        check(fs::is_empty(real), "Wrote through a directory symlink");
        fs::remove(link);
    } else if (GetLastError() != ERROR_PRIVILEGE_NOT_HELD) {
        throw std::runtime_error("Cannot create reparse-point test fixture");
    }
}
} // namespace

int main() {
    const auto root = fs::temp_directory_path() / ("mfo-update-" + std::to_string(GetCurrentProcessId()) +
                                                   "-" + std::to_string(GetTickCount64()));
    try {
        feed_tests();
        release_tests();
        check(fs::create_directory(root), "Cannot create private test directory");
        storage_tests(root);
        fs::remove_all(root);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        std::error_code ignored;
        fs::remove_all(root, ignored);
        return 1;
    }
}
