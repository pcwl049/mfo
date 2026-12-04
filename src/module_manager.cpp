#include "host_options.hpp"
#include "module_store.hpp"
#include "network.hpp"
#include <charconv>
#include "path_write_lock.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace {
namespace fs = std::filesystem;
constexpr std::string_view usage =
    "mfo-modules [--modules DIR] [--config FILE] "
    "list | validate FILE | install FILE | update FILE | remove ID | enable ID | disable ID\n"
    "mfo-modules status HTTP_PORT\n"
    "list reads the installed files; status reads the running host.";

std::string utf8(const fs::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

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
    if (command == L"install" || command == L"update") {
        const bool update = command == L"update";
        auto result = update ? host::update_manifest(argv[arg], *directory, *settings)
                             : host::install_manifest(argv[arg], *directory, *settings);
        std::cout << (update ? "Updated " : "Installed ") << result.id << " at " << utf8(result.path) << '\n';
        return 0;
    }
    if (command == L"remove") {
        const auto id = utf8(fs::path(argv[arg]));
        host::remove_manifest(id, *directory, *settings);
        std::cout << "Removed " << id << '\n';
        return 0;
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
    const auto id = utf8(fs::path(argv[arg]));
    check_conflicts(runtime, id);
    const auto& entries = runtime.modules();
    auto match = std::ranges::find(entries, id, &host::Module::id);
    if (match == entries.end()) throw std::runtime_error("Unknown module: " + id);
    runtime.set_enabled(id, command == L"enable");
    std::cout << (command == L"enable" ? "Enabled " : "Disabled ") << id << '\n';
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
