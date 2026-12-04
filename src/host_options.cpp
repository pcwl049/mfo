#include "host_options.hpp"
#include <windows.h>
#include <shellapi.h>
#include <charconv>
#include <memory>
namespace host {
namespace fs = std::filesystem;
Options default_options() {
    wchar_t exe[32768]{};
    if (!GetModuleFileNameW(nullptr, exe, 32768)) throw std::runtime_error("Cannot locate executable");
    Options o;
    o.modules = fs::path(exe).parent_path() / "modules";
    wchar_t appdata[32768]{};
    auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", appdata, 32768);
    if (!length || length >= 32768) throw std::runtime_error("LOCALAPPDATA is missing");
    const fs::path current = fs::path(appdata) / "MFO";
    const fs::path legacy = fs::path(appdata) / "VRChatOscHost";
    o.config = (!fs::exists(current) && fs::is_directory(legacy) ? legacy : current) / "settings.json";
    return o;
}
Options options() {
    auto o = default_options();
    int count{};
    auto raw = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!raw) throw std::runtime_error("Cannot read command line");
    std::unique_ptr<wchar_t*, decltype(&LocalFree)> args(raw, LocalFree);
    for (int i = 1; i < count; ++i) {
        const std::wstring_view flag = raw[i];
        if (flag == L"--smoke") { o.smoke = true; continue; }
        if (flag == L"--advertise-mdns") { o.multicast_interfaces = true; continue; }
        if (++i >= count) throw std::runtime_error("Missing command-line value");
        if (flag == L"--modules") o.modules = raw[i];
        else if (flag == L"--listen" || flag == L"--target" || flag == L"--query-port") {
            auto s = fs::path(raw[i]).string();
            unsigned port{};
            auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), port);
            if (ec != std::errc{} || end != s.data() + s.size() || !port || port > 65535)
                throw std::runtime_error("Ports must be between 1 and 65535");
            if (flag == L"--listen") { o.listen = static_cast<uint16_t>(port); o.auto_port = false; }
            else if (flag == L"--query-port") o.query_port = static_cast<uint16_t>(port);
            else { o.target = static_cast<uint16_t>(port); o.discover = false; o.advertise = false; }
        } else throw std::runtime_error("Unknown command-line option");
    }
    if (o.multicast_interfaces && !o.advertise)
        throw std::runtime_error("Use --advertise-mdns in automatic or --query-port mode");
    if (o.query_port && !o.discover) throw std::runtime_error("Choose either --query-port or --target");
    if (o.smoke) { o.listen = 0; o.discover = false; }
    return o;
}
}
