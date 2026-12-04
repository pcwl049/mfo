#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace host {
// Publishes how to send OSC to the existing UDP transport; never opens a UDP socket.
class ReceiverService {
public:
    ReceiverService(std::uint16_t udp_port, const std::vector<std::string>& subscriptions, bool advertise = true,
                    bool multicast_interfaces = false);
    ~ReceiverService();
    ReceiverService(const ReceiverService&) = delete;
    ReceiverService& operator=(const ReceiverService&) = delete;
    std::uint16_t http_port() const noexcept;
    void set_avatar_state(std::string json);
    void set_catalog(const std::vector<std::string>& paths, std::string status);
    std::string publish_status() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
