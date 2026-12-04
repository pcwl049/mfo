#include "receiver_mdns.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <span>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

namespace host {
namespace {
using namespace std::chrono_literals;
using Bytes = std::vector<std::uint8_t>;
constexpr std::uint16_t mdns_port = 5353;
constexpr std::uint32_t multicast_group = 0xe00000fb;
void word(Bytes& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value));
}
void domain(Bytes& out, std::string_view name) {
    while (!name.empty()) {
        auto dot = name.find('.');
        auto part = name.substr(0, dot);
        out.push_back(static_cast<std::uint8_t>(part.size()));
        out.insert(out.end(), part.begin(), part.end());
        if (dot == name.npos) break;
        name.remove_prefix(dot + 1);
    }
    out.push_back(0);
}
void record(Bytes& out, std::string_view owner, std::uint16_t type, const Bytes& data,
            std::uint16_t ttl, bool legacy) {
    domain(out, owner);
    word(out, type);
    word(out, type == 12 || legacy ? 1 : 0x8001);
    word(out, 0);
    word(out, ttl);
    word(out, static_cast<std::uint16_t>(data.size()));
    out.insert(out.end(), data.begin(), data.end());
}
struct Service { std::string type, instance; std::uint16_t port; };
struct Records {
    const std::string hostname;
    const std::array<Service, 2> services;
    Records(const std::string& name, std::uint16_t http, std::uint16_t udp)
        : hostname(name + ".local"), services{{
            {"_oscjson._tcp.local", name + "._oscjson._tcp.local", http},
            {"_osc._udp.local", name + "._osc._udp.local", udp}}} {}
    Bytes answer(std::uint16_t ttl, std::uint16_t id = 0, std::span<const std::uint8_t> questions = {},
                 std::uint16_t qcount = 0) const {
        Bytes out;
        word(out, id); word(out, 0x8400); word(out, qcount);
        word(out, 7); word(out, 0); word(out, 0);
        out.insert(out.end(), questions.begin(), questions.end());
        bool legacy = !questions.empty();
        for (const auto& service : services) {
            Bytes target;
            domain(target, service.instance);
            record(out, service.type, 12, target, ttl, legacy);
            Bytes srv{0, 0, 0, 0};
            word(srv, service.port);
            domain(srv, hostname);
            record(out, service.instance, 33, srv, ttl, legacy);
            record(out, service.instance, 16, {0}, ttl, legacy);
        }
        record(out, hostname, 1, {127, 0, 0, 1}, ttl, legacy);
        return out;
    }
    bool requested(std::string_view name, unsigned type) const {
        auto equal = [&](const std::string& n) {
            return n.size() == name.size() && _strnicmp(n.c_str(), name.data(), n.size()) == 0;
        };
        if (equal(hostname) && (type == 1 || type == 255)) return true;
        for (const auto& s : services) {
            if (equal(s.type) && (type == 12 || type == 255)) return true;
            if (equal(s.instance) && (type == 33 || type == 16 || type == 255)) return true;
        }
        return false;
    }
};
unsigned u16(std::span<const std::uint8_t> packet, size_t at) {
    return unsigned(packet[at]) * 256 + packet[at + 1];
}
// DNS names can reference a suffix from an earlier question by offset.
bool read_name(std::span<const std::uint8_t> packet, size_t& next, std::string& name) {
    size_t pos = next;
    bool jumped = false;
    for (unsigned labels = 0; labels < 128 && pos < packet.size(); ++labels) {
        auto length = packet[pos++];
        if (!length) {
            if (!jumped) next = pos;
            return true;
        }
        if ((length & 0xc0) == 0xc0) {
            if (pos >= packet.size()) return false;
            auto offset = size_t(length & 63) * 256 + packet[pos++];
            if (offset >= pos - 2) return false;
            if (!jumped) next = pos;
            jumped = true;
            pos = offset;
        } else {
            if (length > 63 || length > packet.size() - pos || name.size() + length + 1 > 255) return false;
            if (!name.empty()) name += '.';
            name.append(reinterpret_cast<const char*>(packet.data() + pos), length);
            pos += length;
        }
    }
    return false;
}
struct Socket {
    SOCKET handle = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ~Socket() { if (handle != INVALID_SOCKET) closesocket(handle); }
};
}
struct ReceiverMdns::Impl {
    Socket socket;
    Records records;
    DWORD index;
    sockaddr_in group{};
    LPFN_WSARECVMSG receive_message{};
    std::atomic<int> last_error{};
    std::jthread worker;
    Impl(DWORD iface, DWORD address, const std::string& name, std::uint16_t http, std::uint16_t udp)
        : records(name, http, udp), index(iface) {
        if (!iface || !address) throw std::runtime_error("no multicast-capable physical interface");
        BOOL yes = TRUE;
        DWORD ttl = 255;
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = htons(mdns_port);
        group = local;
        group.sin_addr.s_addr = htonl(multicast_group);
        ip_mreq membership{};
        membership.imr_multiaddr = group.sin_addr;
        membership.imr_interface.s_addr = address;
        DWORD returned{};
        GUID guid = WSAID_WSARECVMSG;
        u_long nonblocking = 1;
        if (socket.handle == INVALID_SOCKET ||
            setsockopt(socket.handle, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<char*>(&yes), sizeof(yes)) ||
            bind(socket.handle, reinterpret_cast<sockaddr*>(&local), sizeof(local)) ||
            setsockopt(socket.handle, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<char*>(&address), sizeof(address)) ||
            setsockopt(socket.handle, IPPROTO_IP, IP_MULTICAST_TTL, reinterpret_cast<char*>(&ttl), sizeof(ttl)) ||
            setsockopt(socket.handle, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<char*>(&membership), sizeof(membership)) ||
            setsockopt(socket.handle, IPPROTO_IP, IP_PKTINFO, reinterpret_cast<char*>(&yes), sizeof(yes)) ||
            WSAIoctl(socket.handle, SIO_GET_EXTENSION_FUNCTION_POINTER, &guid, sizeof(guid), &receive_message,
                     sizeof(receive_message), &returned, nullptr, nullptr) ||
            ioctlsocket(socket.handle, FIONBIO, &nonblocking))
            throw std::runtime_error("mDNS socket setup " + std::to_string(WSAGetLastError()));
        worker = std::jthread([this](std::stop_token stop) { run(stop); });
    }
    void emit(const Bytes& wire, const sockaddr_in& destination) {
        auto result = sendto(socket.handle, reinterpret_cast<const char*>(wire.data()), static_cast<int>(wire.size()),
                             0, reinterpret_cast<const sockaddr*>(&destination), sizeof(destination));
        last_error = result == SOCKET_ERROR ? WSAGetLastError() : 0;
    }
    // Drop traffic received on any other interface, even if the OS delivered
    // it to the shared multicast socket. Only answer queries for our exact names.
    bool answer_query(const Bytes& announcement) {
        std::array<std::uint8_t, 4096> wire;
        alignas(WSACMSGHDR) char control[WSA_CMSG_SPACE(sizeof(IN_PKTINFO))];
        sockaddr_in sender{};
        WSABUF data{static_cast<ULONG>(wire.size()), reinterpret_cast<char*>(wire.data())};
        WSAMSG msg{};
        msg.name = reinterpret_cast<sockaddr*>(&sender);
        msg.namelen = sizeof(sender);
        msg.lpBuffers = &data; msg.dwBufferCount = 1;
        msg.Control = {sizeof(control), control};
        DWORD count{};
        if (receive_message(socket.handle, &msg, &count, nullptr, nullptr) || count < 12 ||
            (msg.dwFlags & (MSG_TRUNC | MSG_CTRUNC))) return false;
        bool allowed = false;
        for (auto* c = WSA_CMSG_FIRSTHDR(&msg); c; c = WSA_CMSG_NXTHDR(&msg, c)) {
            if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO &&
                c->cmsg_len >= WSA_CMSG_LEN(sizeof(IN_PKTINFO))) {
                auto* pkt = reinterpret_cast<const IN_PKTINFO*>(WSA_CMSG_DATA(c));
                allowed = pkt->ipi_ifindex == index && pkt->ipi_addr.s_addr == group.sin_addr.s_addr;
            }
        }
        if (!allowed) return false;
        auto packet = std::span(wire).first(count);
        if (u16(packet, 2) & 0xf800) return false;
        auto questions = u16(packet, 4);
        if (!questions || questions > 32) return false;
        bool matched = false;
        size_t pos = 12;
        for (unsigned i = 0; i < questions; ++i) {
            std::string name;
            if (!read_name(packet, pos, name) || packet.size() - pos < 4) return false;
            matched |= (u16(packet, pos + 2) & 0x7fff) == 1 && records.requested(name, u16(packet, pos));
            pos += 4;
        }
        if (!matched) return false;
        if (sender.sin_port != htons(mdns_port))
            emit(records.answer(10, static_cast<std::uint16_t>(u16(packet, 0)), packet.subspan(12, pos - 12),
                                static_cast<std::uint16_t>(questions)), sender);
        else emit(announcement, group);
        return true;
    }
    void run(std::stop_token stop) {
        auto announcement = records.answer(120);
        emit(announcement, group);
        auto next = std::chrono::steady_clock::now() + 1s;
        auto earliest_reply = std::chrono::steady_clock::now();
        while (!stop.stop_requested()) {
            fd_set ready;
            FD_ZERO(&ready);
            FD_SET(socket.handle, &ready);
            timeval wait{0, 50000};
            auto result = select(0, &ready, nullptr, nullptr, &wait);
            auto now = std::chrono::steady_clock::now();
            if (result > 0 && now >= earliest_reply && answer_query(announcement))
                earliest_reply = now + 25ms;
            if (now < earliest_reply) std::this_thread::sleep_for(5ms);
            if (now >= next) { emit(announcement, group); next = now + 60s; }
        }
        emit(records.answer(0), group);
    }
};
ReceiverMdns::ReceiverMdns(std::uint32_t index, std::uint32_t address, const std::string& name,
                           std::uint16_t http, std::uint16_t udp)
    : impl_(std::make_unique<Impl>(index, address, name, http, udp)) {}
ReceiverMdns::~ReceiverMdns() = default;
std::string ReceiverMdns::status() const {
    if (auto error = impl_->last_error.load()) return "mDNS send unavailable (" + std::to_string(error) + ")";
    return "OSCQuery + OSC advertised";
}
} // namespace host
