#pragma once

#include "update_client.hpp"
#include <future>
#include <thread>
#include <variant>

namespace host {
enum class UpdatePhase { idle, checking, current, available, downloading, verified, launched, failed };

// Driven on the GUI thread; only the release lookup and verified download run on its worker.
class UpdateUi {
public:
    void check(bool automatic = false);
    void download();
    void poll();
    bool launch();
    UpdatePhase phase() const { return phase_; }
    const std::optional<ReleaseInfo>& release() const { return release_; }
    const std::string& error() const { return error_; }

private:
    using Result = std::variant<std::optional<ReleaseInfo>, std::filesystem::path>;
    void start(UpdatePhase phase, std::packaged_task<Result(std::stop_token)> task);
    void fail(std::string message);
    UpdatePhase phase_ = UpdatePhase::idle;
    bool automatic_ = false;
    std::optional<ReleaseInfo> release_;
    std::filesystem::path installer_;
    std::string error_;
    std::future<Result> pending_;
    std::jthread worker_;
};
}
