#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <filesystem>
#include <optional>

namespace host::window {

// Screen coordinates/outer dimensions in physical pixels. The normal bounds
// survive maximize/minimize and are independent of the routing configuration.
struct Placement { int x{}, y{}, width{}, height{}; bool maximized{}; };
Placement clamp(Placement saved, RECT work);
Placement first_launch(RECT work, UINT dpi);
std::optional<Placement> load(const std::filesystem::path& file);
bool save(const std::filesystem::path& file, const Placement& placement);
void enable_dpi_awareness();
Placement startup(std::optional<Placement> saved);

// Lives until after Mokufu/GLFW destroys the HWND. Native events capture the
// final drag/resize even if WM_CLOSE precedes the next ImGui frame.
class Session {
public:
    explicit Session(Placement initial) : normal_(initial) {}
    void present(HWND hwnd);
    const Placement& placement() const { return normal_; }
    bool presented() const { return presented_; }
private:
    void observe(HWND hwnd);
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    Placement normal_;
    bool presented_{}, hooked_{};
};
} // namespace host::window
