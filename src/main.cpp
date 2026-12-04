#include "backdrop.hpp"
#include "backend.hpp"
#include "ui.hpp"
#include "window_state.hpp"

#include <mokufu.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <windows.h>

#include <chrono>
#include <exception>
#include <mutex>
#include <thread>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    // Set process awareness before anything (in particular GLFW) creates an HWND.
    host::window::enable_dpi_awareness();
    using namespace std::chrono_literals;
    try {
        const auto options = host::options();
        host::Backend backend(options);
        std::mutex backend_mutex;
        HostUi ui;
        host::Backdrop backdrop;
        std::jthread io([&](std::stop_token stop) {
            while (!stop.stop_requested()) {
                { std::lock_guard lock(backend_mutex); backend.tick(); }
                std::this_thread::sleep_for(8ms);
            }
        });
        mokufu::AppConfig cfg;
        cfg.title = "风弦 MFO";
        const auto geometry_file = options.config.parent_path() / L"ui-window.json";
        const auto geometry = host::window::startup(options.smoke ? std::nullopt : host::window::load(geometry_file));
        host::window::Session window(geometry);
        cfg.width = geometry.width;
        cfg.height = geometry.height;
        // Mokufu feeds GLFW's per-window content scale into ImGui FontScaleDpi
        // before NewFrame; a second cfg.fontScale multiplier would square DPI.
        cfg.fontScale = 1.0f;
        cfg.visible = false; // reveal only after positioning on the intended monitor
        cfg.borderless = true;
        cfg.docking = false;
        cfg.iniPath = nullptr;
        cfg.desktopBackdrop = false;
        cfg.themePath = "themes/glacier_cyan.json";
        if (options.smoke) {
            cfg.maxFrames = 4;
            cfg.validateGl = true;
        }
        const int result = mokufu::run(cfg, [&] {
            if (!options.smoke)
                window.present(static_cast<HWND>(ImGui::GetMainViewport()->PlatformHandleRaw));
            backdrop.publish();
            const auto* vp = ImGui::GetMainViewport();
            host::draw_glacier_canvas(ImGui::GetBackgroundDrawList(), vp->Pos,
                                ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y),
                                static_cast<float>(ImGui::GetTime()), mokufu::reduced_motion());
            if (ui.draw(backend, backend_mutex, options))
                glfwSetWindowShouldClose(glfwGetCurrentContext(), GLFW_TRUE);
        });
        if (!options.smoke && result == 0 && window.presented() &&
            !host::window::save(geometry_file, window.placement()))
            OutputDebugStringW(L"Cannot save MFO window placement.\n");
        io.request_stop();
        io.join();
        return options.smoke && !backend.listen ? 2 : result;
    } catch (const std::exception& e) {
        if (wcsstr(GetCommandLineW(), L"--smoke")) OutputDebugStringA(e.what());
        else MessageBoxA(nullptr, e.what(), "MFO", MB_OK | MB_ICONERROR);
        return 1;
    }
}
