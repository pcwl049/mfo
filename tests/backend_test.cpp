#include <winsock2.h>
#include "backend.hpp"
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>

using namespace std::chrono_literals;
using namespace host;
namespace fs = std::filesystem;

namespace {
void check(bool condition, const char* error) {
    if (!condition) throw std::runtime_error(error);
}

template<class Predicate>
void until(Predicate ready, const char* error) {
    auto end = std::chrono::steady_clock::now() + 4s;
    while (!ready()) {
        check(std::chrono::steady_clock::now() < end, error);
        std::this_thread::sleep_for(2ms);
    }
}

struct Fixture {
    Options opts;
    fs::path root;
    Fixture() {
        do {
            root = fs::temp_directory_path() / ("osc-backend-" + std::to_string(std::random_device{}()));
        } while (!fs::create_directory(root));
        opts.listen = 0;
        opts.auto_port = opts.discover = opts.advertise = false;
        opts.modules = root / "modules";
        opts.config = root / "settings.json";
        fs::create_directory(opts.modules);
    }
    void add_relay() const {
        std::ofstream(opts.modules / "relay.json") <<
            R"({"schema":1,"id":"relay","name":"Relay","enabled":true,"routes":[{"state":"osc:/input","osc":"/output"}]})";
    }
    ~Fixture() { std::error_code ec; fs::remove_all(root, ec); }
};

void udp_collision() {
    Fixture fixture;
    auto busy = std::make_unique<UdpTransport>(uint16_t{0});
    fixture.opts.listen = busy->local_port();
    Backend app(fixture.opts);
    app.tick();
    check(app.runtime.modules().empty(), "Empty module directory must be usable");
    check(!app.listen && !app.socket_error.empty(), "Explicit port collision must report a bind error");
    busy.reset();
    until([&] { app.tick(); return app.listen == fixture.opts.listen; }, "Automatic UDP bind retry failed");
    check(app.socket_error.empty(), "Previous bind failure survived successful retry");
}

struct Socket {
    SOCKET fd;
    ~Socket() { if (fd != INVALID_SOCKET) closesocket(fd); }
};

struct QueryServer {
    Socket listener{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    uint16_t port{};
    QueryServer() {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        check(bind(listener.fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0, "HTTP fixture bind");
        check(listen(listener.fd, 2) == 0, "HTTP fixture listen");
        int size = sizeof(addr);
        check(getsockname(listener.fd, reinterpret_cast<sockaddr*>(&addr), &size) == 0, "HTTP fixture port");
        port = ntohs(addr.sin_port);
    }

    void reply(std::string_view path, const std::string& body, const auto& tick, const auto& before_reply) {
        until([&] {
            tick();
            fd_set ready{};
            FD_SET(listener.fd, &ready);
            timeval immediate{};
            return select(0, &ready, nullptr, nullptr, &immediate) == 1;
        }, "Backend did not request the expected OSCQuery resource");
        Socket client{accept(listener.fd, nullptr, nullptr)};
        check(client.fd != INVALID_SOCKET, "HTTP fixture accept");
        DWORD timeout = 2000;
        setsockopt(client.fd, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        std::string request;
        std::array<char, 1024> buffer{};
        while (request.find("\r\n\r\n") == request.npos) {
            int n = recv(client.fd, buffer.data(), static_cast<int>(buffer.size()), 0);
            check(n > 0 && request.size() < 16384, "Incomplete HTTP request");
            request.append(buffer.data(), n);
        }
        check(request.starts_with("GET " + std::string(path) + " "), "Unexpected OSCQuery URL");
        before_reply();
        auto response = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: " +
                        std::to_string(body.size()) + "\r\n\r\n" + body;
        std::size_t pos = 0;
        while (pos < response.size()) {
            int n = send(client.fd, response.data() + pos, static_cast<int>(response.size() - pos), 0);
            check(n > 0, "HTTP fixture reply");
            pos += n;
        }
    }

    void respond(std::string name, uint16_t osc, const auto& tick, const auto& delay_last) {
        const auto nop = [] {};
        reply("/?HOST_INFO", "{\"NAME\":\"" + name + "\",\"OSC_PORT\":" + std::to_string(osc) + "}", tick, nop);
        reply("/avatar/change?VALUE", "{\"VALUE\":[\"" + name + "\"]}", tick, nop);
        reply("/avatar/parameters",
              R"({"FULL_PATH":"/avatar/parameters","CONTENTS":{"Level":{"FULL_PATH":"/avatar/parameters/Level","TYPE":"f","VALUE":[0.3]}}})",
              tick, nop);
        reply("/avatar/avatarfullfacetracking?VALUE", R"({"VALUE":[false]})", tick, nop);
        reply("/avatar/change?VALUE", "{\"VALUE\":[\"" + name + "\"]}", tick, delay_last);
    }
};

void late_attach_and_restart() {
    Fixture fixture;
    UdpTransport first(0), next(0);
    QueryServer http;
    Backend app(fixture.opts);
    app.tick();
    first.set_target_port(app.listen);
    const auto tick = [&] { app.tick(); };
    constexpr const char* capability = "osc:/avatar/avatarfullfacetracking";
    app.query_endpoint(http.port);
    http.respond("same_avatar", first.local_port(), tick, [&] {
        first.send(encode("/avatar/parameters/Level", 0.8f));
        first.send(encode("/avatar/avatarfullfacetracking", true));
        until([&] { tick(); return app.runtime.state().contains(capability); }, "Missing live capability");
    });
    until([&] { tick(); return !app.querying; }, "Initial query did not complete");
    check(app.avatar == "same_avatar" && std::get<bool>(app.runtime.state().at(capability)),
          "Initial HTTP avatar ID reset newer capability");
    check(app.runtime.observed_parameter("/avatar/parameters/Level") &&
          *app.runtime.observed_parameter("/avatar/parameters/Level") == Value{0.8f},
          "Delayed initial snapshot overrode newer UDP feedback");
    app.runtime.publish("test", true);
    app.query_endpoint(http.port);
    http.respond("same_avatar", next.local_port(), tick, [] {});
    until([&] { tick(); return !app.querying; }, "New UDP endpoint not accepted");
    check(app.runtime.observed_parameter("/avatar/parameters/Level") &&
          *app.runtime.observed_parameter("/avatar/parameters/Level") == Value{0.3f},
          "New endpoint did not replace the previous observation");
    check(app.target == next.local_port() && !app.runtime.state().contains("test") &&
          !std::get<bool>(app.runtime.state().at(capability)), "Old state survived endpoint restart");
}

void confirmed_peer_moves_on_avatar_change() {
    Fixture fixture;
    fixture.add_relay();
    UdpTransport previous(0), current(0);
    fixture.opts.target = previous.local_port();
    QueryServer http;
    Backend app(fixture.opts);
    app.tick();
    previous.set_target_port(app.listen);
    current.set_target_port(app.listen);
    const auto tick = [&] { app.tick(); };
    app.query_endpoint(http.port);
    http.respond("A", previous.local_port(), tick, [] {});
    until([&] { tick(); return !app.querying && app.avatar == "A"; }, "Missing initial known peer");
    app.runtime.publish("old_state", true);
    previous.send(encode("/avatar/change", std::string("A")));
    http.respond("A", previous.local_port(), tick, [&] {
        current.send(encode("/avatar/change", std::string("B")));
        current.send(encode("/input", true));
        current.send(encode("/avatar/parameters/Level", 0.8f));
        current.send(encode("/avatar/avatarfullfacetracking", true));
        until([&] { tick(); return app.runtime.state().contains("osc:/avatar/avatarfullfacetracking"); },
              "Missing current-avatar feedback during handover");
        check(app.avatar == "B" && !previous.receive(), "New avatar intent leaked to previous port");
    });
    // Even a query started after B was announced can reach a lagging old HTTP service.
    http.respond("A", previous.local_port(), tick, [] {});
    until([&] { tick(); return !app.querying; }, "Stale peer query did not finish");
    check(app.avatar == "B", "A fresh read of the wrong endpoint restored the old avatar");
    check(!app.runtime.publish("ui-during-transition", true) && !app.runtime.state().contains("ui-during-transition"),
          "Pending UI action was queued");
    auto received = app.received;
    current.send(encode("/input", false));
    until([&] { tick(); return app.received != received; }, "Retry-window input missing");
    check(!previous.receive(), "Mismatched query unlocked old UDP destination");
    http.respond("B", current.local_port(), tick, [] {});
    until([&] { tick(); return !app.querying && app.target == current.local_port(); }, "New peer unconfirmed");
    auto observed = app.runtime.observed_parameter("/avatar/parameters/Level");
    check(observed && *observed == Value{0.8f} &&
          std::get<bool>(app.runtime.state().at("osc:/avatar/avatarfullfacetracking")),
          "Port change overwrote current-avatar feedback or capability captured before the fresh query");
    check(!app.runtime.state().contains("old_state"), "Previous avatar state migrated to new peer");
    check(!current.receive() && !previous.receive(), "Pre-confirmation command was replayed after handover");
    check(app.runtime.publish("ui-during-transition", true) && app.runtime.state().at("ui-during-transition") == Value{true},
          "Fresh UI action rejected after confirmation");
    current.send(encode("/input", true));
    std::optional<Bytes> packet;
    until([&] { tick(); packet = current.receive(); return packet.has_value(); }, "Confirmed peer lost new intent");
    check(*packet == encode("/output", true) && !previous.receive(), "Fresh intent reached the wrong peer");
}

void delayed_query() {
    Fixture fixture;
    fixture.add_relay();
    UdpTransport initial(0), obsolete(0), current(0);
    fixture.opts.target = initial.local_port();
    QueryServer http;
    Backend app(fixture.opts);
    app.tick();
    check(app.listen != 0, "Backend did not bind");
    current.set_target_port(app.listen);
    app.query_endpoint(http.port);
    const auto tick = [&] {
        app.tick();
        check(app.target != obsolete.local_port() && app.avatar != "avtr_old", "Stale OSCQuery reply became active");
    };
    http.respond("avtr_old", obsolete.local_port(), tick, [&] {
        current.send(encode("/avatar/change", std::string("avtr_live")));
        until([&] { tick(); return app.avatar == "avtr_live"; }, "Live avatar event was not consumed");
    });
    http.respond("avtr_live", current.local_port(), tick, [&] {
        current.send(encode("/avatar/avatarfullfacetracking", true));
        until([&] { tick(); return app.runtime.state().contains("osc:/avatar/avatarfullfacetracking"); },
              "Live avatar capability was not consumed");
    });
    until([&] { tick(); return app.target == current.local_port() && !app.querying; }, "Fresh query not applied");
    check(app.avatar == "avtr_live" && app.query.name == "avtr_live", "Wrong avatar after delayed response");
    check(std::get<bool>(app.runtime.state().at("osc:/avatar/avatarfullfacetracking")),
          "Older HTTP capability replaced live UDP capability");
    current.send(encode("/input", true));
    std::optional<Bytes> packet;
    until([&] { tick(); packet = current.receive(); return packet.has_value(); },
          "Incoming OSC did not reach the route output on the new UDP port");
    check(app.runtime.state().at("osc:/input") == Value{true}, "Backend did not publish incoming state");
    check(*packet == encode("/output", true) && !obsolete.receive() && !initial.receive(), "Wrong OSC destination");
    check(app.query.parameters == std::vector<std::string>{"/avatar/parameters/Level"}, "Parameter tree missing");
}
}

int main() {
    try { udp_collision(); delayed_query(); late_attach_and_restart(); confirmed_peer_moves_on_avatar_change(); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
