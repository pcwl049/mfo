#pragma once

#include "protocol.hpp"
#include <algorithm>
#include <utility>

namespace host {
namespace incoming_detail {

inline bool unpack(std::span<const uint8_t> packet, unsigned depth, std::vector<Message>& out) {
    if (packet.empty() || packet.size() % 4 != 0) return false;
    if (packet.front() == '/') {
        // VRChat also emits OSC types outside our scalar state bus.
        if (auto message = decode(packet)) out.push_back(std::move(*message));
        return true;
    }
    constexpr std::array<uint8_t, 8> marker{'#', 'b', 'u', 'n', 'd', 'l', 'e', 0};
    if (depth >= 8 || packet.size() < 16 || !std::ranges::equal(packet.first(8), marker))
        return false;

    // VRChat feedback is consumed on arrival. Skip the OSC timetag.
    packet = packet.subspan(16);
    while (!packet.empty()) {
        if (packet.size() < 4) return false;
        uint32_t length = 0;
        for (auto byte : packet.first(4)) length = (length << 8) | byte;
        packet = packet.subspan(4);
        if (length == 0 || length > packet.size() || !unpack(packet.first(length), depth + 1, out))
            return false;
        packet = packet.subspan(length);
    }
    return true;
}

} // namespace incoming_detail

inline std::vector<Message> incoming_messages(std::span<const uint8_t> datagram) {
    std::vector<Message> result;
    // A broken bundle envelope invalidates its already-parsed prefix too.
    if (datagram.size() <= 65507 && incoming_detail::unpack(datagram, 0, result)) return result;
    return {};
}

} // namespace host
