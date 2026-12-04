#pragma once

#include "protocol.hpp"
#include <algorithm>
#include <utility>

namespace host {
namespace incoming_detail {

template<class T>
bool unpack(std::span<const uint8_t> packet, unsigned depth, std::vector<T>& out,
            std::optional<T> (*decode_leaf)(std::span<const uint8_t>)) {
    if (packet.empty() || packet.size() % 4 != 0) return false;
    if (packet.front() == '/') {
        if (auto message = decode_leaf(packet)) out.push_back(std::move(*message));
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
        if (length == 0 || length > packet.size() || !unpack(packet.first(length), depth + 1, out, decode_leaf))
            return false;
        packet = packet.subspan(length);
    }
    return true;
}

template<class T>
std::vector<T> collect(std::span<const uint8_t> datagram, std::optional<T> (*decode_leaf)(std::span<const uint8_t>)) {
    std::vector<T> result;
    // A broken bundle envelope invalidates its already-parsed prefix too.
    if (datagram.size() <= 65507 && unpack(datagram, 0, result, decode_leaf)) return result;
    return {};
}

} // namespace incoming_detail

inline std::vector<Message> incoming_messages(std::span<const uint8_t> datagram) {
    return incoming_detail::collect(datagram, decode);
}

inline std::vector<FaceFrame> incoming_face_frames(std::span<const uint8_t> datagram) {
    return incoming_detail::collect(datagram, decode_face_frame);
}

} // namespace host
