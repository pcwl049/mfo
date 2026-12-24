#pragma once
#include "protocol.hpp"
#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <vector>

namespace host {
enum class RouteKind { osc, face };
enum class ControlKind { slider, toggle, select };
enum class ControlStatus { unknown, local, queued, sent, observed, type_mismatch, invalid_value };
struct ControlState {
    std::optional<Value> value;
    ControlStatus status = ControlStatus::unknown;
};
struct ControlOption {
    std::string label;
    std::int32_t value;
    bool operator==(const ControlOption&) const = default;
};
struct ControlCondition {
    std::string state;
    Value equals;
    bool operator==(const ControlCondition&) const = default;
};
struct Route {
    RouteKind kind;
    std::string state;
    std::string target;
    int priority = 0;
    std::optional<float> initial;
    std::string label;
    bool toggle = false;
    ControlKind control = ControlKind::slider;
    std::vector<ControlOption> options;
    std::optional<ControlCondition> visible_when;
    bool explicit_control = false;
    bool operator==(const Route&) const = default;
};
struct FaceInput {
    std::uint16_t listen_port{};
    FaceChannelMask channels;
    int priority{};
    std::chrono::milliseconds timeout{500};
    bool operator==(const FaceInput&) const = default;
};
struct Module {
    std::filesystem::path path;
    std::string id, name, description, version;
    bool enabled = false;
    bool pending_validation = false;
    int face_refresh_hz = 0;
    std::optional<FaceInput> face_input;
    std::vector<Route> routes;
    std::vector<std::string> avatar_ids;
    bool operator==(const Module&) const = default;
};

Module parse_manifest(const std::filesystem::path& path);

enum class ModuleIssueKind { manifest, face_input };
struct ModuleIssue {
    std::filesystem::path path;
    std::string message;
    bool retained;
    ModuleIssueKind kind = ModuleIssueKind::manifest;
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
    bool publish(std::string_view key, Value value);
    ControlState control_state(const Route& route) const;
    std::optional<Value> control_value(const Route& route) const;
    bool control_visible(const Module& module, const Route& route) const;
    void receive(const Message& message);
    void receive_face_frame(std::string_view id, const FaceFrame& frame,
                            std::chrono::steady_clock::time_point now);
    void discard_face_input(std::string_view id);
    void invalidate_face_inputs(bool target_changed = false);
    bool accepts_face_input() const noexcept { return avatar_face_capable_ && !output_suspended(); }
    uint64_t face_input_generation() const noexcept { return face_input_generation_; }
    std::set<std::string> take_face_input_changes();
    const Value* observed_parameter(std::string_view address) const;
    void observe_parameter(std::string_view address, Value value);
    void clear_avatar();
    void set_output_suspended(bool suspended);
    bool transport_suspended() const noexcept { return output_suspended_; }
    void set_user_paused(bool paused);
    bool user_paused() const noexcept { return user_paused_; }
    bool output_suspended() const noexcept { return transport_suspended() || user_paused(); }
    bool applies_to_avatar(const Module& module) const;
    void flush(const std::function<void(const Bytes&)>& send,
               std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
    void shutdown(const std::function<void(const Bytes&)>& send);

private:
    void replay(const Module& module);
    void release(const Module& module);
    void release_face(std::string_view id);
    void clear_face();
    uint64_t revision_{};
    void update(std::string_view key, Value value, std::string_view source_address);
    void route(const Module& module, const Route& binding, const Value& value,
               std::string_view source_address);
    bool has_explicit_control(std::string_view state) const;
    std::filesystem::path directory_, config_file_;
    std::vector<ModuleIssue> issues_;
    bool needs_rescan_ = false;
    std::vector<Module> modules_;
    std::map<std::string, Value> state_;
    std::set<std::string, std::less<>> typed_control_states_;
    struct Outgoing {
        std::vector<std::string> owners;
        Bytes packet;
        std::string parameter;
        Value desired;
    };
    struct Parameter {
        std::optional<Value> observed;
        std::optional<Value> sent;
        bool observed_since_send = false;
    };
    std::deque<Outgoing> outgoing_;
    std::map<std::string, Parameter, std::less<>> parameters_;
    FaceMux face_;
    std::set<std::string, std::less<>> face_contributors_;
    std::map<std::string, std::chrono::steady_clock::time_point, std::less<>> face_deadlines_;
    std::set<std::string> face_input_changes_;
    uint64_t face_input_generation_{};
    Bytes sent_face_;
    std::chrono::steady_clock::time_point last_face_sent_{};
    bool face_dirty_ = false;
    std::string avatar_id_;
    bool avatar_face_capable_ = false;
    bool output_suspended_ = false; // automatic peer/transport safety gate
    bool user_paused_ = false;
};
} // namespace host
