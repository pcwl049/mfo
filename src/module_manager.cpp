#include "host_options.hpp"
#include "network.hpp"
#include <charconv>
#include "path_write_lock.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace {
namespace fs = std::filesystem;
constexpr std::string_view usage =
    "vrchat-osc-modules [--modules DIR] [--config FILE] "
    "list | validate FILE | install FILE | update FILE | remove ID | enable ID | disable ID\n"
    "vrchat-osc-modules status HTTP_PORT\n"
    "list reads the installed files; status reads the running host.";

std::string utf8(const fs::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

class StagedManifest {
public:
    fs::path path;
    void copy_from(const fs::path& source, const fs::path& directory) {
        std::ifstream in(source, std::ios::binary);
        if (!in) throw std::runtime_error("Cannot read manifest: " + utf8(source));
        std::ofstream output;
        for (unsigned serial = 0; ; ++serial) {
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

// Runtime rejects duplicate IDs from its active catalogue. Include individually
// valid rejected manifests when checking for an ambiguous mutation target.
void check_conflicts(const host::Runtime& runtime, const std::string& id) {
    for (const auto& issue : runtime.issues()) {
        std::optional<host::Module> rejected;
        try { rejected = host::parse_manifest(issue.path); }
        catch (const std::exception&) { continue; }
        if (rejected->id == id)
            throw std::runtime_error("Module ID is in conflict: " + id + " (" + utf8(issue.path) + ")");
    }
}

void verify_catalogue_target(const host::Module& target, const fs::path& directory) {
    const auto attrs = GetFileAttributesW(target.path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        !fs::equivalent(target.path.parent_path(), directory) || host::parse_manifest(target.path).id != target.id)
        throw std::runtime_error("Module file is no longer a regular catalogue entry: " + utf8(target.path));
}

int execute(int argc, wchar_t** argv) {
    std::optional<fs::path> directory, settings;
    int arg = 1;
    while (arg < argc) {
        std::wstring_view flag(argv[arg]);
        if (flag != L"--modules" && flag != L"--config") break;
        if (++arg == argc || !*argv[arg]) throw std::runtime_error("Missing path after " + utf8(flag));
        (flag == L"--modules" ? directory : settings) = fs::absolute(argv[arg++]);
    }
    if (arg == argc) throw std::runtime_error(std::string(usage));
    std::wstring_view command = argv[arg++];
    if (command == L"--help" || command == L"-h") { std::cout << usage << '\n'; return 0; }
    bool listing = command == L"list";
    if ((listing && arg != argc) || (!listing && argc - arg != 1))
        throw std::runtime_error(std::string(usage));
    if (command == L"status") {
        const auto value = utf8(fs::path(argv[arg]));
        unsigned port{};
        const auto [end, err] = std::from_chars(value.data(), value.data() + value.size(), port);
        if (err != std::errc{} || end != value.data() + value.size() || !port || port > 65535)
            throw std::runtime_error("HTTP port must be in 1..65535");
        std::cout << host::query_module_status(static_cast<std::uint16_t>(port)) << '\n';
        return 0;
    }
    if (command == L"validate") {
        auto mod = host::parse_manifest(argv[arg]);
        std::cout << "Valid: " << mod.id << '\n';
        return 0;
    }
    if (!listing && command != L"install" && command != L"update" && command != L"remove" &&
        command != L"enable" && command != L"disable") throw std::runtime_error(std::string(usage));
    if (!directory || !settings) {
        const auto defaults = host::default_options();
        if (!directory) directory = defaults.modules;
        if (!settings) settings = defaults.config;
    }
    std::optional<host::PathWriteLock> catalog_lock;
    if (!listing) catalog_lock.emplace(*directory);
    host::Runtime runtime;
    runtime.load(*directory, *settings);
    if (listing) {
        for (const auto& m : runtime.modules())
            std::cout << m.id << '\t' << (m.enabled ? "enabled" : "disabled") << '\t' << m.name << '\t'
                      << m.version << '\t' << utf8(m.path) << '\n';
        for (const auto& issue : runtime.issues())
            std::cerr << utf8(issue.path) << ": " << issue.message << '\n';
        return runtime.issues().empty() ? 0 : 1;
    }
    if (command == L"install" || command == L"update") {
        fs::create_directories(*directory);
        fs::path source = argv[arg];
        StagedManifest staged;
        staged.copy_from(source, *directory);
        auto module = host::parse_manifest(staged.path);
        check_conflicts(runtime, module.id);
        const auto& entries = runtime.modules();
        auto match = std::ranges::find(entries, module.id, &host::Module::id);
        fs::path destination;
        bool update = command == L"update";
        if (update) {
            if (match == entries.end()) throw std::runtime_error("No installed module to update: " + module.id);
            verify_catalogue_target(*match, *directory);
            destination = match->path;
        } else {
            if (match != entries.end()) throw std::runtime_error("Module already installed: " + module.id);
            // A prefix keeps every allowed ID, including Windows device names,
            // usable as a regular filename and avoids trusting source filenames.
            destination = *directory / ("module-" + module.id + ".json");
        }
        if (fs::exists(*settings) && fs::exists(destination) && fs::equivalent(*settings, destination))
            throw std::runtime_error("Module target is the settings file");
        auto normalized_dest = fs::weakly_canonical(destination).native();
        auto normalized_config = fs::weakly_canonical(*settings).native();
        if (CompareStringOrdinal(normalized_dest.c_str(), -1, normalized_config.c_str(), -1, TRUE) == CSTR_EQUAL)
            throw std::runtime_error("Module target is the settings file");
        staged.apply(destination, update);
        std::cout << (update ? "Updated " : "Installed ") << module.id << " at " << utf8(destination) << '\n';
        return 0;
    }
    const auto id = utf8(fs::path(argv[arg]));
    check_conflicts(runtime, id);
    const auto& entries = runtime.modules();
    auto match = std::ranges::find(entries, id, &host::Module::id);
    if (match == entries.end()) throw std::runtime_error("Unknown module: " + id);
    if (command == L"remove") {
        verify_catalogue_target(*match, *directory);
        if (!DeleteFileW(match->path.c_str()))
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                    "Cannot remove " + utf8(match->path));
        std::cout << "Removed " << id << '\n';
    } else {
        runtime.set_enabled(id, command == L"enable");
        std::cout << (command == L"enable" ? "Enabled " : "Disabled ") << id << '\n';
    }
    return 0;
}
}
int wmain(int argc, wchar_t** argv) {
    const auto previous = GetConsoleOutputCP();
    const bool restore = previous && previous != CP_UTF8 && SetConsoleOutputCP(CP_UTF8);
    int result = 1;
    try { result = execute(argc, argv); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; }
    if (restore) {
        std::cout.flush();
        std::cerr.flush();
        SetConsoleOutputCP(previous);
    }
    return result;
}
