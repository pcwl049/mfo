#include "update_ui.hpp"
#include <windows.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace host;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
enum class Reply { current, newer, error };
std::atomic<Reply> reply{Reply::newer};
std::atomic_bool blocked{}, entered{}, cancelled{}, corrupt{};
std::atomic_int checks{}, downloads{};
fs::path fixture_exe;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
template<class Ready>
void wait_for(Ready ready) {
    auto limit = std::chrono::steady_clock::now() + 3s;
    while (!ready()) {
        require(std::chrono::steady_clock::now() < limit, "Update state wait timed out");
        std::this_thread::sleep_for(2ms);
    }
}
void await_phase(UpdateUi& update, UpdatePhase phase) {
    wait_for([&] { update.poll(); return update.phase() == phase; });
}
}

namespace host {
// Linked in place of the HTTP client. This test has no network or installer dependency.
std::optional<ReleaseInfo> check_update(std::string_view version, std::stop_token stop) {
    require(version == MFO_VERSION, "Did not use build version");
    ++checks;
    entered = true;
    while (blocked && !stop.stop_requested()) std::this_thread::sleep_for(2ms);
    if (stop.stop_requested()) { cancelled = true; throw std::runtime_error("cancel"); }
    if (reply == Reply::error) throw std::runtime_error("lookup failed");
    if (reply == Reply::current) return {};
    ReleaseInfo info;
    info.version = "99.1.0";
    return info;
}
std::filesystem::path download_update(const ReleaseInfo& release, std::stop_token) {
    require(release.version == "99.1.0", "Lost checked release");
    ++downloads;
    if (corrupt) throw std::runtime_error("digest mismatch");
    return fixture_exe;
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        // Harmless stand-in child records the handoff switch and exits immediately.
        if (argc == 2 && std::wstring_view(argv[1]) == L"/UPDATE") {
            wchar_t path[32768]{};
            if (!GetEnvironmentVariableW(L"MFO_TEST_HANDOFF", path, 32768)) return 2;
            std::ofstream(fs::path(path)) << "/UPDATE";
            return 0;
        }
        UpdateUi ui;
        blocked = true;
        ui.check(true);
        wait_for([] { return entered.load(); });
        ui.poll();
        ui.check();
        require(ui.phase() == UpdatePhase::checking && checks == 1, "Check blocked or started twice");
        reply = Reply::error;
        blocked = false;
        await_phase(ui, UpdatePhase::idle);
        require(ui.error().empty(), "Automatic failure interrupted the user");
        ui.check();
        await_phase(ui, UpdatePhase::failed);
        require(ui.error() == "lookup failed", "Manual failure missing");
        reply = Reply::current;
        ui.check();
        await_phase(ui, UpdatePhase::current);
        reply = Reply::newer;
        ui.check();
        await_phase(ui, UpdatePhase::available);
        require(ui.release()->version == "99.1.0" && downloads == 0, "Discovery started the download");
        corrupt = true;
        ui.download();
        await_phase(ui, UpdatePhase::failed);
        require(!ui.launch() && ui.error() == "digest mismatch", "Failed verification allowed launch");

        wchar_t self[32768]{};
        require(GetModuleFileNameW(nullptr, self, 32768) != 0, "Cannot locate test executable");
        fixture_exe = self;
        const auto marker = fs::temp_directory_path() / ("mfo-update-ui-" + std::to_string(GetCurrentProcessId()) +
                            "-" + std::to_string(GetTickCount64()) + ".txt");
        require(SetEnvironmentVariableW(L"MFO_TEST_HANDOFF", marker.c_str()), "Cannot set test marker");
        corrupt = false;
        ui.download();
        await_phase(ui, UpdatePhase::verified);
        require(ui.launch() && ui.phase() == UpdatePhase::launched && !ui.launch(), "Invalid handoff lifecycle");
        wait_for([&] { std::string arg; return std::ifstream(marker) >> arg && arg == "/UPDATE"; });
        fs::remove(marker);
        SetEnvironmentVariableW(L"MFO_TEST_HANDOFF", nullptr);

        blocked = true; entered = false;
        {
            UpdateUi closing;
            closing.check(true);
            wait_for([] { return entered.load(); });
        }
        require(cancelled, "App close did not cancel background work");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
