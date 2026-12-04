#include "update_ui.hpp"
#include <windows.h>
#include <chrono>
#include <stdexcept>
#include <utility>

namespace host {
using namespace std::chrono_literals;

void UpdateUi::start(UpdatePhase phase, std::packaged_task<Result(std::stop_token)> task) {
    error_.clear();
    try {
        pending_ = task.get_future();
        worker_ = std::jthread(std::move(task));
        phase_ = phase;
    } catch (const std::exception& e) {
        fail(e.what());
    }
}

void UpdateUi::fail(std::string message) {
    if (automatic_) {
        phase_ = UpdatePhase::idle;
    } else {
        error_ = std::move(message);
        phase_ = UpdatePhase::failed;
    }
}

void UpdateUi::check(bool automatic) {
    if (phase_ == UpdatePhase::checking || phase_ == UpdatePhase::downloading ||
        phase_ == UpdatePhase::verified || phase_ == UpdatePhase::launched) return;
    automatic_ = automatic;
    release_.reset();
    start(UpdatePhase::checking, std::packaged_task<Result(std::stop_token)>(
        [](std::stop_token stop) -> Result { return check_update(MFO_VERSION, stop); }));
}

void UpdateUi::download() {
    if (!release_ || (phase_ != UpdatePhase::available && phase_ != UpdatePhase::failed)) return;
    automatic_ = false;
    start(UpdatePhase::downloading, std::packaged_task<Result(std::stop_token)>(
        [release = *release_](std::stop_token stop) -> Result { return download_update(release, stop); }));
}

void UpdateUi::poll() {
    if (phase_ != UpdatePhase::checking && phase_ != UpdatePhase::downloading) return;
    if (pending_.wait_for(0s) != std::future_status::ready) return;
    try {
        auto result = pending_.get();
        if (phase_ == UpdatePhase::checking) {
            release_ = std::get<std::optional<ReleaseInfo>>(std::move(result));
            phase_ = release_ ? UpdatePhase::available : UpdatePhase::current;
        } else {
            installer_ = std::get<std::filesystem::path>(std::move(result));
            phase_ = UpdatePhase::verified;
        }
    } catch (const std::exception& e) {
        fail(e.what());
    }
}

bool UpdateUi::launch() {
    if (phase_ != UpdatePhase::verified) return false;
    // Use the exact local path returned by the verifier. No shell lookup or inherited handles.
    auto command = L"\"" + installer_.wstring() + L"\" /UPDATE";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(installer_.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        nullptr, &startup, &process)) {
        fail("启动安装程序失败（Windows " + std::to_string(GetLastError()) + "）");
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    phase_ = UpdatePhase::launched;
    return true;
}
}
