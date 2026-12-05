#include "glass_tint.hpp"
#include "native_shell.hpp"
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
        auto options = host::options(); const bool probe = host::probe_mode(); const bool smoke = options.smoke; if(probe) options.smoke=true;
        host::Backend backend(options);
        std::mutex backend_mutex;
        HostUi ui;

        std::jthread io([&](std::stop_token stop) {
            while (!probe && !stop.stop_requested()) {
                { std::lock_guard lock(backend_mutex); backend.tick(); }
                std::this_thread::sleep_for(8ms);
            }
        });
        wchar_t material[2]{};
        const bool live = GetEnvironmentVariableW(L"MFO_LIVE_BACKDROP", material, 2) != 1
                          || material[0] != L'0';
        const auto geometry_file=options.config.parent_path()/L"ui-window.json";
        host::window::Placement geometry{};
        if(probe){if(!host::probe_geometry(geometry))return 41;}
        else geometry=host::window::startup(smoke?std::nullopt:host::window::load(geometry_file));
        host::window::Session window(geometry);
        bool used_fallback=false;int result=1;
        try { result=host::native_shell(geometry, window, smoke, live, [&]{return ui.draw(backend,backend_mutex,options);}); }
        catch (...) {
            if(probe) return 44;used_fallback=true;
            // No host brush or incompatible device: use the original GL shell without desktop sampling.
            host::set_composition_material(false);host::configure_native_backdrop(false);
            auto saved=window.placement();window=host::window::Session(saved);
            mokufu::AppConfig cfg;cfg.title="风弦 MFO";cfg.width=saved.width;cfg.height=saved.height;
            cfg.fontScale=1.f;cfg.visible=false;cfg.borderless=true;cfg.docking=false;
            cfg.iniPath=nullptr;cfg.desktopBackdrop=false;cfg.themePath="themes/glacier_cyan.json";
            cfg.maxFrames=smoke?4:0;
            result=mokufu::run(cfg,[&]{
                if(!smoke)window.present(static_cast<HWND>(ImGui::GetMainViewport()->PlatformHandleRaw));
                auto* vp=ImGui::GetMainViewport();ImGui::GetBackgroundDrawList()->AddRectFilled(vp->Pos,{vp->Pos.x+vp->Size.x,vp->Pos.y+vp->Size.y},IM_COL32(host::tint::red,host::tint::green,host::tint::blue,255));
                if(ui.draw(backend,backend_mutex,options))glfwSetWindowShouldClose(glfwGetCurrentContext(),GLFW_TRUE);
            });
        }
        const bool probe_save=probe && GetEnvironmentVariableW(L"MFO_PROBE_SAVE_PLACEMENT",nullptr,0)>0;
        if (((!options.smoke && window.presented()) || probe_save) && result==0 &&
            !host::window::save(geometry_file, used_fallback?window.placement():geometry))
            OutputDebugStringW(L"Cannot save MFO window placement.\n");
        io.request_stop();
        io.join();
        return !probe && options.smoke && !backend.listen ? 2 : result;
    } catch (const std::exception& e) {
        if (host::probe_mode() || wcsstr(GetCommandLineW(), L"--smoke")) OutputDebugStringA(e.what());
        else MessageBoxA(nullptr, e.what(), "MFO", MB_OK | MB_ICONERROR);
        return 1;
    }
}
