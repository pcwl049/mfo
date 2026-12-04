#pragma once
#include "protocol.hpp"
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <vector>

namespace host {
enum class RouteKind { osc, face };
struct Route {
    RouteKind kind;
    std::string state;
    std::string target;
    int priority = 0;
};
enum class Builtin { none, moekoe };
struct Module {
    Builtin builtin = Builtin::none;
    std::vector<std::string> face_channels;
    int face_priority = 0;
    std::string id, name, description;
    bool enabled = false;
    bool pending_validation = false;
    std::vector<Route> routes;
};

// Call from the host's single event loop. The sender owns the UDP socket and
// signals a failed send by throwing, leaving the failed packet available for retry.
class Runtime {
public:
    void load(const std::filesystem::path& modules_directory,
              const std::filesystem::path& config_file);
    const std::vector<Module>& modules() const noexcept { return modules_; }
    const std::map<std::string, Value>& state() const noexcept { return state_; }
    void set_enabled(std::string_view id, bool enabled);
    bool moekoe_enabled() const;
    bool plugin_packet(std::span<const std::uint8_t> osc);
    bool plugin_face(std::span<const std::uint8_t> channels);
    void plugin_stopped();
    void publish(std::string_view key, Value value);
    void receive(const Message& message);
    void flush(const std::function<void(const Bytes&)>& send);
    void shutdown(const std::function<void(const Bytes&)>& send);

private:
    void update(std::string_view key, Value value, std::string_view source_address);
    void route(const Module& module, const Route& binding, const Value& value,
               std::string_view source_address);
    std::filesystem::path config_file_;
    std::vector<Module> modules_;
    std::map<std::string, Value> state_;
    struct Outgoing {
        std::string module;
        Bytes packet;
        bool updates_voxel_ownership = false;
    };
    std::deque<Outgoing> outgoing_;
    FaceMux face_;
    std::set<std::string> face_contributors_;
    Bytes sent_face_;
    bool face_dirty_ = false;
    bool face_heartbeat_ = false;
    bool voxel_controls_owned_ = false;
    bool avatar_face_capable_ = false;
};
} // namespace host
