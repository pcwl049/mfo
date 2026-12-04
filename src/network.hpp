#pragma once

#include "protocol.hpp"
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace host {

// The application owns a single instance on its event thread. Port zero
// requests an ephemeral receive port (useful for local integration tests).
class UdpTransport {
public:
    explicit UdpTransport(std::uint16_t listen_port = 9001, std::uint16_t target_port = 9000,
                          bool fallback_to_dynamic_port = false);
    ~UdpTransport();
    UdpTransport(const UdpTransport&) = delete;
    UdpTransport& operator=(const UdpTransport&) = delete;
    std::uint16_t local_port() const;
    void set_target_port(std::uint16_t port);
    void send(std::span<const std::uint8_t> packet);
    std::optional<std::vector<std::uint8_t>> receive();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct QuerySnapshot {
    std::string name;
    std::uint16_t http_port{};
    std::uint16_t osc_port{};
    std::vector<std::string> parameters;
    std::optional<std::string> avatar_id;
    std::optional<bool> full_face_tracking;
    std::map<std::string, Value> parameter_values;
};

// Blocking calls. Run off the window thread. All HTTP and OSC traffic is
// restricted to IPv4 loopback; HOST_INFO supplies only the target UDP port.
QuerySnapshot query_vrchat(std::uint16_t http_port);
QuerySnapshot discover_vrchat();
std::string query_module_status(std::uint16_t http_port);

} // namespace host
