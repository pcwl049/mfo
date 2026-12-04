#include "backdrop.hpp"

#include <glad/gl.h>
#include <mokufu/glass.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace host {
namespace {
constexpr int kWidth = 512, kHeight = 320;
using Pixel = std::array<unsigned char, 4>;
constexpr Pixel kTop{17, 22, 29, 255}, kBase{21, 28, 37, 255};

// The external texture and CPU fallback sample exactly the same material.
// A low-amplitude sky-blue wash at the top is the only ambient channel.
Pixel sample(float x, float y, float breath = 1.0f) {
    const float dx = (x - 0.58f) * 1.9f;
    const float dy = (y + 0.07f) * 3.15f;
    const float bell = std::max(0.0f, 1.0f - dx*dx - dy*dy);
    const float glow = bell * bell * breath;
    Pixel p{0, 0, 0, 255};
    constexpr float lift[]{3.0f, 5.0f, 8.0f};
    for (unsigned c = 0; c < 3; ++c)
        p[c] = static_cast<unsigned char>(kTop[c] + (kBase[c]-kTop[c])*y + lift[c]*glow + 0.5f);
    return p;
}

constexpr ImU32 packed(const Pixel& p) { return IM_COL32(p[0], p[1], p[2], p[3]); }


GLuint upload() {
    static_assert(sizeof(Pixel) == 4);
    std::vector<Pixel> rows(kWidth * kHeight);
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x)
            rows[y*kWidth+x] = sample(float(x)/(kWidth-1), float(y)/(kHeight-1));

    GLuint name{};
    glGenTextures(1, &name);
    if (!name) return 0;

    // Preserve active unit's binding, unpack-buffer binding, and all unpack
    // state that affects tightly packed 2D RGBA unsigned-byte data.
    GLint before_texture{}, before_pbo{}, alignment{}, row_length{}, skip_rows{}, skip_pixels{};
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &before_texture);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &before_pbo);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row_length);
    glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skip_rows);
    glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skip_pixels);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glBindTexture(GL_TEXTURE_2D, name);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kWidth, kHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, rows.data());
    GLint width{};
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(before_texture));
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(before_pbo));
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, row_length);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, skip_rows);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, skip_pixels);
    if (width != kWidth) { glDeleteTextures(1, &name); return 0; }
    return name;
}
} // namespace

bool Backdrop::publish() {
    if (!mokufu::glass::enabled()) return false;
    if (!attempted_) {
        attempted_ = true;
        texture_ = upload();
        if (texture_) {
            upload_frame_ = ImGui::GetFrameCount();
            mokufu::glass::set_external_backdrop(texture_, kWidth, kHeight, 1, true);
        }
    }
    if (!texture_ || upload_frame_ == ImGui::GetFrameCount()) {
        // app.cpp rendered its built-in wallpaper before this first callback.
        // Also gate stock glass widgets so none samples its old green wallpaper.
        mokufu::backdrop().enabled = false;
        return false;
    }
    return mokufu::glass::available();
}

void draw_glacier_canvas(ImDrawList* dl, ImVec2 min, ImVec2 max, float time, bool reduced_motion) {
    if (!dl || max.x <= min.x || max.y <= min.y) return;
    // A fixed-position top light breathes by less than two 8-bit levels.
    // No startup tween, lateral sweep or motion under reduced motion.
    const float breath = 1.0f + (reduced_motion ? 0.0f : 0.16f * std::sin(time * 0.28f));
    constexpr int cols = 16, rows = 8;
    std::array<ImU32, cols+1> upper{}, lower{};
    auto row_colors = [&](int row, auto& colors) {
        for (int i = 0; i <= cols; ++i)
            colors[i] = packed(sample(float(i)/cols, float(row)/rows, breath));
    };
    row_colors(0, upper);
    for (int j = 0; j < rows; ++j) {
        row_colors(j+1, lower);
        const float y0 = min.y + (max.y-min.y)*(float(j)/rows);
        const float y1 = min.y + (max.y-min.y)*(float(j+1)/rows);
        for (int i = 0; i < cols; ++i) {
            const float x0 = min.x + (max.x-min.x)*(float(i)/cols);
            const float x1 = min.x + (max.x-min.x)*(float(i+1)/cols);
            dl->AddRectFilledMultiColor(ImVec2(x0,y0), ImVec2(x1,y1),
                upper[i], upper[i+1], lower[i+1], lower[i]);
        }
        upper.swap(lower);
    }
}
} // namespace host
