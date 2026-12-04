#include "network.hpp"
#include "runtime.hpp"

#include <winsock2.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>

namespace {
using namespace host;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

void check(bool value, const char* reason) {
    if (!value) throw std::runtime_error(reason);
}

struct TempConfig {
    fs::path root;
    TempConfig() {
        do {
            root = fs::temp_directory_path() / ("osc-host-flow-" + std::to_string(std::random_device{}()));
        } while (!fs::create_directory(root));
    }
    ~TempConfig() { std::error_code ec; fs::remove_all(root, ec); }
};

struct Peer {
    SOCKET socket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ~Peer() { closesocket(socket); }
    sockaddr_in endpoint{};
    explicit Peer(std::uint16_t host_port) {
        endpoint.sin_family = AF_INET;
        endpoint.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        check(bind(socket, reinterpret_cast<const sockaddr*>(&endpoint), sizeof(endpoint)) == 0, "peer bind");
        int size = sizeof(endpoint);
        check(getsockname(socket, reinterpret_cast<sockaddr*>(&endpoint), &size) == 0, "peer port");
        port = ntohs(endpoint.sin_port);
        endpoint.sin_port = htons(host_port);
    }
    std::uint16_t port{};
    void send_to_host(const Bytes& packet) const {
        auto n = sendto(socket, reinterpret_cast<const char*>(packet.data()), static_cast<int>(packet.size()),
                        0, reinterpret_cast<const sockaddr*>(&endpoint), sizeof(endpoint));
        check(n == static_cast<int>(packet.size()), "peer sendto");
    }
    std::optional<Bytes> read(long timeout_ms) const {
        fd_set ready{};
        FD_SET(socket, &ready);
        timeval timeout{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
        auto status = select(0, &ready, nullptr, nullptr, &timeout);
        check(status != SOCKET_ERROR, "peer select");
        if (!status) return {};
        Bytes data(2048);
        sockaddr_in sender{};
        int size = sizeof(sender);
        int n = recvfrom(socket, reinterpret_cast<char*>(data.data()), static_cast<int>(data.size()),
                         0, reinterpret_cast<sockaddr*>(&sender), &size);
        check(n >= 0 && sender.sin_port == endpoint.sin_port && sender.sin_addr.s_addr == endpoint.sin_addr.s_addr,
              "datagram source must be the central transport");
        data.resize(static_cast<std::size_t>(n));
        return data;
    }
};

// Independent wire fixture: one big-endian blob length, 102 keys, two padding bytes.
Bytes hyperform_frame(std::uint8_t example_value) {
    Bytes packet{'/', 't', 'r', 'a', 'c', 'k', 'i', 'n', 'g', '/', 'f', 'a', 'c', 'e', '/', 'v', '1', 0, 0, 0,
                 ',', 'b', 0, 0, 0, 0, 0, 102};
    packet.resize(132);
    packet[28 + 94] = example_value;
    return packet;
}

void run(const fs::path& modules) {
    TempConfig config;
    Runtime runtime;
    runtime.load(modules, config.root / "config.json");
    UdpTransport transport(0);
    Peer peer(transport.local_port());
    transport.set_target_port(peer.port);
    auto flush = [&] { runtime.flush([&](const Bytes& packet) { transport.send(packet); }); };
    auto from_vrchat = [&](std::string_view address, const Value& value) {
        peer.send_to_host(encode(address, value));
        auto deadline = std::chrono::steady_clock::now() + 2s;
        while (std::chrono::steady_clock::now() < deadline) {
            if (auto incoming = transport.receive()) {
                auto message = decode(*incoming);
                check(message.has_value(), "could not decode incoming fixture");
                runtime.receive(*message);
                flush();
                return;
            }
            std::this_thread::sleep_for(1ms);
        }
        throw std::runtime_error("host missed inbound OSC message");
    };

    runtime.publish("demo.value", 0.25f);
    runtime.publish("hyperform.demo", 0.5f);
    flush();
    auto demo = peer.read(2000);
    check(demo && *demo == encode("/avatar/parameters/HostDemo", 0.25f), "generic example route");
    check(!peer.read(40), "disabled Hyperform sent a frame");

    runtime.set_enabled("hyperform", true);
    flush();
    check(!peer.read(40), "unknown avatar received a frame");
    from_vrchat("/avatar/avatarfullfacetracking", true);
    check(peer.read(2000) == hyperform_frame(128), "enabled module did not send complete frame");

    from_vrchat("/avatar/change", std::string("avtr_fixture"));
    check(!runtime.state().contains("hyperform.demo"), "previous avatar state persisted");
    from_vrchat("/avatar/avatarfullfacetracking", false);
    runtime.publish("hyperform.demo", 1.0f);
    flush();
    check(!peer.read(40), "unsupported avatar received a frame");
    from_vrchat("/avatar/avatarfullfacetracking", true);
    check(peer.read(2000) == hyperform_frame(255), "new avatar did not receive fresh state");

    runtime.set_enabled("moekoe", true);
    Bytes glyphs(102, 64);
    check(runtime.plugin_face(glyphs), "Bundled lyric adapter did not accept frame");
    flush();
    auto combined = peer.read(2000);
    auto expected = hyperform_frame(255);
    for (size_t index = 0; index < 102; ++index)
        if (index < 94 || index > 99) expected[28 + index] = 64;
    check(combined == expected, "Bundled MoeKoe manifest must reserve all six Hyperform channels");
    runtime.set_enabled("moekoe", false);
    flush();
    check(peer.read(2000) == hyperform_frame(255), "Stopping plugin must keep Hyperform active");
    runtime.set_enabled("hyperform", false);
    flush();
    check(peer.read(2000) == hyperform_frame(0), "disable did not release TongueSquish");
    check(!peer.read(40), "more than one release frame");
}
} // namespace

int main(int argc, char** argv) {
    try {
        check(argc == 2, "Expected path to bundled modules directory");
        run(fs::path(argv[1]));
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
