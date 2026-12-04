#include <winsock2.h>
#include "backend.hpp"
#include <nlohmann/json.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace host;
constexpr auto coat = "/avatar/parameters/Coat";
constexpr auto input = "/controls/coat";

void check(bool condition, const char* error) {
    if (!condition) throw std::runtime_error(error);
}

template<class Predicate>
void until(Predicate ready, const char* error) {
    auto deadline = std::chrono::steady_clock::now() + 3s;
    while (!ready()) {
        check(std::chrono::steady_clock::now() < deadline, error);
        std::this_thread::sleep_for(2ms);
    }
}

struct Fixture {
    fs::path root, modules;
    Fixture() {
        do {
            root = fs::temp_directory_path() / ("osc-avatar-state-" + std::to_string(std::random_device{}()));
        } while (!fs::create_directory(root));
        modules = root / "modules";
        fs::create_directory(modules);
        manifest(false);
    }
    void manifest(bool expanded) const {
        std::ofstream f(modules / "wardrobe.json");
        f.exceptions(std::ios::badbit | std::ios::failbit);
        f << R"({"schema":1,"id":"wardrobe","name":"Wardrobe","enabled":true,"routes":[)"
          << R"({"state":"osc:/controls/coat","osc":"/avatar/parameters/Coat"})";
        if (expanded) f << R"(,{"state":"osc:/controls/hat","osc":"/avatar/parameters/Hat"})";
        f << "]}";
    }
    ~Fixture() { std::error_code ec; fs::remove_all(root, ec); }
};

nlohmann::json get(uint16_t port, const std::string& path) {
    struct Peer {
        SOCKET fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        ~Peer() { if (fd != INVALID_SOCKET) closesocket(fd); }
    } peer;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    DWORD timeout = 2000;
    setsockopt(peer.fd, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    check(connect(peer.fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "Missing receiver HTTP service");
    std::string request = "GET " + path + " HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    check(send(peer.fd, request.data(), static_cast<int>(request.size()), 0) == static_cast<int>(request.size()),
          "Cannot GET receiver parameter node");
    std::string response;
    char chunk[1024];
    for (;;) {
        int n = recv(peer.fd, chunk, sizeof(chunk), 0);
        if (n == 0) break;
        check(n > 0, "Incomplete response from receiver");
        response.append(chunk, n);
    }
    auto headers = response.find("\r\n\r\n");
    check(response.starts_with("HTTP/1.1 200 ") && headers != response.npos, "Target feedback node not published");
    return nlohmann::json::parse(response.substr(headers + 4));
}

void check_subscription(uint16_t port, const std::string& path) {
    auto node = get(port, path);
    check(node.at("FULL_PATH") == path && (node.at("ACCESS").get<int>() & 2),
          "Target feedback path must be advertised as writable");
}

Bytes bundle(const Bytes& first, const Bytes& second) {
    Bytes data{'#','b','u','n','d','l','e',0, 0,0,0,0,0,0,0,1};
    for (const Bytes* bytes : {&first, &second}) {
        auto size = static_cast<uint32_t>(bytes->size());
        for (int shift : {24,16,8,0}) data.push_back(static_cast<uint8_t>(size >> shift));
        data.insert(data.end(), bytes->begin(), bytes->end());
    }
    return data;
}

void run() {
    Fixture f;
    UdpTransport vrchat(0);
    Options opts;
    opts.listen = 0;
    opts.target = vrchat.local_port();
    opts.modules = f.modules;
    opts.config = f.root / "settings.json";
    opts.discover = opts.advertise = false;
    Backend app(opts);
    app.tick();
    check(app.listen != 0 && app.http_port() != 0, "Manual loopback endpoints unavailable");
    vrchat.set_target_port(app.listen);
    auto deliver = [&](const Bytes& event) {
        auto before = app.received;
        vrchat.send(event);
        until([&] { app.tick(); return app.received != before; }, "Host did not process incoming OSC");
    };
    auto expect_write = [&](bool value) {
        std::optional<Bytes> packet;
        until([&] { packet = vrchat.receive(); return packet.has_value(); }, "Expected avatar write");
        check(*packet == encode(coat, value), "Wrong avatar write");
    };
    auto expect_state = [&](nlohmann::json avatar, nlohmann::json coat_value) {
        // Keep the backend clock moving through its 100 ms publication interval.
        auto settle = std::chrono::steady_clock::now() + 120ms;
        until([&] { app.tick(); return std::chrono::steady_clock::now() >= settle; }, "Status publication timeout");
        app.tick();
        auto snapshot = get(app.http_port(), "/?AVATAR_STATE");
        check(snapshot.at("avatar_id") == avatar && snapshot.at("parameters").at(coat) == coat_value &&
              snapshot.at("active_modules") == nlohmann::json::array({"wardrobe"}),
              "Avatar status must expose current avatar, confirmed feedback and active module");
    };
    check_subscription(app.http_port(), coat);
    expect_state(nullptr, nullptr);
    check(!app.runtime.observed_parameter(coat) && app.sent == 0, "Startup invented avatar state");
    deliver(encode(input, true));
    expect_write(true);
    check(!app.runtime.observed_parameter(coat), "Sending intent confirmed avatar state");
    expect_state(nullptr, nullptr);
    deliver(encode(coat, true));
    auto observed = app.runtime.observed_parameter(coat);
    check(observed && *observed == Value{true}, "Feedback was not recorded");
    deliver(encode(coat, false));
    observed = app.runtime.observed_parameter(coat);
    check(observed && *observed == Value{false} && app.sent == 1, "Manual change was overwritten");

    expect_state(nullptr, false);
    deliver(encode(input, true));
    app.runtime.set_enabled("wardrobe", false);
    app.runtime.set_enabled("wardrobe", true);
    app.tick();
    f.manifest(true);
    until([&] { app.tick(); return app.runtime.modules().front().routes.size() == 2; }, "Edited catalog not reloaded");
    check_subscription(app.http_port(), "/avatar/parameters/Hat");
    check(app.sent == 1 && !vrchat.receive(), "Duplicate input, enable or reload resurrected old intent");

    deliver(encode(input, false));
    // Implementations can suppress writes already confirmed by feedback.
    if (app.sent > 1) expect_write(false);
    deliver(encode(input, true));
    expect_write(true);
    auto sent = app.sent;
    deliver(bundle(encode("/controls/hat", true), encode("/avatar/change", std::string("avtr_new"))));
    check(app.avatar == "avtr_new" && !app.runtime.observed_parameter(coat) && app.sent == sent && !vrchat.receive(),
          "Avatar switch carried confirmed state or emitted previous avatar's pending write");
    expect_state("avtr_new", nullptr);
}
}

int main() {
    try { run(); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
