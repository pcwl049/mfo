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
    query.parameter_values.clear();
    avatar_state_dirty_ = true;
    next_state_report_ = {};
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
                const bool confirming_avatar = runtime.transport_suspended() && !avatar.empty();
                // Some clients never expose avatar IDs through OSCQuery. A fresh read
                // can reconfirm their exact existing endpoint, but cannot prove a move.
                const bool same_anonymous_peer = !result.avatar_id && !query.avatar_id &&
                                                 query.http_port && !new_endpoint;
                if (confirming_avatar && result.avatar_id != avatar && !same_anonymous_peer)
                    throw std::runtime_error("Waiting for OSCQuery to confirm the current avatar");
                // A live switch already cleared the previous avatar. Its fresh
                // feedback belongs to this confirmed identity, even if the port moved.
                const bool live_face = confirming_avatar && runtime.state().contains("osc:/avatar/avatarfullfacetracking");
                if (!confirming_avatar && (new_endpoint || (result.avatar_id && avatar != *result.avatar_id))) {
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
                    const bool first_identity = !new_endpoint && avatar.empty();
                    reset_avatar(result.avatar_id.value_or(""));
                    if (first_identity)
                        for (const auto& [address, value] : udp_during_query_)
                            runtime.observe_parameter(address, value);
                    else
                        udp_during_query_.clear();
                    if (live_capability)
                        runtime.receive({"/avatar/avatarfullfacetracking", *live_capability});
                    else
                        pending_revision_ = capability_revision_;
                }
                target = result.osc_port;
                if (udp_) udp_->set_target_port(target);
                if (!live_face && result.full_face_tracking && pending_revision_ == capability_revision_)
                    runtime.receive({"/avatar/avatarfullfacetracking", *result.full_face_tracking});
                // These reads predate any UDP feedback received during this query.
                for (const auto& [address, value] : result.parameter_values)
                    if (!udp_during_query_.contains(address)) runtime.observe_parameter(address, value);
                runtime.set_output_suspended(false);
                avatar_state_dirty_ = true;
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
                    runtime.set_output_suspended(true);
                    reset_avatar("");
                    udp_during_query_.clear();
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
        if (!runtime.transport_suspended()) udp_during_query_.clear();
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
        for (const auto& route : module.routes) {
            if (route.state.starts_with("osc:/")) paths.insert(route.state.substr(4));
            if (route.kind == RouteKind::osc && route.target.starts_with("/avatar/parameters/"))
                paths.insert(route.target);
        }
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
                           {"enabled", m.enabled}, {"avatar_ids", m.avatar_ids}, {"path", utf8(m.path)}});
    auto issues = nlohmann::json::array();
    for (const auto& i : runtime.issues())
        issues.push_back({{"path", utf8(i.path)}, {"message", i.message}, {"retained", i.retained}});
    nlohmann::json view = {{"schema", 1}, {"revision", catalog_revision}, {"modules", std::move(modules)},
                           {"issues", std::move(issues)}, {"error", catalog_error}};
    avatar_state_dirty_ = true;
    next_state_report_ = {};
    receiver_->set_catalog(subscriptions(), view.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
}

void Backend::report_avatar_state() {
    if (!avatar_state_dirty_ || !receiver_ || Clock::now() < next_state_report_) return;
    nlohmann::json parameters = nlohmann::json::object();
    for (const auto& path : subscriptions()) {
        if (!path.starts_with("/avatar/parameters/")) continue;
        const auto* observed = runtime.observed_parameter(path);
        if (observed) std::visit([&](const auto& value) { parameters[path] = value; }, *observed);
        else parameters[path] = nullptr;
    }
    auto active = nlohmann::json::array();
    for (const auto& module : runtime.modules())
        if (module.enabled && runtime.applies_to_avatar(module)) active.push_back(module.id);
    nlohmann::json state = {{"active_modules", std::move(active)}, {"avatar_id", avatar.empty() ? nlohmann::json(nullptr) : nlohmann::json(avatar)},
                            {"parameters", std::move(parameters)}};
    receiver_->set_avatar_state(state.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
    avatar_state_dirty_ = false;
    next_state_report_ = Clock::now() + 100ms;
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
                            if (options_.discover && query.http_port) runtime.set_output_suspended(true);
                            if (runtime.transport_suspended()) query_status = "正在确认新头像的 OSC 端口，请在完成后重试操作";
                            udp_during_query_.clear();
                            reset_avatar(*id);
                            refresh_ = true;
                        }
                    } else {
                        if (msg.address.starts_with("/avatar/parameters/")) {
                            if (querying || runtime.transport_suspended()) udp_during_query_.insert_or_assign(msg.address, msg.value);
                            auto* known = runtime.observed_parameter(msg.address);
                            if (!known || *known != msg.value) avatar_state_dirty_ = true;
                        }
                        const bool capability = msg.address == "/avatar/avatarfullfacetracking" &&
                                                std::holds_alternative<bool>(msg.value);
                        runtime.receive(msg);
                        if (capability) ++capability_revision_;
                    }
                }
            }
        }
        poll_query();
        report_avatar_state();
        if (udp_) {
            auto send_packet = [this](const Bytes& b) { send(b); };
            runtime.flush(send_packet);
        }
    } catch (const std::exception& e) {
        socket_error = e.what();
        if (udp_) {
            if (options_.discover && query.http_port) runtime.set_output_suspended(true);
            udp_during_query_.clear();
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
