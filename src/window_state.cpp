#include "window_state.hpp"
#include <commctrl.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdint>
#include <cmath>
#include <fstream>
#include <limits>
#include <string>

namespace host::window {
namespace {
using i64 = std::int64_t;
constexpr int min_width = 760, min_height = 520;
constexpr auto int_min = (std::numeric_limits<int>::min)();
constexpr auto int_max = (std::numeric_limits<int>::max)();

int span(LONG lo, LONG hi) {
    return static_cast<int>(std::clamp<i64>(i64(hi) - lo, 1, int_max));
}

RECT screen_rect(Placement p) {
    auto axis = [](int start, int length) {
        LONG lo = std::min(start, int_max - 1);
        LONG hi = static_cast<LONG>(std::min<i64>(int_max, i64(lo) + std::max(1, length)));
        return std::pair{lo, hi};
    };
    auto [l,r] = axis(p.x, p.width);
    auto [t,b] = axis(p.y, p.height);
    return {l,t,r,b};
}

std::optional<RECT> work_area(HMONITOR monitor) {
    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(monitor, &info)) return info.rcWork;
    return std::nullopt;
}

// SHCore was added in Windows 8.1; avoid making it a loader prerequisite.
HMODULE shcore() {
    static HMODULE module = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return module;
}

UINT monitor_dpi(HMONITOR monitor) {
    using GetMonitorDpi = HRESULT (WINAPI*)(HMONITOR, int, UINT*, UINT*);
    if (auto module = shcore()) {
        auto get = reinterpret_cast<GetMonitorDpi>(GetProcAddress(module, "GetDpiForMonitor"));
        UINT x{}, y{};
        if (get && SUCCEEDED(get(monitor, 0 /* MDT_EFFECTIVE_DPI */, &x, &y)) && x) return x;
    }
    using GetSystemDpi = UINT (WINAPI*)();
    auto get = reinterpret_cast<GetSystemDpi>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForSystem"));
    if (get) return get();
    if (auto dc = GetDC(nullptr)) {
        int value = GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(nullptr, dc);
        if (value > 0) return static_cast<UINT>(value);
    }
    return 96;
}

int checked_integer(const nlohmann::json& obj, const char* key) {
    const auto& field = obj.at(key);
    if (field.is_number_unsigned()) {
        auto n = field.get<std::uint64_t>();
        if (n <= int_max) return static_cast<int>(n);
    } else if (field.is_number_integer()) {
        auto n = field.get<i64>();
        if (n >= int_min && n <= int_max) return static_cast<int>(n);
    }
    throw std::invalid_argument(key);
}
} // namespace

void enable_dpi_awareness() {
    auto user = GetModuleHandleW(L"user32.dll");
    using SetContext = BOOL (WINAPI*)(HANDLE);
    auto set_context = reinterpret_cast<SetContext>(GetProcAddress(user, "SetProcessDpiAwarenessContext"));
    if (set_context) {
        if (set_context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return;
        // A manifest or prior initializer has already fixed the process mode.
        if (GetLastError() == ERROR_ACCESS_DENIED) return;
    }
    using SetAwareness = HRESULT (WINAPI*)(int);
    if (auto module = shcore()) {
        auto set = reinterpret_cast<SetAwareness>(GetProcAddress(module, "SetProcessDpiAwareness"));
        if (set) {
            const auto result = set(2 /* PROCESS_PER_MONITOR_DPI_AWARE */);
            if (SUCCEEDED(result) || result == E_ACCESSDENIED) return;
        }
    }
    using SetLegacy = BOOL (WINAPI*)();
    auto legacy = reinterpret_cast<SetLegacy>(GetProcAddress(user, "SetProcessDPIAware"));
    if (legacy) legacy();
}

Placement clamp(Placement p, RECT work) {
    const int w = span(work.left, work.right), h = span(work.top, work.bottom);
    p.width = std::clamp(p.width, std::min(min_width, w), w);
    p.height = std::clamp(p.height, std::min(min_height, h), h);
    p.x = static_cast<int>(std::clamp<i64>(p.x, work.left, i64(work.left) + w - p.width));
    p.y = static_cast<int>(std::clamp<i64>(p.y, work.top, i64(work.top) + h - p.height));
    return p;
}

Placement first_launch(RECT work, UINT dpi) {
    const int w = span(work.left, work.right), h = span(work.top, work.bottom);
    const double scale = (dpi ? dpi : 96) / 96.0;
    Placement p{};
    p.width = static_cast<int>(std::lround(std::min(1120 * scale, w * 0.88)));
    p.height = static_cast<int>(std::lround(std::min(720 * scale, h * 0.88)));
    p = clamp(p, work);
    p.x = work.left + (w - p.width) / 2;
    p.y = work.top + (h - p.height) / 2;
    return p;
}

Placement startup(std::optional<Placement> saved) {
    // Choose by the saved rectangle, not the pointer or primary display. On
    // first launch use the primary work area and its own effective DPI.
    RECT r = saved ? screen_rect(*saved) : RECT{0,0,1,1};
    auto monitor = MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST);
    auto work = work_area(monitor);
    if (!work) {
        RECT fallback{};
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &fallback, 0)) fallback = {0,0,1280,800};
        work = fallback;
    }
    return saved ? clamp(*saved, *work) : first_launch(*work, monitor_dpi(monitor));
}

std::optional<Placement> load(const std::filesystem::path& file) {
    try {
        // Bound untrusted settings, including a file that grows while read.
        std::ifstream in(file, std::ios::binary);
        char bytes[4097];
        if (!in) return {};
        in.read(bytes, sizeof(bytes));
        auto size = in.gcount();
        if (size == 0 || size == sizeof(bytes) || in.bad()) return {};
        auto j = nlohmann::json::parse(bytes, bytes + size);
        Placement p{checked_integer(j, "x"), checked_integer(j, "y"),
                    checked_integer(j, "width"), checked_integer(j, "height"), j.at("maximized").get<bool>()};
        if (p.width <= 0 || p.height <= 0) return {};
        return p;
    } catch (const std::exception&) { return {}; }
}

bool save(const std::filesystem::path& file, const Placement& p) {
    if (p.width <= 0 || p.height <= 0) return false;
    try {
        nlohmann::json j{{"x",p.x},{"y",p.y},{"width",p.width},{"height",p.height},{"maximized",p.maximized}};
        auto bytes = j.dump(2) + "\n";
        if (!file.parent_path().empty()) std::filesystem::create_directories(file.parent_path());
        // Exclusive creation isolates concurrent instances. Only replace the
        // committed file after the complete sibling has reached disk.
        auto tmp = file;
        tmp += L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
               std::to_wstring(GetTickCount64()) + L".tmp";
        HANDLE out = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out == INVALID_HANDLE_VALUE) return false;
        DWORD n{};
        bool ok = WriteFile(out, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr)
                  && n == bytes.size() && FlushFileBuffers(out);
        if (!CloseHandle(out)) ok = false;
        if (ok && MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        DeleteFileW(tmp.c_str()); // only this call's exclusively created temp file
        return false;
    } catch (const std::exception&) { return false; }
}

void Session::observe(HWND hwnd) {
    if (IsIconic(hwnd)) return; // preserve whether the window was maximized before minimizing
    normal_.maximized = IsZoomed(hwnd) != FALSE;
    RECT r{};
    if (!normal_.maximized && GetWindowRect(hwnd, &r) && r.right > r.left && r.bottom > r.top)
        normal_ = {r.left, r.top, span(r.left, r.right), span(r.top, r.bottom), false};
}

LRESULT CALLBACK Session::proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
    auto* self = reinterpret_cast<Session*>(data);
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, proc, id);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    const auto result = DefSubclassProc(hwnd, msg, wp, lp);
    if (msg == WM_GETMINMAXINFO) {
        if (auto work = work_area(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST))) {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lp);
            limits->ptMinTrackSize = {std::min(min_width, span(work->left, work->right)),
                                      std::min(min_height, span(work->top, work->bottom))};
        }
    } else if (msg == WM_WINDOWPOSCHANGED && self->presented_) {
        self->observe(hwnd);
    }
    return result;
}

void Session::present(HWND hwnd) {
    if (!hwnd) return;
    if (presented_) { if (!hooked_) observe(hwnd); return; }
    hooked_ = SetWindowSubclass(hwnd, proc, 1, reinterpret_cast<DWORD_PTR>(this)) != FALSE;
    const auto p = normal_;
    SetWindowPos(hwnd, nullptr, p.x, p.y, p.width, p.height, SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(hwnd, p.maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    presented_ = true;
    observe(hwnd);
}
} // namespace host::window
