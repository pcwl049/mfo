#include "runtime.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <optional>
#include <set>
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace host {
namespace {
using Json = nlohmann::json;
namespace fs = std::filesystem;

Json read_json(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open " + path.string());
    return Json::parse(input);
}

void fields(const Json& object, std::initializer_list<std::string_view> names) {
    if (!object.is_object()) throw std::runtime_error("Expected a JSON object");
    for (const auto& [key, entry] : object.items()) {
        if (std::find(names.begin(), names.end(), key) == names.end())
            throw std::runtime_error("Unknown field: " + key);
    }
}

std::string text_field(const Json& object, const char* name) {
    auto value = object.at(name).get<std::string>();
    if (value.empty() || value.find('\0') != std::string::npos)
        throw std::runtime_error(std::string("Invalid ") + name);
    return value;
}

void check_schema(const Json& json) {
    if (!json.at("schema").is_number_integer() || json.at("schema") != 1)
        throw std::runtime_error("Unsupported schema version");
}

int read_priority(const Json& priority) {
    if (!priority.is_number_integer() || priority < -100000 || priority > 100000)
        throw std::runtime_error("priority must be an integer in [-100000,100000]");
    return priority.get<int>();
}

Module parse_module(const fs::path& path) {
    const auto json = read_json(path);
    fields(json, {"schema", "id", "name", "description", "enabled", "pending_validation", "routes",
                  "builtin", "face_channels", "face_priority"});
    check_schema(json);
    Module mod;
    mod.id = text_field(json, "id");
    if (mod.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789._-") != std::string::npos)
        throw std::runtime_error("Module id must use lowercase ASCII letters, digits, ., _ or -");
    mod.name = text_field(json, "name");
    mod.description = json.value("description", std::string{});
    mod.enabled = json.value("enabled", false);
    mod.pending_validation = json.value("pending_validation", false);
    if (json.contains("builtin")) {
        if (text_field(json, "builtin") != "moekoe" || mod.id != "moekoe")
            throw std::runtime_error("Unknown built-in module");
        mod.builtin = Builtin::moekoe;
        mod.face_priority = read_priority(json.at("face_priority"));
        mod.face_channels = json.at("face_channels").get<std::vector<std::string>>();
        std::set<std::string> seen;
        for (const auto& key : mod.face_channels)
            if (!FaceMux::valid_key(key) || !seen.insert(key).second)
                throw std::runtime_error("Unknown or repeated plugin channel: " + key);
    } else if (mod.id == "moekoe" || json.contains("face_channels") || json.contains("face_priority")) {
        throw std::runtime_error("MoeKoe channel settings require the moekoe built-in");
    }
    const auto& routes = json.at("routes");
    if (!routes.is_array()) throw std::runtime_error("routes must be an array");
    std::set<std::string> face_keys(mod.face_channels.begin(), mod.face_channels.end());
    for (const auto& item : routes) {
        const bool face = item.contains("face");
        if (face == item.contains("osc")) throw std::runtime_error("A route needs one OSC address or face key");
        Route route{face ? RouteKind::face : RouteKind::osc, text_field(item, "state"),
                    text_field(item, face ? "face" : "osc")};
        if (face) {
            fields(item, {"state", "face", "priority"});
            if (!FaceMux::valid_key(route.target) || !face_keys.insert(route.target).second)
                throw std::runtime_error("Unknown or repeated face key: " + route.target);
            if (item.contains("priority")) route.priority = read_priority(item.at("priority"));
        } else {
            fields(item, {"state", "osc"});
            const auto& addr = route.target;
            if (addr.front() != '/' || addr.find_first_of(" #*,?[]{}") != std::string::npos ||
                addr.find("//") != std::string::npos || addr == face_address ||
                std::ranges::any_of(addr, [](unsigned char c) { return c < 32 || c == 127; }))
                throw std::runtime_error("Invalid or reserved OSC address: " + addr);
        }
        mod.routes.push_back(std::move(route));
    }
    return mod;
}

void save_config(const fs::path& path, const std::vector<Module>& modules,
                 std::string_view changed_id, bool enabled) {
    Json flags = Json::object();
    for (const auto& module : modules)
        flags[module.id] = module.id == changed_id ? enabled : module.enabled;
    if (path.has_parent_path()) fs::create_directories(path.parent_path());
    auto temp = path;
#ifdef _WIN32
    temp += L"." + std::to_wstring(GetCurrentProcessId());
#endif
    temp += ".tmp";
    try {
        std::ofstream output;
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.open(temp, std::ios::binary | std::ios::trunc);
        output << Json{{"schema", 1}, {"enabled", flags}}.dump(2) << '\n';
        output.close();
#ifdef _WIN32
        if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Saving module settings");
#else
        fs::rename(temp, path);
#endif
    } catch (...) {
        std::error_code ignored;
        fs::remove(temp, ignored);
        throw;
    }
}

std::optional<uint8_t> face_byte(const Value& value) {
    if (const auto* v = std::get_if<bool>(&value)) return static_cast<uint8_t>(*v ? 255 : 0);
    if (const auto* v = std::get_if<int32_t>(&value); v && *v >= 0 && *v <= 255)
        return static_cast<uint8_t>(*v);
    if (const auto* v = std::get_if<float>(&value); v && *v >= 0 && *v <= 1)
        return static_cast<uint8_t>(std::lround(*v * 255.0f));
    return std::nullopt;
}

// KTV V6 only emits immediate, flat bundles. Validate every element before
// forwarding the original datagram so its address/data sampling stays atomic.
bool moekoe_message(std::span<const std::uint8_t> packet, bool& voxel_controls) {
    const auto msg = decode(packet);
    constexpr std::string_view prefix = "/avatar/parameters/";
    if (!msg || !msg->address.starts_with(prefix)) return false;
    const auto name = std::string_view(msg->address).substr(prefix.size());
    static const auto allowed = [] {
        std::map<std::string, char, std::less<>> types;
        for (auto path : {"VS_Active", "VS_ClearTrigger", "VS_CommitToggle",
                          "Ktv/Show", "Ktv/Warm", "Ktv/Probe"}) types[path] = 'b';
        for (auto key : {"Anchor", "Mode", "Layout", "Active", "Epoch", "Turn", "Beat", "Running"})
            types["Ktv/" + std::string(key)] = 'i';
        types["Ktv/Progress"] = types["Ktv/LocalProgress"] = 'f';
        for (int n = 0; n < 7; ++n) types["Ktv/A" + std::to_string(n)] = 'b';
        for (int lane = 0; lane < 4; ++lane) {
            types["Ktv/D" + std::to_string(lane)] = 'i';
            for (int bank_slot = 0; bank_slot < 96; ++bank_slot)
                types["Ktv/B" + std::to_string(bank_slot) + "_" + std::to_string(lane)] = 'i';
        }
        for (int bank = 0; bank < 3; ++bank)
            for (auto key : {"Meta", "Len", "SumLo", "SumHi"})
                types["Ktv/" + std::string(key) + std::to_string(bank)] = 'i';
        return types;
    }();
    auto entry = allowed.find(name);
    if (entry == allowed.end()) return false;
    if (entry->second == 'i') return std::holds_alternative<std::int32_t>(msg->value);
    if (entry->second == 'f') return std::holds_alternative<float>(msg->value);
    auto flag = std::get_if<bool>(&msg->value);
    if (!flag) return false;
    if (name.starts_with("VS_")) voxel_controls = true;
    return true;
}

bool moekoe_datagram(std::span<const std::uint8_t> packet, bool& voxel_controls) {
    static constexpr std::array<std::uint8_t, 16> immediate{
        '#','b','u','n','d','l','e',0, 0,0,0,0,0,0,0,1};
    if (packet.size() > 65507 || packet.empty()) return false;
    if (!std::ranges::starts_with(packet, immediate)) return moekoe_message(packet, voxel_controls);
    packet = packet.subspan(immediate.size());
    if (packet.empty()) return false;
    while (!packet.empty()) {
        if (packet.size() < 4) return false;
        std::uint32_t size = 0;
        for (auto byte : packet.first(4)) size = (size << 8) | byte;
        packet = packet.subspan(4);
        if (size > packet.size() || !moekoe_message(packet.first(size), voxel_controls)) return false;
        packet = packet.subspan(size);
    }
    return true;
}
} // namespace

void Runtime::load(const fs::path& directory, const fs::path& config_file) {
    if (!config_file_.empty()) throw std::logic_error("Runtime already loaded");
    if (config_file.empty()) throw std::invalid_argument("A config file path is required");
    std::vector<Module> found;
    for (const auto& entry : fs::directory_iterator(directory)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".json") continue;
        try {
            found.push_back(parse_module(entry.path()));
        } catch (const std::exception& error) {
            throw std::runtime_error(entry.path().filename().string() + ": " + error.what());
        }
    }
    std::ranges::sort(found, {}, &Module::id);
    for (size_t i = 1; i < found.size(); ++i)
        if (found[i].id == found[i - 1].id) throw std::runtime_error("Duplicate module: " + found[i].id);
    if (fs::exists(config_file)) {
        try {
            const auto config = read_json(config_file);
            fields(config, {"schema", "enabled"});
            check_schema(config);
            const auto& flags = config.at("enabled");
            if (!flags.is_object()) throw std::runtime_error("enabled must be an object");
            for (auto& module : found) module.enabled = flags.value(module.id, module.enabled);
        } catch (const std::exception& error) {
            throw std::runtime_error(config_file.string() + ": " + error.what());
        }
    }
    modules_ = std::move(found);
    config_file_ = config_file;
}

bool Runtime::moekoe_enabled() const {
    const auto it = std::ranges::find(modules_, Builtin::moekoe, &Module::builtin);
    return it != modules_.end() && it->enabled;
}

bool Runtime::plugin_packet(std::span<const std::uint8_t> osc) {
    bool voxel_controls = false;
    if (!moekoe_enabled() || !moekoe_datagram(osc, voxel_controls)) return false;
    outgoing_.push_back({"moekoe", Bytes(osc.begin(), osc.end()), voxel_controls});
    return true;
}

bool Runtime::plugin_face(std::span<const std::uint8_t> channels) {
    const auto it = std::ranges::find(modules_, Builtin::moekoe, &Module::builtin);
    if (it == modules_.end() || !it->enabled || channels.size() != 102) return false;
    // The legacy sender uses an all-zero frame to end its subtitle session.
    if (std::ranges::all_of(channels, [](auto byte) { return byte == 0; })) {
        if (face_contributors_.erase(it->id)) {
            face_.release(it->id);
            face_dirty_ = true;
        }
        face_heartbeat_ = false;
        return true;
    }
    if (it->face_channels.empty()) return true;
    for (const auto& key : it->face_channels)
        face_.set(it->id, key, it->face_priority, channels[FaceMux::key_index(key)]);
    face_contributors_.insert(it->id);
    face_dirty_ = true;
    face_heartbeat_ = true;
    return true;
}

void Runtime::plugin_stopped() {
    std::erase_if(outgoing_, [](const auto& item) { return item.module == "moekoe"; });
    if (face_contributors_.erase("moekoe")) {
        face_.release("moekoe");
        face_dirty_ = true;
    }
    face_heartbeat_ = false;
    // A fresh child starts its commit toggle at false. Reset it along with
    // visibility even if the old child already hid its last subtitle.
    if (voxel_controls_owned_ && std::ranges::none_of(outgoing_,
            [](const auto& item) { return item.module.empty(); })) {
        outgoing_.push_back({{}, encode("/avatar/parameters/VS_Active", false), {}});
        outgoing_.push_back({{}, encode("/avatar/parameters/VS_ClearTrigger", false), {}});
        outgoing_.push_back({{}, encode("/avatar/parameters/VS_CommitToggle", false), true});
    }
}

void Runtime::route(const Module& module, const Route& binding, const Value& value,
                    std::string_view source_address) {
    if (binding.kind == RouteKind::osc) {
        if (binding.target != source_address) outgoing_.push_back({module.id, encode(binding.target, value), {}});
    } else if (auto byte = face_byte(value)) {
        face_.set(module.id, binding.target, binding.priority, *byte);
        face_contributors_.insert(module.id);
        face_dirty_ = true;
    }
}

void Runtime::set_enabled(std::string_view id, bool enabled) {
    auto it = std::ranges::find(modules_, id, &Module::id);
    if (it == modules_.end()) throw std::invalid_argument("Unknown module: " + std::string(id));
    if (it->enabled == enabled) return;
    save_config(config_file_, modules_, id, enabled);
    it->enabled = enabled;
    if (!enabled) {
        if (it->builtin == Builtin::moekoe) { plugin_stopped(); return; }
        std::erase_if(outgoing_, [&](const auto& item) { return item.module == id; });
        if (face_contributors_.erase(it->id)) {
            face_.release(id);
            face_dirty_ = true;
        }
        return;
    }
    for (const auto& binding : it->routes) {
        auto current = state_.find(binding.state);
        if (current != state_.end()) {
            const auto key = std::string_view(current->first);
            route(*it, binding, current->second, key.starts_with("osc:") ? key.substr(4) : std::string_view{});
        }
    }
}

void Runtime::update(std::string_view key, Value value, std::string_view source_address) {
    const std::string name(key);
    auto it = state_.find(name);
    if (it != state_.end() && it->second == value) return;
    auto& current = state_.insert_or_assign(name, std::move(value)).first->second;
    for (const auto& module : modules_)
        if (module.enabled)
            for (const auto& binding : module.routes)
                if (binding.state == key) route(module, binding, current, source_address);
}

void Runtime::publish(std::string_view key, Value value) { update(key, std::move(value), {}); }
void Runtime::receive(const Message& msg) {
    if (msg.address == "/avatar/change" && std::holds_alternative<std::string>(msg.value)) {
        for (const auto& id : face_contributors_) face_.release(id);
        face_contributors_.clear();
        sent_face_.clear();
        face_dirty_ = false;
        avatar_face_capable_ = false;
        face_heartbeat_ = false;
        voxel_controls_owned_ = false;
        state_.clear();
        outgoing_.clear();
    } else if (msg.address == "/avatar/avatarfullfacetracking") {
        const auto* supported = std::get_if<bool>(&msg.value);
        if (!supported) return;
        if (avatar_face_capable_ != *supported) {
            sent_face_.clear();
            face_dirty_ = face_dirty_ || !face_contributors_.empty();
            avatar_face_capable_ = *supported;
        }
    }
    update("osc:" + msg.address, msg.value, msg.address);
}

void Runtime::flush(const std::function<void(const Bytes&)>& send) {
    while (!outgoing_.empty()) {
        const auto& next = outgoing_.front();
        send(next.packet);
        if (next.updates_voxel_ownership) voxel_controls_owned_ = !next.module.empty();
        outgoing_.pop_front();
    }
    if (avatar_face_capable_ && face_dirty_) {
        auto packet = face_.packet();
        if (face_heartbeat_ || packet != sent_face_) {
            send(packet);
            sent_face_ = std::move(packet);
        }
        face_dirty_ = false;
        face_heartbeat_ = false;
    }
}

void Runtime::shutdown(const std::function<void(const Bytes&)>& send) {
    outgoing_.clear();
    if (voxel_controls_owned_) {
        send(encode("/avatar/parameters/VS_Active", false));
        send(encode("/avatar/parameters/VS_ClearTrigger", false));
        send(encode("/avatar/parameters/VS_CommitToggle", false));
        voxel_controls_owned_ = false;
    }
    for (const auto& id : face_contributors_) face_.release(id);
    face_contributors_.clear();
    face_dirty_ = false;
    if (avatar_face_capable_ && !sent_face_.empty()) {
        auto neutral = face_.packet();
        if (sent_face_ != neutral) send(neutral);
        sent_face_.clear();
    }
}
} // namespace host
