#include "network.hpp"

#include <winsock2.h>
#include <algorithm>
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
void check_query(const std::string& first_id, const std::string& last_id) {
    const bool has_avatar_state = !first_id.empty();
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
            const std::array<std::string, 5> paths{"GET /?HOST_INFO ", "GET /avatar/change?VALUE ",
                "GET /avatar/parameters ", "GET /avatar/avatarfullfacetracking?VALUE ", "GET /avatar/change?VALUE "};
            const auto id_body = [](const std::string& id) {
                return id.empty() ? "{}" : "{\"VALUE\":[\"" + id + "\"]}";
            };
            const std::array<std::string, 5> bodies{
                R"({"NAME":"VRChat-Client-Test","OSC_PORT":9012,"OSC_TRANSPORT":"UDP"})",
                id_body(first_id),
                R"({"FULL_PATH":"/avatar/parameters","CONTENTS":{
                    "A":{"FULL_PATH":"/avatar/parameters/A","TYPE":"f","ACCESS":3,"VALUE":[0.5]},
                    "Folder":{"FULL_PATH":"/avatar/parameters/Folder","CONTENTS":{
                        "B":{"FULL_PATH":"/avatar/parameters/Folder/B","TYPE":"i","VALUE":[-123]}}},
                    "Flag":{"FULL_PATH":"/avatar/parameters/Flag","TYPE":"T","ACCESS":1,"VALUE":[false]},
                    "Text":{"FULL_PATH":"/avatar/parameters/Text","TYPE":"s","VALUE":["hello"]},
                    "Small":{"FULL_PATH":"/avatar/parameters/Small","TYPE":"i","VALUE":[2147483647]},
                    "Write":{"FULL_PATH":"/avatar/parameters/Write","TYPE":"i","ACCESS":2,"VALUE":[1]},
                    "Hidden":{"FULL_PATH":"/avatar/parameters/Hidden","TYPE":"i","ACCESS":0,"VALUE":[1]},
                    "NoValue":{"FULL_PATH":"/avatar/parameters/NoValue","TYPE":"f"},
                    "Big":{"FULL_PATH":"/avatar/parameters/Big","TYPE":"i","VALUE":[18446744073709551615]},
                    "LargeFloat":{"FULL_PATH":"/avatar/parameters/LargeFloat","TYPE":"f","VALUE":[1e200]},
                    "Bad":{"FULL_PATH":"/avatar/parameters/Bad","TYPE":"f","VALUE":[true]},
                    "Blob":{"FULL_PATH":"/avatar/parameters/Blob","TYPE":"b","VALUE":["abc"]},
                    "Array":{"FULL_PATH":"/avatar/parameters/Array","TYPE":"i","VALUE":[1,2]}
                }})",
                has_avatar_state ? R"({"VALUE":[false]})" : "",
                id_body(last_id)};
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
    std::optional<host::QuerySnapshot> snapshot;
    std::string error;
    try { snapshot = host::query_vrchat(port); }
    catch (const std::exception& e) { error = e.what(); }
    worker.join();
    if (fixture_error) std::rethrow_exception(fixture_error);
    if (first_id != last_id) {
        check(!snapshot && error == "Avatar changed during OSCQuery snapshot", "Mixed snapshot was not rejected");
        return;
    }
    if (!snapshot) throw std::runtime_error(error);
    const auto& result = *snapshot;
    check(result.osc_port == 9012 && result.http_port == port && result.name == "VRChat-Client-Test",
          "Incorrect OSCQuery host information");
    const std::map<std::string, host::Value> expected{
        {"/avatar/parameters/A", 0.5f}, {"/avatar/parameters/Folder/B", std::int32_t(-123)},
        {"/avatar/parameters/Flag", false}, {"/avatar/parameters/Text", std::string("hello")},
        {"/avatar/parameters/Small", std::int32_t(INT32_MAX)}};
    check(result.parameter_values == expected, "Incorrect readable typed parameter snapshot");
    check(result.parameters.size() == 13 &&
          std::ranges::find(result.parameters, "/avatar/parameters/Write") != result.parameters.end(),
          "Parameter discovery lost leaves without readable values");
    if (has_avatar_state) {
        check(result.avatar_id == first_id, "Missing current avatar ID");
        check(result.full_face_tracking == false, "Known false tracking capability lost");
    } else {
        check(!result.avatar_id && !result.full_face_tracking.has_value(), "Unavailable avatar metadata must be unknown");
    }
}
}

int main() {
    try {
        check_udp();
        check_query("avtr_test", "avtr_test");
        check_query("", "");
        check_query("avtr_a", "avtr_b");
        check_query("avtr_a", "");
        check_query("", "avtr_b");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
