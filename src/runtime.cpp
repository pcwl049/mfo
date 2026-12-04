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

Module parse_module(const fs::path& path) {
    const auto json = read_json(path);
    fields(json, {"schema", "id", "name", "description", "enabled", "pending_validation", "routes"});
    check_schema(json);
    Module mod;
    mod.id = text_field(json, "id");
    if (mod.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789._-") != std::string::npos)
        throw std::runtime_error("Module id must use lowercase ASCII letters, digits, ., _ or -");
    mod.name = text_field(json, "name");
    mod.description = json.value("description", std::string{});
    mod.enabled = json.value("enabled", false);
    mod.pending_validation = json.value("pending_validation", false);
    const auto& routes = json.at("routes");
    if (!routes.is_array()) throw std::runtime_error("routes must be an array");
    std::set<std::string> face_keys;
    for (const auto& item : routes) {
        const bool face = item.contains("face");
        if (face == item.contains("osc")) throw std::runtime_error("A route needs one OSC address or face key");
        Route route{face ? RouteKind::face : RouteKind::osc, text_field(item, "state"),
                    text_field(item, face ? "face" : "osc")};
        if (face) {
            fields(item, {"state", "face", "priority"});
            if (!FaceMux::valid_key(route.target) || !face_keys.insert(route.target).second)
                throw std::runtime_error("Unknown or repeated face key: " + route.target);
            if (item.contains("priority")) {
                const auto& priority = item.at("priority");
                if (!priority.is_number_integer() || priority < -100000 || priority > 100000)
                    throw std::runtime_error("priority must be an integer in [-100000,100000]");
                route.priority = priority.get<int>();
            }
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

Json read_settings(const fs::path& path) {
    if (!fs::exists(path)) return Json{{"schema", 1}, {"enabled", Json::object()}};
    auto settings = read_json(path);
    check_schema(settings);
    if (!settings.at("enabled").is_object())
        throw std::runtime_error("enabled must be an object");
    return settings;
}

void save_config(const fs::path& path, std::string_view id, bool enabled) {
    // Preserve settings for temporarily absent manifests and other host options.
    auto settings = read_settings(path);
    settings["enabled"][std::string(id)] = enabled;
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
        output << settings.dump(2) << '\n';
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
} // namespace

void Runtime::load(const fs::path& directory, const fs::path& config_file) {
    if (!config_file_.empty()) throw std::logic_error("Runtime already loaded");
    if (config_file.empty()) throw std::invalid_argument("A config file path is required");
    std::vector<Module> found;
    // An installation with no external modules can still receive OSC and
    // discover avatars. Surface directory/access errors for existing paths.
    const auto entries = fs::exists(directory) ? fs::directory_iterator(directory) : fs::directory_iterator{};
    for (const auto& entry : entries) {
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
            const auto config = read_settings(config_file);
            const auto& flags = config.at("enabled");
            for (auto& module : found) module.enabled = flags.value(module.id, module.enabled);
        } catch (const std::exception& error) {
            throw std::runtime_error(config_file.string() + ": " + error.what());
        }
    }
    modules_ = std::move(found);
    config_file_ = config_file;
}

void Runtime::route(const Module& module, const Route& binding, const Value& value,
                    std::string_view source_address) {
    if (binding.kind == RouteKind::osc) {
        if (binding.target != source_address) outgoing_.emplace_back(module.id, encode(binding.target, value));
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
    save_config(config_file_, id, enabled);
    it->enabled = enabled;
    if (!enabled) {
        std::erase_if(outgoing_, [&](const auto& item) { return item.first == id; });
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
void Runtime::clear_avatar() {
    for (const auto& id : face_contributors_) face_.release(id);
    face_contributors_.clear();
    sent_face_.clear();
    face_dirty_ = false;
    avatar_face_capable_ = false;
    state_.clear();
    outgoing_.clear();
}

void Runtime::receive(const Message& msg) {
    if (msg.address == "/avatar/change" && std::holds_alternative<std::string>(msg.value)) {
        clear_avatar();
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
        send(outgoing_.front().second);
        outgoing_.pop_front();
    }
    if (avatar_face_capable_ && face_dirty_) {
        auto packet = face_.packet();
        if (packet != sent_face_) {
            send(packet);
            sent_face_ = std::move(packet);
        }
        face_dirty_ = false;
    }
}

void Runtime::shutdown(const std::function<void(const Bytes&)>& send) {
    outgoing_.clear();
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
