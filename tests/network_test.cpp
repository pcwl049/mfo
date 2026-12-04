#include "network.hpp"

#include <winsock2.h>
#include <array>
#include <chrono>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace {
using namespace std::chrono_literals;
void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

struct Socket {
    SOCKET value;
    ~Socket() { if (value != INVALID_SOCKET) closesocket(value); }
};

void check_udp() {
    host::UdpTransport receiver(0);
    host::UdpTransport sender(0, receiver.local_port());
    check(!receiver.receive(), "Receive must not block on an empty queue");
    bool exclusive = false;
    try { host::UdpTransport duplicate(receiver.local_port()); }
    catch (const std::runtime_error&) { exclusive = true; }
    check(exclusive, "Second owner should fail to bind the same port");
    std::vector<std::uint8_t> request{0x2f, 0x61, 0, 0, 0x2c, 0x54, 0, 0};
    sender.send(request);
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    do {
        if (auto packet = receiver.receive()) {
            check(*packet == request, "OSC datagram changed on loopback");
            return;
        }
        std::this_thread::sleep_for(1ms);
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("Timed out waiting for loopback datagram");
}

// A real HTTP listener verifies the exact OSCQuery requests and their results.
void check_query(bool has_avatar_state) {
    host::UdpTransport winsock_lifetime(0);
    Socket server{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    check(bind(server.value, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "HTTP bind failed");
    check(listen(server.value, 2) == 0, "HTTP listen failed");
    int length = sizeof(address);
    check(getsockname(server.value, reinterpret_cast<sockaddr*>(&address), &length) == 0, "HTTP port lookup failed");
    const auto port = ntohs(address.sin_port);
    std::exception_ptr fixture_error;
    std::jthread worker([&] {
        try {
            const std::array<std::string, 4> paths{"GET /?HOST_INFO ", "GET /avatar/parameters ",
                "GET /avatar/change?VALUE ", "GET /avatar/avatarfullfacetracking?VALUE "};
            const std::array<std::string, 4> bodies{
                R"({"NAME":"VRChat-Client-Test","OSC_PORT":9012,"OSC_TRANSPORT":"UDP"})",
                R"({"FULL_PATH":"/avatar/parameters","CONTENTS":{"A":{"FULL_PATH":"/avatar/parameters/A","TYPE":"f"},"Folder":{"FULL_PATH":"/avatar/parameters/Folder","CONTENTS":{"B":{"FULL_PATH":"/avatar/parameters/Folder/B","TYPE":"i"}}}}})",
                has_avatar_state ? R"({"VALUE":["avtr_test"]})" : "{}",
                has_avatar_state ? R"({"VALUE":[false]})" : ""};
            for (size_t i = 0; i < paths.size(); ++i) {
                fd_set readable{};
                FD_SET(server.value, &readable);
                timeval timeout{3, 0};
                check(select(0, &readable, nullptr, nullptr, &timeout) == 1, "Missing OSCQuery request");
                Socket client{accept(server.value, nullptr, nullptr)};
                check(client.value != INVALID_SOCKET, "HTTP accept failed");
                DWORD timeout_ms = 3000;
                setsockopt(client.value, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms),
                           sizeof(timeout_ms));
                std::string request;
                char buf[1024];
                while (request.find("\r\n\r\n") == std::string::npos && request.size() < 8192) {
                    auto n = recv(client.value, buf, sizeof(buf), 0);
                    check(n > 0, "Incomplete HTTP headers");
                    request.append(buf, n);
                }
                check(request.starts_with(paths[i]), "Unexpected OSCQuery request path");
                const auto status = !has_avatar_state && i == 3 ? "404 Not Found" : "200 OK";
                std::string response = std::string("HTTP/1.1 ") + status +
                    "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
                    std::to_string(bodies[i].size()) + "\r\n\r\n" + bodies[i];
                for (size_t pos = 0; pos < response.size();) {
                    int sent = send(client.value, response.data() + pos, static_cast<int>(response.size() - pos), 0);
                    check(sent > 0, "HTTP fixture send failed");
                    pos += sent;
                }
            }
        } catch (...) { fixture_error = std::current_exception(); }
    });
    auto result = host::query_vrchat(port);
    worker.join();
    if (fixture_error) std::rethrow_exception(fixture_error);
    check(result.osc_port == 9012 && result.http_port == port && result.name == "VRChat-Client-Test",
          "Incorrect OSCQuery host information");
    check(result.parameters == std::vector<std::string>{"/avatar/parameters/A", "/avatar/parameters/Folder/B"},
          "Incorrect flattening of avatar parameter tree");
    if (has_avatar_state) {
        check(result.avatar_id == "avtr_test", "Missing current avatar ID");
        check(result.full_face_tracking == false, "Known false tracking capability lost");
    } else {
        check(!result.avatar_id && !result.full_face_tracking.has_value(), "Unavailable avatar metadata must be unknown");
    }
}
}

int main() {
    try {
        check_udp();
        check_query(true);
        check_query(false);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
