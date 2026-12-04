#include "backend.hpp"
#include <mokufu.h>
#include <windows.h>
#include <mutex>
#include <thread>

namespace {
using namespace std::chrono_literals;
struct Window {
    host::Backend& backend;
    std::mutex mutex;
    std::string action_error;
    int http_port{};
    explicit Window(host::Backend& b) : backend(b) {}
    void draw() {
        std::lock_guard lock(mutex);
        mokufu::Heading("VRChat OSC Host");
        ImGui::Text("本机接收  %u     →     VRChat  %u     |     收到 %llu     已发 %llu",
                    unsigned(backend.listen), unsigned(backend.target), backend.received, backend.sent);
        if (!backend.socket_error.empty()) {
            ImGui::TextWrapped("%s", backend.socket_error.c_str());
            if (mokufu::Button("重新绑定 UDP")) backend.retry_udp();
        }
        ImGui::Separator();
        mokufu::Heading("模块");
        if (backend.runtime.modules().empty()) ImGui::TextUnformatted("尚未加载外部模块");
        for (auto& m : backend.runtime.modules()) {
            ImGui::PushID(m.id.c_str());
            bool enabled = m.enabled;
            if (mokufu::Switch(m.name.c_str(), &enabled)) {
                try { backend.runtime.set_enabled(m.id, enabled); action_error.clear(); }
                catch (const std::exception& e) { action_error = e.what(); }
            }
            if (m.pending_validation) ImGui::TextUnformatted("示例映射待实机验证");
            for (auto& route : m.routes) {
                ImGui::PushID(&route);
                ImGui::TextWrapped("%s  →  %s", route.state.c_str(), route.target.c_str());
                if (m.enabled && !route.state.starts_with("osc:")) {
                    float v{};
                    auto pos = backend.runtime.state().find(route.state);
                    if (pos != backend.runtime.state().end())
                        if (auto f = std::get_if<float>(&pos->second)) v = *f;
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##publish", &v, 0, 1, "%.3f"))
                        backend.runtime.publish(route.state, v);
                }
                ImGui::PopID();
            }
            ImGui::PopID();
            ImGui::Spacing();
        }
        if (!action_error.empty()) ImGui::TextWrapped("%s", action_error.c_str());
        ImGui::Separator();
        mokufu::Heading("头像与 OSCQuery");
        ImGui::TextWrapped("当前头像  %s", backend.avatar.empty() ? "等待 /avatar/change" : backend.avatar.c_str());
        const auto capability = backend.runtime.state().find("osc:/avatar/avatarfullfacetracking");
        const bool* supported = capability == backend.runtime.state().end() ? nullptr : std::get_if<bool>(&capability->second);
        ImGui::Text("Face Tracking  %s", supported ? (*supported ? "支持" : "未启用") : "等待头像能力消息");
        ImGui::SetNextItemWidth(120);
        ImGui::InputInt("HTTP 端口（0 自动发现）", &http_port, 0);
        ImGui::BeginDisabled(backend.querying || http_port < 0 || http_port > 65535);
        if (mokufu::Button("查询 VRChat")) { backend.query_endpoint(http_port); }
        ImGui::EndDisabled();
        ImGui::TextWrapped("%s", backend.query_status.c_str());
        if (ImGui::TreeNode("头像参数", "头像参数 (%zu)", backend.query.parameters.size())) {
            for (auto& param : backend.query.parameters) ImGui::TextUnformatted(param.c_str());
            ImGui::TreePop();
        }
    }
};
}
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    try {
        auto options = host::options();
        host::Backend backend(options);
        Window window(backend);
        std::jthread io([&](std::stop_token stop) {
            while (!stop.stop_requested()) {
                { std::lock_guard lock(window.mutex); backend.tick(); }
                std::this_thread::sleep_for(8ms);
            }
        });
        mokufu::AppConfig cfg;
        cfg.title = "VRChat OSC Host";
        cfg.width = 820;
        cfg.height = 700;
        cfg.docking = false;
        cfg.iniPath = nullptr;
        if (options.smoke) { cfg.visible = false; cfg.maxFrames = 4; cfg.validateGl = true; }
        const int result = mokufu::run(cfg, [&] { window.draw(); });
        io.request_stop();
        io.join();
        return options.smoke && !backend.listen ? 2 : result;
    } catch (const std::exception& e) {
        if (wcsstr(GetCommandLineW(), L"--smoke")) OutputDebugStringA(e.what());
        else MessageBoxA(nullptr, e.what(), "VRChat OSC Host", MB_OK | MB_ICONERROR);
        return 1;
    }
}
