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
    bool operator==(const Route&) const = default;
};
struct Module {
    std::filesystem::path path;
    std::string id, name, description, version;
    bool enabled = false;
    bool pending_validation = false;
    std::vector<Route> routes;
    bool operator==(const Module&) const = default;
};

Module parse_manifest(const std::filesystem::path& path);

struct ModuleIssue {
    std::filesystem::path path;
    std::string message;
    bool retained;
    bool operator==(const ModuleIssue&) const = default;
};

// Call from the host's single event loop. The sender owns the UDP socket and
// signals a failed send by throwing, leaving the failed packet available for retry.
class Runtime {
public:
    void load(const std::filesystem::path& modules_directory,
              const std::filesystem::path& config_file);
    bool reload();
    uint64_t revision() const noexcept { return revision_; }
    bool needs_rescan() const noexcept { return needs_rescan_; }
    const std::vector<ModuleIssue>& issues() const noexcept { return issues_; }
    const std::vector<Module>& modules() const noexcept { return modules_; }
    const std::map<std::string, Value>& state() const noexcept { return state_; }
    void set_enabled(std::string_view id, bool enabled);
    void publish(std::string_view key, Value value);
    void receive(const Message& message);
    void clear_avatar();
    void flush(const std::function<void(const Bytes&)>& send);
    void shutdown(const std::function<void(const Bytes&)>& send);

private:
    void replay(const Module& module);
    void release(const Module& module);
    uint64_t revision_{};
    void update(std::string_view key, Value value, std::string_view source_address);
    void route(const Module& module, const Route& binding, const Value& value,
               std::string_view source_address);
    std::filesystem::path directory_, config_file_;
    std::vector<ModuleIssue> issues_;
    bool needs_rescan_ = false;
    std::vector<Module> modules_;
    std::map<std::string, Value> state_;
    std::deque<std::pair<std::string, Bytes>> outgoing_;
    FaceMux face_;
    std::set<std::string> face_contributors_;
    Bytes sent_face_;
    bool face_dirty_ = false;
    bool avatar_face_capable_ = false;
};
} // namespace host
