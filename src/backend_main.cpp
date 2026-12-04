#include "backend.hpp"
#include <windows.h>
#include <atomic>
#include <iostream>
#include <thread>

namespace {
std::atomic_bool exiting{};
BOOL WINAPI stop(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
    exiting.store(true);
    return TRUE;
}
}
int main() {
    using namespace std::chrono_literals;
    try {
        SetConsoleOutputCP(CP_UTF8);
        if (!SetConsoleCtrlHandler(stop, TRUE)) throw std::runtime_error("Cannot install console control handler");
        auto options = host::options();
        host::Backend backend(options);
        std::string previous;
        std::optional<uint64_t> reported_catalog;
        do {
            backend.tick();
            std::string status = "UDP " + std::to_string(backend.listen) + " -> " + std::to_string(backend.target)
                + " | OSCQuery HTTP " + std::to_string(backend.http_port()) + " | " + backend.receiver_status()
                + " | " + backend.query_status + " | modules: " + std::to_string(backend.runtime.modules().size())
                + " | catalog " + std::to_string(backend.catalog_revision);
            if (!backend.socket_error.empty()) status += " | " + backend.socket_error;
            if (!backend.catalog_error.empty()) status += " | " + backend.catalog_error;
            if (reported_catalog != backend.catalog_revision) {
                reported_catalog = backend.catalog_revision;
                for (const auto& issue : backend.runtime.issues()) {
                    auto path = issue.path.u8string();
                    std::cerr << reinterpret_cast<const char*>(path.c_str()) << ": " << issue.message
                              << (issue.retained ? " (using last valid version)" : " (not loaded)") << '\n';
                }
            }
            if (previous != status) { std::cout << status << std::endl; previous = std::move(status); }
            if (options.smoke) return backend.listen ? 0 : 2;
            std::this_thread::sleep_for(8ms);
        } while (!exiting.load());
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
