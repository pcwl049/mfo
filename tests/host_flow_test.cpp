#include "network.hpp"
#include "runtime.hpp"

#include <winsock2.h>
#include <fstream>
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
Bytes jaw_frame(std::uint8_t value) {
    Bytes packet{'/', 't', 'r', 'a', 'c', 'k', 'i', 'n', 'g', '/', 'f', 'a', 'c', 'e', '/', 'v', '1', 0, 0, 0,
                 ',', 'b', 0, 0, 0, 0, 0, 102};
    packet.resize(132);
    packet[28 + 36] = value;
    return packet;
}

void run() {
    TempConfig config;
    auto modules = config.root / "modules";
    fs::create_directory(modules);
    std::ofstream(modules / "relay.json") << R"({"schema":1,"id":"relay","name":"Relay","enabled":true,
        "routes":[{"state":"osc:/input","osc":"/output"}]})";
    std::ofstream(modules / "base.json") << R"({"schema":1,"id":"base","name":"Base","enabled":true,
        "routes":[{"state":"osc:/base","face":"JawOpen","priority":1}]})";
    std::ofstream(modules / "override.json") << R"({"schema":1,"id":"override","name":"Override",
        "routes":[{"state":"osc:/override","face":"JawOpen","priority":2}]})";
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

    from_vrchat("/input", 0.25f);
    check(runtime.state().at("osc:/input") == Value{0.25f}, "Incoming state missing");
    check(peer.read(2000) == encode("/output", 0.25f), "External input did not reach output");
    from_vrchat("/base", 0.5f);
    from_vrchat("/override", 200);
    check(!peer.read(40), "Unknown avatar received a face frame");
    from_vrchat("/avatar/avatarfullfacetracking", true);
    check(peer.read(2000) == jaw_frame(128), "Disabled route claimed a semantic key");

    runtime.set_enabled("override", true);
    flush();
    check(peer.read(2000) == jaw_frame(200), "Active higher-priority source lost");
    from_vrchat("/base", 42);
    check(!peer.read(40), "Lower-priority claim interrupted current owner");
    runtime.set_enabled("override", false);
    flush();
    check(peer.read(2000) == jaw_frame(42), "Disabling current owner lost underlying value");

    from_vrchat("/avatar/change", std::string("avtr_fixture"));
    check(!runtime.state().contains("osc:/base"), "Previous avatar state persisted");
    from_vrchat("/base", 1.0f);
    check(!peer.read(40), "New avatar inherited old capability");
    from_vrchat("/avatar/avatarfullfacetracking", true);
    check(peer.read(2000) == jaw_frame(255), "New avatar did not receive fresh state");
    runtime.set_enabled("base", false);
    flush();
    check(peer.read(2000) == jaw_frame(0), "Last owner did not release semantic key");
    check(!peer.read(40), "More than one release frame");
}
} // namespace

int main() {
    try {
        run();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
