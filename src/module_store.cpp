#include "module_store.hpp"
#include "path_write_lock.hpp"

#include <windows.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <system_error>

namespace host {
namespace {
namespace fs = std::filesystem;

std::string utf8(const fs::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

class StagedManifest {
public:
    fs::path path;
    void copy_from(const fs::path& source, const fs::path& directory) {
        std::ifstream in(source, std::ios::binary);
        if (!in) throw std::runtime_error("Cannot read manifest: " + utf8(source));
        std::ofstream output;
        for (unsigned serial = 0;; ++serial) {
            auto name = L".module-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                        std::to_wstring(serial) + L".tmp";
            auto candidate = directory / name;
            output.open(candidate, std::ios::binary | std::ios::noreplace);
            if (output) { path = std::move(candidate); break; }
            if (!fs::exists(candidate)) throw std::runtime_error("Cannot stage manifest in " + utf8(directory));
        }
        output.exceptions(std::ios::badbit | std::ios::failbit);
        std::array<char, 16384> data;
        do {
            in.read(data.data(), data.size());
            output.write(data.data(), in.gcount());
        } while (in);
        if (!in.eof()) throw std::runtime_error("Cannot copy manifest: " + utf8(source));
        output.close();
    }
    void apply(const fs::path& destination, bool replace) {
        DWORD flags = MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0);
        if (!MoveFileExW(path.c_str(), destination.c_str(), flags))
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                    "Cannot install manifest at " + utf8(destination));
        path.clear();
    }
    ~StagedManifest() { if (!path.empty()) DeleteFileW(path.c_str()); }
};

void check_conflicts(const Runtime& runtime, std::string_view id) {
    for (const auto& issue : runtime.issues()) {
        std::optional<Module> rejected;
        try { rejected = parse_manifest(issue.path); }
        catch (const std::exception&) { continue; }
        if (rejected->id == id)
            throw std::runtime_error("Module ID is in conflict: " + std::string(id) + " (" + utf8(issue.path) + ")");
    }
}

void verify_catalogue_target(const Module& target, const fs::path& directory) {
    const auto attrs = GetFileAttributesW(target.path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        !fs::equivalent(target.path.parent_path(), directory) || parse_manifest(target.path).id != target.id)
        throw std::runtime_error("Module file is no longer a regular catalogue entry: " + utf8(target.path));
}

ModuleMutation commit_manifest(const fs::path& source, const fs::path& directory,
                               const fs::path& config_file, bool update) {
    PathWriteLock catalog_lock(directory);
    Runtime runtime;
    runtime.load(directory, config_file);
    fs::create_directories(directory);
    StagedManifest staged;
    staged.copy_from(source, directory);
    auto module = parse_manifest(staged.path);
    check_conflicts(runtime, module.id);
    const auto& entries = runtime.modules();
    auto match = std::ranges::find(entries, module.id, &Module::id);
    fs::path destination;
    if (update) {
        if (match == entries.end()) throw std::runtime_error("No installed module to update: " + module.id);
        verify_catalogue_target(*match, directory);
        destination = match->path;
    } else {
        if (match != entries.end()) throw std::runtime_error("Module already installed: " + module.id);
        destination = directory / ("module-" + module.id + ".json");
    }
    if (fs::exists(config_file) && fs::exists(destination) && fs::equivalent(config_file, destination))
        throw std::runtime_error("Module target is the settings file");
    auto normalized_dest = fs::weakly_canonical(destination).native();
    auto normalized_config = fs::weakly_canonical(config_file).native();
    if (CompareStringOrdinal(normalized_dest.c_str(), -1, normalized_config.c_str(), -1, TRUE) == CSTR_EQUAL)
        throw std::runtime_error("Module target is the settings file");
    staged.apply(destination, update);
    return {module.id, module.name.empty() ? module.id : module.name, std::move(destination)};
}
} // namespace

ModuleMutation install_manifest(const fs::path& source, const fs::path& directory, const fs::path& config_file) {
    return commit_manifest(source, directory, config_file, false);
}

ModuleMutation update_manifest(const fs::path& source, const fs::path& directory, const fs::path& config_file) {
    return commit_manifest(source, directory, config_file, true);
}

ModuleMutation remove_manifest(std::string_view id, const fs::path& directory, const fs::path& config_file) {
    PathWriteLock catalog_lock(directory);
    Runtime runtime;
    runtime.load(directory, config_file);
    check_conflicts(runtime, id);
    const auto& entries = runtime.modules();
    auto match = std::ranges::find(entries, id, &Module::id);
    if (match == entries.end()) throw std::runtime_error("Unknown module: " + std::string(id));
    verify_catalogue_target(*match, directory);
    const auto removed_path = match->path;
    const auto removed_name = match->name.empty() ? match->id : match->name;
    if (!DeleteFileW(removed_path.c_str()))
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                "Cannot remove " + utf8(removed_path));
    return {std::string(id), removed_name, removed_path};
}

} // namespace host
