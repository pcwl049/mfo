#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>

namespace host {
struct ReleaseInfo {
    std::string version, tag, asset_name, download_url, sha256;
    std::uint64_t size{};
};

std::optional<ReleaseInfo> check_update(std::string_view current_version, std::stop_token stop = {});
// Never launches a process. Returns a newly downloaded, verified private file.
std::filesystem::path download_update(const ReleaseInfo& release, std::stop_token stop = {});

namespace update_detail {
// Shared by the WinHTTP client and the deterministic offline update tests.
std::optional<std::string> candidate_version(std::string_view json, std::string_view current_version);
std::optional<ReleaseInfo> parse_latest(std::string_view json, std::string_view current_version);
using ReadChunk = std::function<std::size_t(std::span<std::uint8_t>)>;
std::filesystem::path store_verified(const std::filesystem::path& local_appdata, const ReleaseInfo& release,
                                     const ReadChunk& read, std::stop_token stop = {});
}
}
