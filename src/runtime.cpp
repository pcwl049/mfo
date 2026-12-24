#include "runtime.hpp"
#include "path_write_lock.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <system_error>
#include <utility>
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

bool player_parameter(std::string_view address) {
    constexpr std::string_view prefix = "/avatar/parameters/";
    return address.starts_with(prefix) && address.size() > prefix.size();
}

bool same_filename(const fs::path& a, const fs::path& b) {
#ifdef _WIN32
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
#else
    return a == b;
#endif
}

Json read_json(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        const auto name = path.u8string();
        throw std::ios_base::failure("Cannot open " + std::string(name.begin(), name.end()));
    }
    input.exceptions(std::ios::badbit);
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

int bounded_integer(const Json& value, std::string_view name, int min, int max) {
    if (value.is_number_unsigned()) {
        const auto number = value.get<std::uint64_t>();
        if (number <= static_cast<std::uint64_t>(max) && number >= static_cast<std::uint64_t>(std::max(min, 0)))
            return static_cast<int>(number);
    } else if (value.is_number_integer()) {
        const auto number = value.get<std::int64_t>();
        if (number >= min && number <= max) return static_cast<int>(number);
    }
    throw std::runtime_error(std::string(name) + " must be an integer in [" +
                             std::to_string(min) + "," + std::to_string(max) + "]");
}

bool local_osc_control(const Route& route) {
    return route.kind == RouteKind::osc && !route.state.starts_with("osc:");
}

ControlStatus control_value_status(const Route& route, const Value& value) {
    switch (route.control) {
    case ControlKind::toggle:
        if (std::holds_alternative<bool>(value)) return ControlStatus::observed;
        break;
    case ControlKind::select:
        if (const auto* number = std::get_if<std::int32_t>(&value))
            return std::ranges::contains(route.options, *number, &ControlOption::value) ?
                ControlStatus::observed : ControlStatus::invalid_value;
        break;
    case ControlKind::slider:
        if (const auto* number = std::get_if<float>(&value))
            return *number >= 0.f && *number <= 1.f ? ControlStatus::observed : ControlStatus::invalid_value;
        break;
    }
    return ControlStatus::type_mismatch;
}

bool valid_control_value(const Route& route, const Value& value) {
    return control_value_status(route, value) == ControlStatus::observed;
}

const Route* find_control(const Module& module, std::string_view state) {
    const auto it = std::ranges::find_if(module.routes, [&](const Route& route) {
        return route.state == state && local_osc_control(route);
    });
    return it == module.routes.end() ? nullptr : &*it;
}

void parse_control(Route& route, const Json& item) {
    route.explicit_control = item.contains("control") || item.contains("visible_when");
    if (item.contains("control")) {
        const auto kind = text_field(item, "control");
        if (kind == "toggle") route.control = ControlKind::toggle;
        else if (kind == "select") route.control = ControlKind::select;
        else if (kind != "slider") throw std::runtime_error("Unknown OSC control: " + kind);
    }
    if (route.control != ControlKind::select) {
        if (item.contains("options")) throw std::runtime_error("Only select controls support options");
        return;
    }

    const auto& options = item.at("options");
    if (!options.is_array() || options.empty())
        throw std::runtime_error("Select options must be a nonempty array");
    std::set<std::string> labels;
    std::set<std::int32_t> values;
    for (const auto& option : options) {
        fields(option, {"label", "value"});
        auto label = text_field(option, "label");
        const auto value = static_cast<std::int32_t>(bounded_integer(option.at("value"), "Option value",
            std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max()));
        if (!labels.insert(label).second || !values.insert(value).second)
            throw std::runtime_error("Select option labels and values must be unique");
        route.options.push_back({std::move(label), value});
    }
}

void parse_control_conditions(Module& module, const Json& routes) {
    std::map<std::string_view, const Route*> controls;
    std::set<std::string_view> face_states;
    for (const auto& route : module.routes) {
        if (local_osc_control(route)) controls.try_emplace(route.state, &route);
        else if (route.kind == RouteKind::face) face_states.insert(route.state);
    }

    std::map<std::string_view, std::vector<std::string_view>> dependents;
    std::map<std::string_view, std::size_t> incoming;
    for (std::size_t i = 0; i < module.routes.size(); ++i) {
        const auto& item = routes[i];
        if (!item.contains("visible_when")) continue;
        auto& route = module.routes[i];
        const auto& condition = item.at("visible_when");
        fields(condition, {"state", "equals"});
        auto state = text_field(condition, "state");
        const auto dependency = controls.find(state);
        if (dependency == controls.end() || state == route.state)
            throw std::runtime_error("visible_when must reference another local OSC control: " + state);
        const auto* source = dependency->second;

        const auto& equals = condition.at("equals");
        Value expected;
        if (source->control == ControlKind::toggle && equals.is_boolean()) {
            expected = equals.get<bool>();
        } else if (source->control == ControlKind::select && equals.is_number_integer()) {
            expected = static_cast<std::int32_t>(bounded_integer(equals, "visible_when equals",
                std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max()));
        } else if (source->control == ControlKind::slider && equals.is_number() && equals >= 0 && equals <= 1) {
            expected = equals.get<float>();
        } else {
            throw std::runtime_error("visible_when equals does not match control: " + state);
        }
        if (!valid_control_value(*source, expected))
            throw std::runtime_error("visible_when equals is not a declared option: " + state);
        route.visible_when = ControlCondition{std::move(state), expected};
        dependents[source->state].push_back(route.state);
        incoming.try_emplace(source->state, 0);
        ++incoming[route.state];
    }

    for (const auto& route : module.routes) {
        if (!local_osc_control(route)) continue;
        if (route.explicit_control && face_states.contains(route.state))
            throw std::runtime_error("Explicit OSC control shares state with a face route: " + route.state);
        const auto& first = *controls.at(route.state);
        if (&first == &route) continue;
        if (first.control != route.control || first.options != route.options ||
            first.visible_when != route.visible_when)
            throw std::runtime_error("Conflicting OSC controls share state: " + route.state);
    }

    std::vector<std::string_view> ready;
    for (const auto& [state, count] : incoming)
        if (!count) ready.push_back(state);
    for (std::size_t i = 0; i < ready.size(); ++i)
        if (const auto it = dependents.find(ready[i]); it != dependents.end())
            for (const auto state : it->second)
                if (--incoming.at(state) == 0) ready.push_back(state);
    if (ready.size() != incoming.size())
        throw std::runtime_error("visible_when contains a cycle");
}

FaceInput parse_face_input(const Json& json) {
    fields(json, {"listen_port", "channels", "priority", "timeout_ms"});
    FaceInput input;
    input.listen_port = static_cast<std::uint16_t>(bounded_integer(json.at("listen_port"), "listen_port", 1, 65535));
    if (json.contains("priority")) input.priority = bounded_integer(json.at("priority"), "priority", -100000, 100000);
    if (json.contains("timeout_ms"))
        input.timeout = std::chrono::milliseconds(bounded_integer(json.at("timeout_ms"), "timeout_ms", 50, 5000));
    const auto& channels = json.at("channels");
    if (channels == "all") {
        input.channels.set();
    } else {
        if (!channels.is_array() || channels.empty())
            throw std::runtime_error("face_input channels must be a nonempty array or \"all\"");
        for (const auto& item : channels) {
            const auto& key = item.get_ref<const std::string&>();
            const auto index = FaceMux::key_index(key);
            if (index >= input.channels.size() || input.channels.test(index))
                throw std::runtime_error("Unknown or repeated face key: " + key);
            input.channels.set(index);
        }
    }
    return input;
}

} // namespace

Module parse_manifest(const fs::path& path) {
    const auto json = read_json(path);
    fields(json, {"schema", "id", "name", "description", "enabled", "pending_validation", "routes", "version", "avatar_ids", "face_refresh_hz", "face_input"});
    check_schema(json);
    Module mod;
    mod.path = fs::absolute(path).lexically_normal();
    if (json.contains("face_refresh_hz")) {
        const auto& hz = json.at("face_refresh_hz");
        if (!hz.is_number_integer() || hz < 1 || hz > 30)
            throw std::runtime_error("face_refresh_hz must be an integer in [1,30]");
        mod.face_refresh_hz = hz.get<int>();
    }
    if (json.contains("avatar_ids")) {
        mod.avatar_ids = json.at("avatar_ids").get<std::vector<std::string>>();
        if (mod.avatar_ids.empty()) throw std::runtime_error("avatar_ids must contain at least one ID");
        std::set<std::string> unique_ids;
        for (const auto& id : mod.avatar_ids)
            if (id.empty() || id.find('\0') != id.npos || !unique_ids.insert(id).second)
                throw std::runtime_error("avatar_ids must contain unique, nonempty ID strings");
    }
    if (json.contains("version")) mod.version = text_field(json, "version");
    mod.id = text_field(json, "id");
    if (mod.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789._-") != std::string::npos)
        throw std::runtime_error("Module id must use lowercase ASCII letters, digits, ., _ or -");
    mod.name = text_field(json, "name");
    mod.description = json.value("description", std::string{});
    mod.enabled = json.value("enabled", false);
    mod.pending_validation = json.value("pending_validation", false);
    if (json.contains("face_input")) mod.face_input = parse_face_input(json.at("face_input"));
    const auto& routes = json.at("routes");
    if (!routes.is_array()) throw std::runtime_error("routes must be an array");
    std::set<std::string> face_keys;
    for (const auto& item : routes) {
        const bool face = item.contains("face");
        if (face == item.contains("osc")) throw std::runtime_error("A route needs one OSC address or face key");
        Route route{face ? RouteKind::face : RouteKind::osc, text_field(item, "state"),
                    text_field(item, face ? "face" : "osc"), 0, {}, {}, false,
                    ControlKind::slider, {}, {}, false};
        if (item.contains("label")) route.label = text_field(item, "label");
        if (face) {
            fields(item, {"state", "face", "priority", "initial", "label", "toggle"});
            route.toggle = item.value("toggle", false);
            if (route.toggle && route.state.starts_with("osc:"))
                throw std::runtime_error("Face toggle requires a local input");
            if (item.contains("initial")) {
                const auto& initial = item.at("initial");
                if (!initial.is_number() || initial < 0 || initial > 1)
                    throw std::runtime_error("Face route initial value must be in [0,1]");
                route.initial = initial.get<float>();
                if (route.toggle && *route.initial != 0.f && *route.initial != 1.f)
                    throw std::runtime_error("Face toggle initial value must be 0 or 1");
            }
            if (!FaceMux::valid_key(route.target) || !face_keys.insert(route.target).second)
                throw std::runtime_error("Unknown or repeated face key: " + route.target);
            if (item.contains("priority"))
                route.priority = bounded_integer(item.at("priority"), "priority", -100000, 100000);
        } else {
            if (local_osc_control(route)) {
                fields(item, {"state", "osc", "label", "control", "options", "visible_when"});
                parse_control(route, item);
            } else {
                fields(item, {"state", "osc", "label"});
            }
            const auto& addr = route.target;
            if (addr.front() != '/' || addr.find_first_of(" #*,?[]{}") != std::string::npos ||
                addr.find("//") != std::string::npos || addr == face_address ||
                std::ranges::any_of(addr, [](unsigned char c) { return c < 32 || c == 127; }))
                throw std::runtime_error("Invalid or reserved OSC address: " + addr);
        }
        mod.routes.push_back(std::move(route));
    }
    parse_control_conditions(mod, routes);
    if (mod.face_input && !face_keys.empty())
        throw std::runtime_error("face_input cannot be combined with face routes");
    if (mod.face_refresh_hz && face_keys.empty() && !mod.face_input)
        throw std::runtime_error("face_refresh_hz requires a face route or face_input");
    return mod;
}

namespace {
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
    PathWriteLock lock(path);
    auto settings = read_settings(path);
    auto& flags = settings["enabled"];
    if (flags.contains(id) && flags.at(id) == enabled) return;
    flags[std::string(id)] = enabled;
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
    directory_ = fs::absolute(directory).lexically_normal();
    config_file_ = fs::absolute(config_file).lexically_normal();
    reload();
}

bool Runtime::reload() {
    if (config_file_.empty()) throw std::logic_error("Runtime not initialized");
    needs_rescan_ = false;
    auto diagnostic = [&](const std::exception& error) -> std::string {
        if (dynamic_cast<const std::system_error*>(&error)) needs_rescan_ = true;
        // ModuleIssue.path already identifies the Unicode path. Filesystem
        // what() can contain system-codepage text, unsuitable for a UTF-8 UI.
        if (auto fs_error = dynamic_cast<const fs::filesystem_error*>(&error))
            return "Cannot read filesystem entry (error " + std::to_string(fs_error->code().value()) + ")";
        return error.what();
    };
    std::map<fs::path, const Module*> previous;
    for (const auto& module : modules_) previous.emplace(module.path, &module);
    std::map<fs::path, Module> chosen;
    std::map<fs::path, ModuleIssue> problems;

    // A rejected edit keeps that file's previous working declaration.
    auto reject = [&](const fs::path& path, const std::string& message) {
        if (problems.contains(path)) return;
        auto old = previous.find(path);
        if (old == previous.end()) chosen.erase(path);
        else chosen.insert_or_assign(path, *old->second);
        problems.emplace(path, ModuleIssue{path, message, old != previous.end()});
    };
    // A failed directory/config read isn't proof that all modules were removed.
    // Keep the active catalog until a complete scan can commit.
    auto scan_error = [&](const fs::path& path, const std::exception& error) {
        std::vector<ModuleIssue> issues{{path, diagnostic(error), !modules_.empty()}};
        if (issues == issues_) return false;
        issues_ = std::move(issues);
        ++revision_;
        return true;
    };
    Json settings;
    try { settings = read_settings(config_file_); }
    catch (const std::exception& e) { return scan_error(config_file_, e); }

    try {
        const auto entries = fs::exists(directory_) ? fs::directory_iterator(directory_) : fs::directory_iterator{};
        for (const auto& entry : entries) {
            const auto& path = entry.path();
            if (!same_filename(path.extension(), ".json") || same_filename(path, config_file_)) continue;
            try {
                if (!entry.is_regular_file()) continue;
                auto module = parse_manifest(path);
                module.enabled = settings.at("enabled").value(module.id, module.enabled);
                chosen.emplace(path, std::move(module));
            } catch (const std::exception& e) { reject(path, diagnostic(e)); }
        }
    } catch (const fs::filesystem_error& e) { return scan_error(directory_, e); }

    // Restoring an old declaration can reintroduce another ID into contention.
    // Each pass rejects at least one candidate; previously active IDs are unique.
    for (;;) {
        std::map<std::string, std::vector<fs::path>> owners;
        for (const auto& [path, module] : chosen) owners[module.id].push_back(path);
        bool conflict = false;
        for (const auto& [id, paths] : owners) {
            if (paths.size() < 2) continue;
            conflict = true;
            for (const auto& path : paths) reject(path, "Duplicate module ID: " + id);
        }
        if (!conflict) break;
    }

    std::vector<Module> next;
    for (auto& [path, module] : chosen) {
        // A disabled override also applies to a retained, last-good declaration.
        const auto& flags = settings.at("enabled");
        auto flag = flags.find(module.id);
        if (flag != flags.end() && flag->is_boolean()) module.enabled = flag->get<bool>();
        next.push_back(std::move(module));
    }
    std::ranges::sort(next, {}, &Module::id);
    std::vector<ModuleIssue> issues;
    for (auto& [path, issue] : problems) issues.push_back(std::move(issue));
    if (next == modules_ && issues == issues_) return false;

    // Metadata-only edits and unrelated diagnostics never replay OSC values.
    auto matching_module = [this](const auto& catalog, const Module& module) -> const Module* {
        const auto it = std::ranges::lower_bound(catalog, module.id, {}, &Module::id);
        return it != catalog.end() && it->id == module.id && it->enabled &&
               it->path == module.path && applies_to_avatar(*it) == applies_to_avatar(module) ? &*it : nullptr;
    };
    for (const auto& old : modules_) {
        if (!old.enabled) continue;
        const auto* replacement = matching_module(next, old);
        if (!replacement || replacement->routes != old.routes) release(old);
        if (old.face_input && (!replacement || replacement->face_input != old.face_input)) {
            discard_face_input(old.id);
            face_input_changes_.insert(old.id);
        }
    }
    for (const auto& module : next) {
        if (!module.enabled) continue;
        const auto* previous_module = matching_module(modules_, module);
        if (!previous_module || previous_module->routes != module.routes) replay(module);
    }
    modules_ = std::move(next);
    issues_ = std::move(issues);
    ++revision_;
    return true;
}

void Runtime::route(const Module& module, const Route& binding, const Value& value,
                    std::string_view source_address) {
    if (output_suspended()) return;
    if (binding.kind == RouteKind::osc) {
        if (binding.target == source_address) return;
        if ((binding.explicit_control || typed_control_states_.contains(binding.state)) &&
            !valid_control_value(binding, value)) return;
        if (!player_parameter(binding.target)) {
            outgoing_.push_back({{module.id}, encode(binding.target, value), {}, {}});
            return;
        }
        auto queued = std::ranges::find(outgoing_ | std::views::reverse, binding.target, &Outgoing::parameter);
        if (queued != outgoing_.rend()) {
            if (queued->desired == value) {
                if (!std::ranges::contains(queued->owners, module.id)) queued->owners.push_back(module.id);
                return;
            }
        } else if (const auto it = parameters_.find(binding.target); it != parameters_.end()) {
            const auto& p = it->second;
            if (p.sent) {
                // A different unconfirmed write might still arrive: allow the
                // user to countermand it even if the observed value matches.
                if (*p.sent == value && !(p.observed_since_send && p.observed != value)) return;
            } else if (p.observed == value) {
                return;
            }
        }
        outgoing_.push_back({{module.id}, encode(binding.target, value), binding.target, value});
    } else if (auto byte = face_byte(value)) {
        if (face_contributors_.insert(module.id).second) {
            for (const auto& route : module.routes) {
                if (route.kind == RouteKind::face && route.initial)
                    face_.set(module.id, route.target, route.priority, *face_byte(*route.initial));
            }
        }
        const auto level = binding.toggle ? static_cast<std::uint8_t>(*byte >= 128 ? 255 : 0) : *byte;
        face_.set(module.id, binding.target, binding.priority, level);
        face_dirty_ = true;
    }
}

void Runtime::set_enabled(std::string_view id, bool enabled) {
    auto it = std::ranges::find(modules_, id, &Module::id);
    if (it == modules_.end()) throw std::invalid_argument("Unknown module: " + std::string(id));
    save_config(config_file_, id, enabled);
    if (it->enabled == enabled) return;
    it->enabled = enabled;
    ++revision_;
    if (enabled) {
        replay(*it);
    } else {
        release(*it);
        if (it->face_input) {
            discard_face_input(it->id);
            face_input_changes_.insert(it->id);
        }
    }
}

void Runtime::release(const Module& module) {
    for (auto& item : outgoing_) std::erase(item.owners, module.id);
    std::erase_if(outgoing_, [](const auto& item) { return item.owners.empty(); });
    if (!module.face_input) release_face(module.id);
}

void Runtime::release_face(std::string_view id) {
    const auto contributor = face_contributors_.find(id);
    if (contributor == face_contributors_.end()) return;
    face_.release(id);
    face_contributors_.erase(contributor);
    face_dirty_ = !sent_face_.empty() || !face_contributors_.empty();
}

void Runtime::receive_face_frame(std::string_view id, const FaceFrame& frame,
                                 std::chrono::steady_clock::time_point now) {
    if (!accepts_face_input()) return;
    const auto module = std::ranges::lower_bound(modules_, id, {}, &Module::id);
    if (module == modules_.end() || module->id != id || !module->enabled ||
        !module->face_input || !applies_to_avatar(*module)) return;

    const auto& input = *module->face_input;
    face_deadlines_.insert_or_assign(module->id, now + input.timeout);
    face_contributors_.insert(module->id);
    face_.set(module->id, input.channels, input.priority, frame);
    face_dirty_ = true;
}

void Runtime::discard_face_input(std::string_view id) {
    const auto deadline = face_deadlines_.find(id);
    if (deadline == face_deadlines_.end()) return;
    release_face(id);
    face_deadlines_.erase(deadline);
}

void Runtime::invalidate_face_inputs(bool target_changed) {
    for (const auto& [id, deadline] : face_deadlines_) release_face(id);
    face_deadlines_.clear();
    ++face_input_generation_;
    if (target_changed) {
        sent_face_.clear();
        face_dirty_ = !face_contributors_.empty();
    }
}

std::set<std::string> Runtime::take_face_input_changes() {
    return std::exchange(face_input_changes_, {});
}

void Runtime::clear_face() {
    for (const auto& id : face_contributors_) face_.release(id);
    face_contributors_.clear();
    face_deadlines_.clear();
    ++face_input_generation_;
    face_dirty_ = false;
}

void Runtime::replay(const Module& module) {
    if (!applies_to_avatar(module)) return;
    for (const auto& binding : module.routes) {
        if (binding.kind == RouteKind::osc && player_parameter(binding.target)) continue;
        auto current = state_.find(binding.state);
        if (current != state_.end()) {
            const auto key = std::string_view(current->first);
            route(module, binding, current->second, key.starts_with("osc:") ? key.substr(4) : std::string_view{});
        }
    }
}

bool Runtime::has_explicit_control(std::string_view state) const {
    return std::ranges::any_of(modules_, [&](const Module& module) {
        return module.enabled && applies_to_avatar(module) &&
               std::ranges::any_of(module.routes, [&](const Route& route) {
                   return route.explicit_control && route.state == state;
               });
    });
}

void Runtime::update(std::string_view key, Value value, std::string_view source_address) {
    const std::string name(key);
    auto it = state_.find(name);
    const bool unchanged = it != state_.end() && it->second == value;
    if (unchanged && !source_address.empty()) return; // Repeated OSC stream sample.
    if (source_address.empty()) {
        // Preserve the type restriction for replay of a shared local state.
        if (has_explicit_control(key)) typed_control_states_.insert(name);
        else typed_control_states_.erase(name);
    }
    if (!unchanged) it = state_.insert_or_assign(name, std::move(value)).first;
    for (const auto& module : modules_) {
        if (!module.enabled || !applies_to_avatar(module)) continue;
        for (const auto& binding : module.routes) {
            if (binding.state != key) continue;
            // An explicit action may reassert the same input after a player edit.
            if (!unchanged || (binding.kind == RouteKind::osc && player_parameter(binding.target)))
                route(module, binding, it->second, source_address);
        }
    }
}

bool Runtime::publish(std::string_view key, Value value) {
    if (output_suspended()) return false;
    update(key, std::move(value), {});
    return true;
}

ControlState Runtime::control_state(const Route& route) const {
    if (!local_osc_control(route)) return {};
    const auto make_state = [&](const Value& value, ControlStatus status) -> ControlState {
        const auto validity = control_value_status(route, value);
        if (validity == ControlStatus::observed) return {value, status};
        if (status == ControlStatus::observed) return {{}, validity};
        return {};
    };
    if (!player_parameter(route.target)) {
        const auto it = state_.find(route.state);
        return it == state_.end() ? ControlState{} : make_state(it->second, ControlStatus::local);
    }

    const auto pending = std::ranges::find(outgoing_ | std::views::reverse, route.target, &Outgoing::parameter);
    if (pending != outgoing_.rend()) return make_state(pending->desired, ControlStatus::queued);
    if (const auto it = parameters_.find(route.target); it != parameters_.end()) {
        const auto& parameter = it->second;
        if (parameter.sent && !parameter.observed_since_send) return make_state(*parameter.sent, ControlStatus::sent);
        if (parameter.observed) return make_state(*parameter.observed, ControlStatus::observed);
    }
    return {};
}

std::optional<Value> Runtime::control_value(const Route& route) const {
    return control_state(route).value;
}

bool Runtime::control_visible(const Module& module, const Route& route) const {
    const auto* current = &route;
    for (std::size_t depth = 0; current->visible_when; ++depth) {
        if (depth >= module.routes.size()) return false;
        const auto& condition = *current->visible_when;
        current = find_control(module, condition.state);
        if (!current || control_value(*current) != condition.equals) return false;
    }
    return true;
}

void Runtime::set_output_suspended(bool suspended) {
    if (suspended && !output_suspended_) clear_avatar();
    output_suspended_ = suspended;
}
void Runtime::set_user_paused(bool paused) {
    if (user_paused_ == paused) return;
    user_paused_ = paused;
    if (!paused) return;
    // Pause only local output. Do not discard a confirmed peer, its avatar,
    // or observed feedback, and never replay already queued control samples.
    outgoing_.clear();
    clear_face();
    sent_face_.clear();
    typed_control_states_.clear();
    std::erase_if(state_, [](const auto& entry) {
        return entry.first != "osc:/avatar/change" &&
               entry.first != "osc:/avatar/avatarfullfacetracking";
    });
}
bool Runtime::applies_to_avatar(const Module& module) const {
    return module.avatar_ids.empty() || std::ranges::contains(module.avatar_ids, avatar_id_);
}

void Runtime::clear_avatar() {
    avatar_id_.clear();
    clear_face();
    sent_face_.clear();
    avatar_face_capable_ = false;
    state_.clear();
    typed_control_states_.clear();
    parameters_.clear();
    outgoing_.clear();
}

const Value* Runtime::observed_parameter(std::string_view address) const {
    auto it = parameters_.find(address);
    return it == parameters_.end() || !it->second.observed ? nullptr : &*it->second.observed;
}

void Runtime::observe_parameter(std::string_view address, Value value) {
    if (!player_parameter(address)) return;
    auto& parameter = parameters_[std::string(address)];
    parameter.observed = std::move(value);
    parameter.observed_since_send = true;
}

void Runtime::receive(const Message& msg) {
    if (output_suspended() && msg.address != "/avatar/change" && msg.address != "/avatar/avatarfullfacetracking") {
        // Feedback remains authoritative. Control inputs received before the
        // destination is confirmed or while the user pauses are not replayed.
        observe_parameter(msg.address, msg.value);
        return;
    }
    if (player_parameter(msg.address)) {
        auto& parameter = parameters_[msg.address];
        parameter.observed = msg.value;
        parameter.sent.reset();
        parameter.observed_since_send = true;
        // Even a repeated sample supersedes queued commands and failed retries.
        std::erase_if(outgoing_, [&](const auto& item) { return item.parameter == msg.address; });
    } else if (msg.address == "/avatar/change" && std::holds_alternative<std::string>(msg.value)) {
        clear_avatar();
        avatar_id_ = std::get<std::string>(msg.value);
    } else if (msg.address == "/avatar/avatarfullfacetracking") {
        const auto* supported = std::get_if<bool>(&msg.value);
        if (!supported) return;
        if (avatar_face_capable_ != *supported) {
            sent_face_.clear();
            if (!*supported) invalidate_face_inputs();
            face_dirty_ = face_dirty_ || !face_contributors_.empty();
            avatar_face_capable_ = *supported;
        }
    }
    update("osc:" + msg.address, msg.value, msg.address);
}

void Runtime::flush(const std::function<void(const Bytes&)>& send,
                    std::chrono::steady_clock::time_point now) {
    std::erase_if(face_deadlines_, [&](const auto& deadline) {
        if (now < deadline.second) return false;
        release_face(deadline.first);
        return true;
    });
    if (output_suspended()) return;
    while (!outgoing_.empty()) {
        const auto& item = outgoing_.front();
        send(item.packet);
        if (!item.parameter.empty()) {
            auto& parameter = parameters_[item.parameter];
            parameter.sent = item.desired;
            parameter.observed_since_send = false;
        }
        outgoing_.pop_front();
    }
    if (!avatar_face_capable_) return;
    int refresh_hz = 0;
    for (const auto& module : modules_)
        if (module.face_refresh_hz && face_contributors_.contains(module.id))
            refresh_hz = std::max(refresh_hz, module.face_refresh_hz);
    const bool refresh_due = refresh_hz &&
        now - last_face_sent_ >= std::chrono::microseconds(1000000 / refresh_hz);
    if (face_dirty_ || refresh_due) {
        auto packet = face_.packet();
        if (refresh_due || packet != sent_face_) {
            send(packet);
            sent_face_ = std::move(packet);
            last_face_sent_ = now;
        }
        face_dirty_ = false;
    }
}

void Runtime::shutdown(const std::function<void(const Bytes&)>& send) {
    outgoing_.clear();
    clear_face();
    if (avatar_face_capable_ && !sent_face_.empty()) {
        auto neutral = face_.packet();
        if (sent_face_ != neutral) send(neutral);
        sent_face_.clear();
    }
}
} // namespace host
