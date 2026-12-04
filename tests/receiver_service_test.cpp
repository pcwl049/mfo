#include "receiver_service.hpp"
#include <winsock2.h>
#include <windows.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using Json = nlohmann::json;
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
struct Peer {
    SOCKET value = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ~Peer() { closesocket(value); }
    bool connect_to(std::uint16_t port) {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(port);
        DWORD timeout = 2000;
        setsockopt(value, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&timeout), sizeof(timeout));
        return !connect(value, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    }
};
Json get(std::uint16_t port, const std::string& path, int expected = 200) {
    Peer peer;
    check(peer.connect_to(port), "Cannot connect to receiver HTTP service");
    std::string request = "GET " + path + " HTTP/1.1\r\nHost: localhost\r\n\r\n";
    check(send(peer.value, request.data(), static_cast<int>(request.size()), 0) == static_cast<int>(request.size()),
          "Cannot issue receiver query");
    std::string reply;
    char chunk[2048];
    for (int n; (n = recv(peer.value, chunk, sizeof(chunk), 0)) > 0;) reply.append(chunk, n);
    check(reply.starts_with("HTTP/1.1 " + std::to_string(expected) + " "), "Unexpected HTTP status");
    auto end = reply.find("\r\n\r\n");
    check(end != reply.npos, "Missing headers");
    return Json::parse(reply.substr(end + 4));
}
void run() {
    std::uint16_t http{};
    auto slow = std::make_unique<Peer>();
    {
        host::ReceiverService service(59147, {"osc:/avatar/parameters/My Value", "/avatar/parameters/Test"});
        http = service.http_port();
        check(http != 0, "Dynamic TCP port missing");
        auto info = get(http, "/?HOST_INFO");
        check(info.at("OSC_PORT") == 59147 && info.at("OSC_IP") == "127.0.0.1" && info.at("OSC_TRANSPORT") == "UDP",
              "HOST_INFO has wrong UDP destination");
        auto tree = get(http, "/");
        check(tree["CONTENTS"]["avatar"]["CONTENTS"]["change"]["TYPE"] == "s", "Missing avatar/change");
        check(get(http, "/avatar/avatarfullfacetracking?TYPE") == Json{{"TYPE", "T"}}, "Missing face capability");
        check(get(http, "/avatar/parameters/My%20Value?ACCESS") == Json{{"ACCESS", 2}}, "Missing manifest input");
        service.set_catalog({"/external/new"}, R"({"revision":9})");
        check(get(http, "/?MODULES") == Json{{"revision", 9}}, "Wrong module revision");
        check(service.http_port() == http, "Reload changed HTTP port");
        get(http, "/avatar/parameters/Test", 404);
        check(get(http, "/external/new?ACCESS") == Json{{"ACCESS", 2}}, "New input missing");
        check(get(http, "/avatar/change?TYPE") == Json{{"TYPE", "s"}}, "Official event lost on refresh");
        get(http, "/unknown", 404);
        get(http, "/avatar/change?VALUE", 404);
        check(slow->connect_to(http), "Slow client did not connect");
        std::cout << service.publish_status() << '\n';
    }
    Peer after;
    check(!after.connect_to(http), "Receiver TCP port survived shutdown");
    host::ReceiverService restart(59147, {}, false, true);
    check(restart.publish_status().find("off") != std::string::npos, "Manual mode still advertises");
    check(get(restart.http_port(), "/?HOST_INFO").at("OSC_PORT") == 59147, "Restart failed");
}
} // namespace
int main() {
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data)) return 1;
    try { run(); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; WSACleanup(); return 1; }
    WSACleanup();
    return 0;
}
