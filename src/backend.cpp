#include "backend.hpp"
#include <nlohmann/json.hpp>
#include "incoming.hpp"
#include <algorithm>
#include <set>
#include <stdexcept>

namespace host {
using namespace std::chrono_literals;

Backend::Backend(Options options) : options_(std::move(options)), watcher_(options_.modules, options_.config) {
    runtime.load(options_.modules, options_.config);
    target = options_.target;
    requested_http_ = options_.query_port;
}

Backend::~Backend() { shutdown(); }

void Backend::query_endpoint(int port) {
    if (port < 0 || port > 65535) throw std::invalid_argument("Invalid OSCQuery HTTP port");
    requested_http_ = static_cast<uint16_t>(port);
    options_.discover = true;
    refresh_ = true;
    ++generation_;
    query_after_ = {};
}

void Backend::retry_udp() { bind_after_ = {}; }

void Backend::bind() {
    udp_ = std::make_unique<UdpTransport>(options_.listen, target, options_.auto_port && options_.multicast_interfaces);
    listen = udp_->local_port();
    socket_error.clear();
}

uint16_t Backend::http_port() const { return receiver_ ? receiver_->http_port() : 0; }

std::string Backend::receiver_status() const {
    return receiver_ ? receiver_->publish_status() : receiver_error;
}

void Backend::reset_avatar(const std::string& id) {
    avatar = id;
    if (id.empty()) runtime.clear_avatar();
    else runtime.receive({"/avatar/change", id});
    ++generation_;
    ++capability_revision_;
    query.parameters.clear();
}

void Backend::send(const Bytes& bytes) { udp_->send(bytes); ++sent; }

void Backend::poll_query() {
    if (!options_.discover || options_.smoke) return;
    const auto now = Clock::now();
    if (querying && probe_.wait_for(0s) == std::future_status::ready) {
        querying = false;
        try {
            auto result = probe_.get();
            if (pending_generation_ == generation_) {
                if (listen && (result.http_port == http_port() || result.osc_port == listen))
                    throw std::runtime_error("OSCQuery endpoint points to this host");
                const bool new_endpoint = query.http_port &&
                    (target != result.osc_port || query.http_port != result.http_port);
                if (new_endpoint || (result.avatar_id && avatar != *result.avatar_id)) {
                    // On first attachment a live UDP capability can arrive before
                    // HTTP supplies the avatar ID. Preserve the newer observation
                    // only for this same endpoint, never across an endpoint change.
                    std::optional<bool> live_capability;
                    if (!new_endpoint && avatar.empty() && pending_revision_ != capability_revision_) {
                        const auto& state = runtime.state();
                        const auto it = state.find("osc:/avatar/avatarfullfacetracking");
                        if (it != state.end())
                            if (auto flag = std::get_if<bool>(&it->second)) live_capability = *flag;
                    }
                    reset_avatar(result.avatar_id.value_or(""));
                    if (live_capability)
                        runtime.receive({"/avatar/avatarfullfacetracking", *live_capability});
                    else
                        pending_revision_ = capability_revision_;
                }
                target = result.osc_port;
                if (udp_) udp_->set_target_port(target);
                if (result.full_face_tracking && pending_revision_ == capability_revision_)
                    runtime.receive({"/avatar/avatarfullfacetracking", *result.full_face_tracking});
                missed_queries_ = 0;
                query = std::move(result);
                query_status = query.name;
                query_after_ = now + 10s;
            }
        } catch (const std::exception& e) {
            if (pending_generation_ == generation_) {
                // A single missed HTTP reply can coincide with an avatar load.
                // Keep a live UDP session; retire a silent, previously discovered endpoint.
                if (query.http_port && ++missed_queries_ >= 2 && now - last_udp_ >= 10s) {
                    reset_avatar("");
                    query = {};
                    target = options_.target;
                    if (udp_) udp_->set_target_port(target);
                }
                query_status = e.what();
                query_after_ = now + 2s;
            }
        }
    }
    if (!querying && (refresh_ || now >= query_after_)) {
        refresh_ = false;
        pending_generation_ = generation_;
        pending_revision_ = capability_revision_;
        try {
            probe_ = std::async(std::launch::async, [port = requested_http_] {
                return port ? query_vrchat(port) : discover_vrchat();
            });
            querying = true;
        } catch (const std::exception& e) { query_status = e.what(); query_after_ = now + 2s; }
    }
}

std::vector<std::string> Backend::subscriptions() const {
    std::set<std::string> paths;
    for (const auto& module : runtime.modules())
        for (const auto& route : module.routes)
            if (route.state.starts_with("osc:/")) paths.insert(route.state.substr(4));
    return {paths.begin(), paths.end()};
}

void Backend::publish_catalog() {
    if (!receiver_) return;
    auto utf8 = [](const std::filesystem::path& path) {
        auto text = path.u8string();
        return std::string(text.begin(), text.end());
    };
    auto modules = nlohmann::json::array();
    for (const auto& m : runtime.modules())
        modules.push_back({{"id", m.id}, {"name", m.name}, {"version", m.version},
                           {"enabled", m.enabled}, {"path", utf8(m.path)}});
    auto issues = nlohmann::json::array();
    for (const auto& i : runtime.issues())
        issues.push_back({{"path", utf8(i.path)}, {"message", i.message}, {"retained", i.retained}});
    nlohmann::json view = {{"schema", 1}, {"revision", catalog_revision}, {"modules", std::move(modules)},
                           {"issues", std::move(issues)}, {"error", catalog_error}};
    receiver_->set_catalog(subscriptions(), view.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
}

void Backend::tick() {
    if (closed_) return;
    if (watcher_.changed()) {
        try {
            runtime.reload();
            if (runtime.needs_rescan()) watcher_.retry();
            catalog_error.clear();
        } catch (const std::exception& e) {
            if (catalog_error != e.what()) {
                catalog_error = e.what();
                publish_catalog();
            }
            watcher_.retry();
        }
    }
    if (catalog_revision != runtime.revision()) {
        catalog_revision = runtime.revision();
        publish_catalog();
    }
    const auto now = Clock::now();
    try {
        if (!udp_ && now >= bind_after_) bind();
        if (udp_ && !receiver_ && !options_.smoke && now >= receiver_after_) {
            try {
                receiver_ = std::make_unique<ReceiverService>(listen, subscriptions(),
                    options_.advertise, options_.multicast_interfaces);
                publish_catalog();
                receiver_error.clear();
            } catch (const std::exception& e) { receiver_error = e.what(); receiver_after_ = now + 5s; }
        }
        if (udp_) {
            for (int i = 0; i < 128; ++i) {
                auto bytes = udp_->receive();
                if (!bytes) break;
                ++received;
                last_udp_ = now;
                for (const auto& msg : incoming_messages(*bytes)) {
                    if (msg.address == "/avatar/change") {
                        if (auto id = std::get_if<std::string>(&msg.value)) {
                            reset_avatar(*id);
                            refresh_ = true;
                        }
                    } else {
                        runtime.receive(msg);
                        if (msg.address == "/avatar/avatarfullfacetracking" && std::holds_alternative<bool>(msg.value))
                            ++capability_revision_;
                    }
                }
            }
        }
        poll_query();
        if (udp_) {
            auto send_packet = [this](const Bytes& b) { send(b); };
            runtime.flush(send_packet);
        }
    } catch (const std::exception& e) {
        socket_error = e.what();
        if (udp_) {
            reset_avatar("");
            query = {};
            target = options_.target;
            refresh_ = true;
        }
        receiver_.reset();
        udp_.reset();
        listen = 0;
        bind_after_ = now + 2s;
    }
}

void Backend::shutdown() {
    if (closed_) return;
    closed_ = true;
    if (udp_) {
        try { runtime.shutdown([this](const Bytes& b) { send(b); }); }
        catch (const std::exception& e) { socket_error = e.what(); }
    }
    receiver_.reset();
    udp_.reset();
}
} // namespace host
