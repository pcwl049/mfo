#pragma once
#include <cstdint>
#include <memory>
#include <string>

namespace host {
// Advertise the two OSC service records on exactly one opted-in interface.
// HTTP and OSC application traffic still uses the A record, always 127.0.0.1.
class ReceiverMdns {
public:
    ReceiverMdns(std::uint32_t interface_index, std::uint32_t interface_ip, const std::string& name,
                 std::uint16_t http_port, std::uint16_t udp_port);
    ~ReceiverMdns();
    ReceiverMdns(const ReceiverMdns&) = delete;
    ReceiverMdns& operator=(const ReceiverMdns&) = delete;
    std::string status() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
