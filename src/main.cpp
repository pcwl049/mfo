#include "network.hpp"
#include "incoming.hpp"
#include "moekoe_process.hpp"
#include <fstream>
#include "runtime.hpp"
#include <mokufu.h>
#include <windows.h>
#include <shellapi.h>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <mutex>
#include <thread>

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;

struct Options {
    fs::path modules, config, bridge;
    uint16_t listen = 9001, target = 9000;
    bool discover = true, smoke = false, demo = false;
};

Options options() {
    wchar_t exe[32768]{};
    if (!GetModuleFileNameW(nullptr, exe, 32768)) throw std::runtime_error("Cannot locate executable");
    Options o;
    o.modules = fs::path(exe).parent_path() / "modules";
    o.bridge = fs::path(exe).parent_path() / "plugins/moekoe/bridge.py";
    wchar_t appdata[32768]{};
    auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", appdata, 32768);
    if (!length || length >= 32768) throw std::runtime_error("LOCALAPPDATA is missing");
    o.config = fs::path(appdata) / "VRChatOscHost" / "settings.json";
    int count{};
    auto raw = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!raw) throw std::runtime_error("Cannot read command line");
    std::unique_ptr<wchar_t*, decltype(&LocalFree)> args(raw, LocalFree);
    for (int i = 1; i < count; ++i) {
        const std::wstring_view flag = raw[i];
        if (flag == L"--smoke") { o.smoke = true; continue; }
        if (flag == L"--moekoe-demo") { o.demo = true; continue; }
        if (++i >= count) throw std::runtime_error("Missing command-line value");
        if (flag == L"--modules") o.modules = raw[i];
        else if (flag == L"--listen" || flag == L"--target") {
            auto s = fs::path(raw[i]).string();
            unsigned port{};
            auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), port);
            if (ec != std::errc{} || end != s.data() + s.size() || !port || port > 65535)
                throw std::runtime_error("Ports must be between 1 and 65535");
            if (flag == L"--listen") o.listen = static_cast<uint16_t>(port);
            else { o.target = static_cast<uint16_t>(port); o.discover = false; }
        } else throw std::runtime_error("Unknown command-line option");
    }
    if (o.smoke) { o.listen = 0; o.discover = false; }
    return o;
}

// One worker pumps UDP independently of rendering, including while minimized.
// Both worker and window access runtime under this mutex; HTTP runs separately.
struct Session {
    host::Runtime runtime;
    std::mutex mutex;
    std::string socket_error, action_error, query_status = "尚未查询";
    std::string avatar;
    host::QuerySnapshot query;
    uint16_t listen{}, target{};
    uint64_t sent{}, received{};
    bool retry = true, start_query = false, querying = false, auto_query = true;
    int http_port = 0;
    host::MoeKoeProcess moekoe;
    fs::path bridge, source_setting;
    std::string source_text, plugin_status;
    bool demo = false, plugin_failed = false, smoke = false;

    fs::path source_path() const {
        return fs::path(std::u8string(source_text.begin(), source_text.end()));
    }

    void stop_plugin() {
        moekoe.stop();
        runtime.plugin_stopped();
    }

    void reset_avatar(const std::string& id) {
        if (moekoe.running()) stop_plugin();
        avatar = id;
        runtime.receive({"/avatar/change", id});
    }

    void pump_plugin(host::UdpTransport& socket) {
        if (smoke || !runtime.moekoe_enabled() || plugin_failed) return;
        try {
            if (!moekoe.running()) {
                if (source_text.empty()) throw std::runtime_error("请先填写 MoeKoeOsc 目录");
                moekoe.start(bridge, source_path(), demo);
                plugin_status = "正在启动…";
            }
            for (auto& frame : moekoe.poll()) {
                if (frame.kind == 'S') plugin_status.assign(frame.data.begin(), frame.data.end());
                else if (frame.kind == 'O') runtime.plugin_packet(frame.data);
                else if (frame.kind == 'F') runtime.plugin_face(frame.data);
                runtime.flush([&](const host::Bytes& bytes) { socket.send(bytes); ++sent; });
            }
        } catch (const std::exception& e) {
            stop_plugin();
            plugin_failed = true;
            plugin_status = e.what();
        }
    }

    void plugin_controls(const host::Module& module) {
        ImGui::BeginDisabled(module.enabled);
        mokufu::InputText("MoeKoeOsc 目录", &source_text);
        ImGui::Checkbox("使用内置演示歌词", &demo);
        ImGui::EndDisabled();
        bool enabled = module.enabled;
        if (mokufu::Switch("启用歌词插件", &enabled)) {
            try {
                if (enabled) {
                    if (!fs::is_regular_file(source_path() / "run.py"))
                        throw std::runtime_error("请填写包含 run.py 的 MoeKoeOsc 目录");
                    fs::create_directories(source_setting.parent_path());
                    std::ofstream saved(source_setting, std::ios::binary);
                    saved << source_text << '\n' << (demo ? "demo" : "player") << '\n';
                    saved.close();
                    if (!saved) throw std::runtime_error("无法保存 MoeKoeOsc 目录");
                }
                runtime.set_enabled(module.id, enabled);
                if (!enabled) moekoe.stop(); // set_enabled releases this module’s outputs.
                plugin_failed = false;
                plugin_status = enabled ? "等待 UDP 就绪" : "已停用";
                action_error.clear();
            } catch (const std::exception& e) { action_error = e.what(); }
        }
        if (module.enabled && plugin_failed && mokufu::Button("重试启动")) plugin_failed = false;
        if (!plugin_status.empty()) ImGui::TextWrapped("%s", plugin_status.c_str());
    }

    void pump(std::stop_token stop, uint16_t requested_port) {
        std::unique_ptr<host::UdpTransport> socket;
        std::future<host::QuerySnapshot> probe;
        uint64_t capability_revision{}, query_revision{};
        while (!stop.stop_requested()) {
            {
                std::lock_guard lock(mutex);
                try {
                    if (retry) {
                        retry = false;
                        if (!socket) socket = std::make_unique<host::UdpTransport>(requested_port, target);
                        listen = socket->local_port();
                        socket_error.clear();
                    }
                    if (socket) {
                        for (int i = 0; i < 128; ++i) {
                            auto bytes = socket->receive();
                            if (!bytes) break;
                            ++received;
                            for (const auto& msg : host::incoming_messages(*bytes)) {
                                if (msg.address != "/avatar/change") runtime.receive(msg);
                                if (msg.address == "/avatar/avatarfullfacetracking" && std::holds_alternative<bool>(msg.value))
                                    ++capability_revision;
                                if (msg.address == "/avatar/change") {
                                    if (auto id = std::get_if<std::string>(&msg.value)) {
                                        reset_avatar(*id);
                                        ++capability_revision;
                                        query.parameters.clear();
                                        start_query = auto_query;
                                    }
                                }
                            }
                            if (moekoe.running()) moekoe.inbound(*bytes);
                        }
                        pump_plugin(*socket);
                        runtime.flush([&](const host::Bytes& bytes) { socket->send(bytes); ++sent; });
                    }
                } catch (const std::exception& e) {
                    socket_error = e.what();
                    if (moekoe.running()) stop_plugin();
                    socket.reset();
                    listen = 0;
                }
                if (querying && probe.wait_for(0s) == std::future_status::ready) {
                    querying = false;
                    try {
                        auto result = probe.get();
                        if (!start_query) {
                            query = std::move(result);
                            if (query.avatar_id && avatar != *query.avatar_id) {
                                reset_avatar(*query.avatar_id);
                            }
                            if (query.full_face_tracking && query_revision == capability_revision)
                                runtime.receive({"/avatar/avatarfullfacetracking", *query.full_face_tracking});
                            target = query.osc_port;
                            if (socket) socket->set_target_port(target);
                            query_status = query.name;
                        }
                    } catch (const std::exception& e) { query_status = e.what(); }
                }
                if (start_query && !querying) {
                    start_query = false;
                    query_status = "正在查询…";
                    try {
                        query_revision = capability_revision;
                        probe = std::async(std::launch::async, [port = http_port] {
                            return port ? host::query_vrchat(static_cast<uint16_t>(port)) : host::discover_vrchat();
                        });
                        querying = true;
                    } catch (const std::exception& e) { query_status = e.what(); }
                }
            }
            std::this_thread::sleep_for(8ms);
        }
        if (moekoe.running()) stop_plugin();
        if (socket) {
            try {
                runtime.flush([&](const host::Bytes& bytes) { socket->send(bytes); });
                runtime.shutdown([&](const host::Bytes& bytes) { socket->send(bytes); }); }
            catch (const std::exception& e) { OutputDebugStringA(e.what()); }
        }
    }

    void draw() {
        std::lock_guard lock(mutex);
        mokufu::Heading("VRChat OSC Host");
        ImGui::Text("本机接收  %u     →     VRChat  %u     |     收到 %llu     已发 %llu",
                    unsigned(listen), unsigned(target), received, sent);
        if (!socket_error.empty()) {
            ImGui::TextWrapped("%s", socket_error.c_str());
            if (mokufu::Button("重新绑定 UDP")) retry = true;
        }
        ImGui::Separator();
        for (const auto& module : runtime.modules()) {
            if (module.builtin == host::Builtin::moekoe) {
                mokufu::Heading("MoeKoeMusic 歌词");
                plugin_controls(module);
                ImGui::Separator();
            }
        }
        mokufu::Heading("模块");
        for (auto& m : runtime.modules()) {
            if (m.builtin == host::Builtin::moekoe) continue;
            ImGui::PushID(m.id.c_str());
            bool enabled = m.enabled;
            if (mokufu::Switch(m.name.c_str(), &enabled)) {
                try { runtime.set_enabled(m.id, enabled); action_error.clear(); }
                catch (const std::exception& e) { action_error = e.what(); }
            }
            if (m.pending_validation) ImGui::TextUnformatted("示例映射待实机验证");
            for (auto& route : m.routes) {
                ImGui::PushID(&route);
                ImGui::TextWrapped("%s  →  %s", route.state.c_str(), route.target.c_str());
                if (m.enabled && !route.state.starts_with("osc:")) {
                    float v{};
                    auto pos = runtime.state().find(route.state);
                    if (pos != runtime.state().end())
                        if (auto f = std::get_if<float>(&pos->second)) v = *f;
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##publish", &v, 0, 1, "%.3f"))
                        runtime.publish(route.state, v);
                }
                ImGui::PopID();
            }
            ImGui::PopID();
            ImGui::Spacing();
        }
        if (!action_error.empty()) ImGui::TextWrapped("%s", action_error.c_str());
        ImGui::Separator();
        mokufu::Heading("头像与 OSCQuery");
        ImGui::TextWrapped("当前头像  %s", avatar.empty() ? "等待 /avatar/change" : avatar.c_str());
        const auto capability = runtime.state().find("osc:/avatar/avatarfullfacetracking");
        const bool* supported = capability == runtime.state().end() ? nullptr : std::get_if<bool>(&capability->second);
        ImGui::Text("Face Tracking  %s", supported ? (*supported ? "支持" : "未启用") : "等待头像能力消息");
        ImGui::SetNextItemWidth(120);
        ImGui::InputInt("HTTP 端口（0 自动发现）", &http_port, 0);
        ImGui::BeginDisabled(querying || http_port < 0 || http_port > 65535);
        if (mokufu::Button("查询 VRChat")) { query.parameters.clear(); auto_query = true; start_query = true; }
        ImGui::EndDisabled();
        ImGui::TextWrapped("%s", query_status.c_str());
        if (ImGui::TreeNode("头像参数", "头像参数 (%zu)", query.parameters.size())) {
            for (auto& param : query.parameters) ImGui::TextUnformatted(param.c_str());
            ImGui::TreePop();
        }
    }
};
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    try {
        auto o = options();
        Session session;
        session.runtime.load(o.modules, o.config);
        session.target = o.target;
        session.bridge = o.bridge;
        session.source_setting = o.config.parent_path() / "moekoe-source.txt";
        {
            std::ifstream source(session.source_setting, std::ios::binary);
            std::getline(source, session.source_text);
            if (session.source_text.ends_with('\r')) session.source_text.pop_back();
            std::string mode;
            std::getline(source, mode);
            session.demo = o.demo || mode == "demo";
        }
        session.smoke = o.smoke;
        session.auto_query = session.start_query = o.discover;
        std::jthread io([&](std::stop_token stop) { session.pump(stop, o.listen); });
        mokufu::AppConfig cfg;
        cfg.title = "VRChat OSC Host";
        cfg.width = 820;
        cfg.height = 700;
        cfg.docking = false;
        cfg.iniPath = nullptr;
        if (o.smoke) { cfg.visible = false; cfg.maxFrames = 4; cfg.validateGl = true; }
        int result = mokufu::run(cfg, [&] { session.draw(); });
        io.request_stop();
        io.join();
        return o.smoke && (!session.listen || session.runtime.modules().empty()) ? 2 : result;
    } catch (const std::exception& e) {
        if (wcsstr(GetCommandLineW(), L"--smoke")) OutputDebugStringA(e.what());
        else MessageBoxA(nullptr, e.what(), "VRChat OSC Host", MB_OK | MB_ICONERROR);
        return 1;
    }
}
