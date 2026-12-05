#pragma once
#include <imgui.h>

namespace host {
void configure_native_backdrop(bool);
bool native_backdrop_active();

// One per mokufu::run. The context owns this last texture until teardown;
// the C++ destructor must not call GL after run() has destroyed its context.
class Backdrop {
public:
    Backdrop() = default;
    Backdrop(const Backdrop&) = delete;
    Backdrop& operator=(const Backdrop&) = delete;

    // UI GL thread only. Returns true only after glass has actually rendered our source.
    bool publish();

private:
    unsigned int texture_{};
    bool attempted_{};
    int upload_frame_{-1};
};

// Opaque on every frame, even when glass is unavailable. Emit every frame before content; time is elapsed seconds.
void draw_glacier_canvas(ImDrawList* dl, ImVec2 min, ImVec2 max, float time, bool reduced_motion);

} // namespace host