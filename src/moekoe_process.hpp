#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace host {
struct PluginFrame {
    char kind;
    std::vector<std::uint8_t> data;
};

// Call on one thread (or under the host's session lock).
class MoeKoeProcess {
public:
    MoeKoeProcess();
    ~MoeKoeProcess();
    MoeKoeProcess(const MoeKoeProcess&) = delete;
    MoeKoeProcess& operator=(const MoeKoeProcess&) = delete;
    void start(const std::filesystem::path& bridge, const std::filesystem::path& source, bool demo);
    void stop() noexcept;
    bool running() const noexcept;
    std::vector<PluginFrame> poll();
    void inbound(std::span<const std::uint8_t> packet);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace host
