#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ui.hpp"
#include "update_ui.hpp"
#include "backend.hpp"
#include "module_store.hpp"
#include <mokufu.h>
#include <mokufu/anim.h>
#include <imgui_internal.h>
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <set>
#include <stdexcept>

namespace {
using namespace host;
namespace G = ImGui;
using S = std::string;
using SV = std::string_view;

constexpr auto immobile = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
constexpr ImU32 fg          = IM_COL32(230, 238, 246, 255);
constexpr ImU32 mute        = IM_COL32(158, 174, 191, 255);
constexpr ImU32 faint       = IM_COL32(124, 141, 160, 255);
constexpr ImU32 accent      = IM_COL32(94, 198, 240, 255);
constexpr ImU32 accent_soft = IM_COL32(142, 212, 245, 255);
constexpr ImU32 border      = IM_COL32(47, 62, 80, 255);
constexpr ImU32 border_hi   = IM_COL32(78, 104, 132, 255);
constexpr ImU32 card        = IM_COL32(27, 36, 47, 244);
constexpr ImU32 card_hover  = IM_COL32(33, 45, 59, 248);
constexpr ImU32 panel       = IM_COL32(22, 29, 39, 246);
constexpr ImU32 bar         = IM_COL32(22, 30, 40, 248);
constexpr ImU32 soft        = IM_COL32(35, 48, 63, 255);
constexpr ImU32 sel         = IM_COL32(39, 59, 78, 255);
constexpr ImU32 rail        = IM_COL32(62, 76, 92, 255);
constexpr ImU32 amber       = IM_COL32(232, 184, 118, 255);
constexpr ImU32 red         = IM_COL32(232, 148, 146, 255);
constexpr ImU32 transparent = IM_COL32(0, 0, 0, 0);

float dpi() { return std::clamp(G::GetStyle().FontScaleDpi, 1.f, 3.f); }
float px(float logical) { return std::round(logical * dpi()); }
float lu(float actual) { return actual / dpi(); }
float snap(float v) { return std::floor(v + 0.5f); }
ImVec2 wh(float w, float h) { return {px(w), px(h)}; }
ImVec2 at(ImVec2 p, float x, float y) { return {snap(p.x + px(x)), snap(p.y + px(y))}; }
ImVec2 pos() { auto p = G::GetCursorScreenPos(); return {snap(p.x), snap(p.y)}; }
void place(ImVec2 p) { G::SetCursorScreenPos({snap(p.x), snap(p.y)}); }
float width() { return std::max(1.f, lu(G::GetContentRegionAvail().x)); }
ImU32 color(ImU32 c) { return G::GetColorU32(c); }
ImU32 with_alpha(ImU32 c, float a) {
    auto v = G::ColorConvertU32ToFloat4(c);
    v.w *= std::clamp(a, 0.f, 1.f);
    return G::GetColorU32(v);
}
ImU32 blend(ImU32 a, ImU32 b, float t) {
    auto x = G::ColorConvertU32ToFloat4(a), y = G::ColorConvertU32ToFloat4(b);
    return G::GetColorU32(ImLerp(x, y, std::clamp(t, 0.f, 1.f)));
}
float spring(const char* id, int ch, float goal, float k = 340, float d = 30) {
    return mokufu::anim().spring(mokufu::channel_key(G::GetID(id), ch), goal, G::GetIO().DeltaTime, k, d);
}
float unit(float t) { return std::clamp(t, 0.f, 1.f); }
float step(double from, float dur) {
    return mokufu::reduced_motion() ? 1.f : unit(float(G::GetTime() - from) / std::max(0.001f, dur));
}
float phase(double from, float dur) { return mokufu::ease::out_cubic(step(from, dur)); }

struct Font {
    explicit Font(float size) { G::PushFont(nullptr, size); }
    ~Font() { G::PopFont(); }
};

float textw(SV s, float size) {
    if (s.empty()) return 0.f;
    Font font(size);
    return lu(G::CalcTextSize(s.data(), s.data() + s.size()).x);
}
float lineh_px(float size) {
    Font font(size);
    return G::GetTextLineHeight();
}
// Draw pixel-snapped text at an exact top-left pixel position (clipped horizontally).
void text_at(ImVec2 p, SV s, float size = 15, ImU32 c = fg, float max_w = 10000) {
    if (s.empty() || max_w <= 0) return;
    Font font(size);
    const ImVec2 pt{snap(p.x), snap(p.y)};
    auto* d = G::GetWindowDrawList();
    d->PushClipRect(pt, {pt.x + px(max_w), pt.y + std::ceil(G::GetTextLineHeight()) + px(3)}, true);
    d->AddText(pt, color(c), s.data(), s.data() + s.size());
    d->PopClipRect();
}
// Vertically center text inside a logical box [box_min.y, box_min.y + px(box_h)].
void text_mid(ImVec2 box_min, float box_h, float x_off, SV s, float size = 15, ImU32 c = fg, float max_w = 10000) {
    if (s.empty() || max_w <= 0) return;
    Font font(size);
    const float lh = G::GetTextLineHeight();
    const ImVec2 pt{snap(box_min.x + px(x_off)), snap(box_min.y + (px(box_h) - lh) * 0.5f)};
    auto* d = G::GetWindowDrawList();
    d->PushClipRect(pt, {pt.x + px(max_w), pt.y + std::ceil(lh) + px(3)}, true);
    d->AddText(pt, color(c), s.data(), s.data() + s.size());
    d->PopClipRect();
}
// Center text both horizontally and vertically inside a logical box.
void text_center(ImVec2 box_min, float box_w, float box_h, SV s, float size = 14, ImU32 c = fg) {
    if (s.empty() || box_w <= 0 || box_h <= 0) return;
    Font font(size);
    const ImVec2 sz = G::CalcTextSize(s.data(), s.data() + s.size());
    const ImVec2 pt{snap(box_min.x + (px(box_w) - sz.x) * 0.5f),
                    snap(box_min.y + (px(box_h) - sz.y) * 0.5f)};
    auto* d = G::GetWindowDrawList();
    d->PushClipRect(box_min, {box_min.x + px(box_w), box_min.y + px(box_h)}, true);
    d->AddText(pt, color(c), s.data(), s.data() + s.size());
    d->PopClipRect();
}
// Vertically center a two-line stack inside [box_min.y, box_min.y + px(box_h)].
void text_stack(ImVec2 box_min, float box_h, float x_off, SV s1, float sz1, ImU32 c1,
                SV s2, float sz2, ImU32 c2, float gap_lu, float max_w) {
    const float h1 = lineh_px(sz1), h2 = lineh_px(sz2), g = px(gap_lu);
    const float y1 = snap(box_min.y + (px(box_h) - (h1 + g + h2)) * 0.5f);
    const float y2 = snap(y1 + h1 + g);
    text_at({box_min.x + px(x_off), y1}, s1, sz1, c1, max_w);
    text_at({box_min.x + px(x_off), y2}, s2, sz2, c2, max_w);
}

void rect(ImVec2 p, float w, float h, ImU32 fill = card, float r = 12, ImU32 edge = border) {
    if (w <= 0 || h <= 0) return;
    auto* d = G::GetWindowDrawList();
    if (fill) d->AddRectFilled(p, at(p, w, h), color(fill), px(r));
    if (edge) d->AddRect(p, at(p, w, h), color(edge), px(r), 0, std::max(1.f, dpi()));
}
void line(ImVec2 p, ImVec2 q, ImU32 c = border, float weight = 1) {
    G::GetWindowDrawList()->AddLine(p, q, color(c), std::max(1.f, weight * dpi()));
}
void dot(ImVec2 p, float r, ImU32 c) {
    G::GetWindowDrawList()->AddCircleFilled(p, std::max(1.f, r * dpi()), color(c), 24);
}
void finish(ImVec2 p, float h) { place(p); G::Dummy(wh(1, h)); }
void gap(float h) { if (h > 0) G::Dummy(wh(1, h)); }
void paragraph(SV s, ImU32 c = mute, float size = 14) {
    if (s.empty()) return;
    Font ft(size);
    G::PushStyleColor(ImGuiCol_Text, c);
    G::PushTextWrapPos(0);
    G::TextUnformatted(s.data(), s.data() + s.size());
    G::PopTextWrapPos();
    G::PopStyleColor();
}
void title(SV s) {
    Font ft(26);
    G::TextUnformatted(s.data(), s.data() + s.size());
}
bool hover() { return G::IsItemHovered() || G::IsItemFocused(); }
bool hit(const char* id, ImVec2 p, float w, float h) {
    place(p);
    return G::InvisibleButton(id, wh(std::max(2.f, w), std::max(2.f, h)), ImGuiButtonFlags_EnableNav);
}

S pathstr(const std::filesystem::path& p) {
    auto s = p.u8string();
    return S(reinterpret_cast<const char*>(s.data()), s.size());
}
bool has(SV s, SV q) {
    auto fold = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + 32 : int(c); };
    return q.empty() || std::search(s.begin(), s.end(), q.begin(), q.end(),
                                    [&](char a, char b) { return fold(a) == fold(b); }) != s.end();
}
S val(const Value& v) {
    if (auto p = std::get_if<S>(&v)) return *p;
    if (auto p = std::get_if<bool>(&v)) return *p ? "true" : "false";
    if (auto p = std::get_if<int32_t>(&v)) return std::to_string(*p);
    char b[40];
    std::snprintf(b, sizeof b, "%.5g", std::get<float>(v));
    return b;
}
const char* type_name(const Value& v) {
    static constexpr const char* names[] = {"Bool", "Int32", "Float", "String"};
    return names[v.index()];
}
S label(const Module& m) {
    return m.name.empty() ? m.id : m.name;
}
S keylabel(const Module& mod, const S& k) {
    for (const auto& r : mod.routes) {
        if (r.state == k) {
            if (!r.label.empty()) return r.label;
            SV t = r.target;
            if (t.starts_with("/avatar/parameters/")) return S(t.substr(19));
            if (!t.empty()) return S(t);
        }
    }
    auto cut = k.find_last_of("./:");
    SV tail = (cut != S::npos && cut + 1 < k.size()) ? SV(k).substr(cut + 1) : SV(k);
    S out(tail);
    std::replace(out.begin(), out.end(), '_', ' ');
    return out;
}
std::optional<std::filesystem::path> pick_manifest_file(HWND owner, const wchar_t* title) {
    wchar_t buf[32768]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"MFO 插件清单 (*.json)\0*.json\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return std::nullopt;
    return std::filesystem::path(buf);
}

// Smooth animated tooltip controller (hover dwell + ease-out rise enter + fast ease-in exit).
struct TooltipState {
    ImGuiID active_id = 0;
    ImGuiID seen_id = 0;
    S text;
    ImVec2 anchor{0, 0};
    double dwell_start = -10.0;
    double show_start = -10.0;
    double hide_start = -10.0;
    bool visible = false;
    bool hovered_this_frame = false;

    void begin_frame() { hovered_this_frame = false; }

    void offer(const S& s) {
        if (s.empty()) return;
        if (!G::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) return;
        const ImGuiID id = G::GetItemID();
        const ImVec2 rmin = G::GetItemRectMin();
        const ImVec2 rmax = G::GetItemRectMax();
        const ImVec2 target_anchor{snap((rmin.x + rmax.x) * 0.5f), snap(rmax.y + px(8))};
        const double now = G::GetTime();
        hovered_this_frame = true;
        if (seen_id != id) {
            seen_id = id;
            // Moving directly from an already-visible tooltip skips the dwell delay.
            dwell_start = visible ? (now - 0.30) : now;
            if (visible) show_start = now;
        }
        if (now - dwell_start >= 0.28 || visible) {
            if (!visible) {
                visible = true;
                show_start = now;
            }
            active_id = id;
            text = s;
            anchor = target_anchor;
        }
    }

    void draw(ImVec2 vp_min, ImVec2 vp_size) {
        const double now = G::GetTime();
        if (!hovered_this_frame) {
            seen_id = 0;
            if (visible) {
                visible = false;
                hide_start = now;
            }
        }
        if (text.empty()) return;
        float t = 0.f;
        float y_off = 0.f;
        if (visible) {
            const float p = step(show_start, 0.16f);
            t = mokufu::reduced_motion() ? 1.f : mokufu::ease::out_cubic(p);
            y_off = mokufu::reduced_motion() ? 0.f : px(5.f) * (1.f - t);
        } else {
            const float p = step(hide_start, 0.11f);
            if (p >= 1.f || mokufu::reduced_motion()) {
                text.clear();
                active_id = 0;
                return;
            }
            const float out = p * p; // fast ease-in exit
            t = 1.f - out;
            y_off = px(3.f) * out;
        }
        if (t <= 0.005f) return;

        Font ft(13);
        const float max_text_w = px(320.f);
        const ImVec2 pad = wh(10, 7);
        const ImVec2 tsz = G::CalcTextSize(text.c_str(), text.c_str() + text.size(), false, max_text_w);
        const ImVec2 bsz{std::ceil(tsz.x) + pad.x * 2.f, std::ceil(tsz.y) + pad.y * 2.f};
        const float margin = px(10);
        float x = snap(anchor.x - bsz.x * 0.5f);
        float y = snap(anchor.y + y_off);
        if (x + bsz.x > vp_min.x + vp_size.x - margin) x = snap(vp_min.x + vp_size.x - margin - bsz.x);
        if (x < vp_min.x + margin) x = snap(vp_min.x + margin);
        if (y + bsz.y > vp_min.y + vp_size.y - margin) y = snap(anchor.y - bsz.y - px(38) - y_off);
        if (y < vp_min.y + margin) y = snap(vp_min.y + margin);

        const ImVec2 pmin{x, y};
        const ImVec2 pmax{x + bsz.x, y + bsz.y};
        auto* d = G::GetForegroundDrawList();
        const float r = px(8);
        mokufu::draw_shadow(d, pmin, pmax, r, 1.8f * t);
        d->AddRectFilled(pmin, pmax, with_alpha(IM_COL32(28, 38, 50, 250), t), r);
        d->AddRect(pmin, pmax, with_alpha(border_hi, t * 0.9f), r, 0, std::max(1.f, dpi()));
        d->AddText(G::GetFont(), G::GetFontSize(), {snap(pmin.x + pad.x), snap(pmin.y + pad.y)},
                   with_alpha(fg, t), text.c_str(), text.c_str() + text.size(), max_text_w);
    }
};

struct Frame {
    std::vector<Module> modules;
    std::vector<ModuleIssue> issues;
    std::map<S, Value> states;
    std::map<S, std::optional<Value>> params;
    std::set<S> applies;
    S avatar, query, catalog, udp, receiver_error, receiver;
    bool suspended{}, user_pause{}, transport_pause{}, querying{}, connected{};
    int listen{}, target{}, http{}, remote{};
    uint64_t sent{}, received{}, revision{};

    static Frame read(Backend& b, std::mutex& mutex) {
        std::lock_guard lock(mutex);
        Frame f;
        f.modules = b.runtime.modules();
        f.issues = b.issues();
        f.states = b.runtime.state();
        f.suspended = b.runtime.output_suspended();
        f.user_pause = b.user_paused();
        f.transport_pause = b.runtime.transport_suspended();
        f.revision = b.runtime.revision();
        f.avatar = b.avatar;
        f.query = b.query_status;
        f.catalog = b.catalog_error;
        f.udp = b.socket_error;
        f.receiver_error = b.receiver_error;
        f.receiver = b.receiver_status();
        f.querying = b.querying;
        f.connected = b.query.http_port && b.query_status == b.query.name;
        f.listen = b.listen;
        f.target = b.target;
        f.http = b.http_port();
        f.remote = b.query.http_port;
        f.sent = b.sent;
        f.received = b.received;
        auto add = [&](const S& path, bool listed) {
            if (!path.starts_with("/avatar/parameters/")) return;
            if (auto* v = b.runtime.observed_parameter(path)) f.params[path] = *v;
            else if (listed) f.params.try_emplace(path);
        };
        for (const auto& p : b.query.parameters) add(p, true);
        for (const auto& [k, v] : f.states)
            if (k.starts_with("osc:/avatar/parameters/")) add(k.substr(4), false);
        for (const auto& mod : f.modules) {
            if (b.runtime.applies_to_avatar(mod)) f.applies.insert(mod.id);
            for (const auto& r : mod.routes) {
                if (r.kind == RouteKind::osc) add(r.target, false);
                if (r.state.starts_with("osc:")) add(r.state.substr(4), false);
            }
        }
        return f;
    }

    S face() const {
        auto i = states.find("osc:/avatar/avatarfullfacetracking");
        if (i != states.end())
            if (auto v = std::get_if<bool>(&i->second)) return *v ? "面捕已就绪" : "头像未启用面捕";
        return "等待面捕信号";
    }
};

struct Skin {
    int n = 0;
    void set(ImGuiCol i, ImU32 c) { G::PushStyleColor(i, c); ++n; }
    Skin() {
        set(ImGuiCol_Text, fg);
        set(ImGuiCol_TextDisabled, faint);
        set(ImGuiCol_ChildBg, transparent);
        set(ImGuiCol_Border, border);
        set(ImGuiCol_PopupBg, card);
        set(ImGuiCol_Separator, border);
        set(ImGuiCol_FrameBg, soft);
        set(ImGuiCol_FrameBgHovered, sel);
        set(ImGuiCol_FrameBgActive, sel);
        set(ImGuiCol_Button, soft);
        set(ImGuiCol_ButtonHovered, sel);
        set(ImGuiCol_ButtonActive, rail);
        set(ImGuiCol_Header, soft);
        set(ImGuiCol_HeaderHovered, sel);
        set(ImGuiCol_TableHeaderBg, soft);
        set(ImGuiCol_TableBorderLight, border);
        set(ImGuiCol_NavCursor, accent);
        set(ImGuiCol_ScrollbarBg, transparent);
        G::PushStyleVar(ImGuiStyleVar_WindowPadding, wh(0, 0));
        G::PushStyleVar(ImGuiStyleVar_ChildRounding, 0);
        G::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0);
        G::PushStyleVar(ImGuiStyleVar_FrameRounding, px(7));
        G::PushStyleVar(ImGuiStyleVar_PopupRounding, px(8));
        G::PushStyleVar(ImGuiStyleVar_FramePadding, wh(8, 5));
        G::PushStyleVar(ImGuiStyleVar_ItemSpacing, wh(8, 4));
        G::PushStyleVar(ImGuiStyleVar_CellPadding, wh(10, 7));
    }
    ~Skin() { G::PopStyleVar(8); G::PopStyleColor(n); }
};

enum class Icon { home, person, sliders, plugin, link, refresh, folder, back, plus };
void icon(Icon id, ImVec2 c, ImU32 cl, float angle = 0, float z = 1) {
    auto* d = G::GetWindowDrawList();
    auto pt = [&](float x, float y) { return ImVec2{c.x + x * dpi() * z, c.y + y * dpi() * z}; };
    auto l = [&](float x, float y, float u, float v) { line(pt(x, y), pt(u, v), cl, 1.5f * z); };
    auto circ = [&](float x, float y, float r) {
        d->AddCircle(pt(x, y), r * dpi() * z, color(cl), 24, 1.5f * dpi() * z);
    };
    if (id == Icon::plus) { l(-5.5f, 0, 5.5f, 0); l(0, -5.5f, 0, 5.5f); }
    if (id == Icon::home) {
        l(-7.5f, -1, 0, -6.8f); l(0, -6.8f, 7.5f, -1);
        l(-5.5f, -2, -5.5f, 6.5f); l(-5.5f, 6.5f, 5.5f, 6.5f); l(5.5f, 6.5f, 5.5f, -2);
        l(-1.5f, 6.5f, -1.5f, 2); l(-1.5f, 2, 1.5f, 2); l(1.5f, 2, 1.5f, 6.5f);
    }
    if (id == Icon::person) {
        circ(0, -3.8f, 3.6f);
        d->PathArcTo(pt(0, 7.2f), 6.6f * dpi() * z, 3.14159f, 6.28318f, 20);
        d->PathStroke(color(cl), 0, 1.5f * dpi() * z);
        l(-6.6f, 7.2f, 6.6f, 7.2f);
    }
    if (id == Icon::sliders) {
        l(-7.5f, -3.8f, -1, -3.8f); l(4, -3.8f, 7.5f, -3.8f); circ(1.5f, -3.8f, 2.3f);
        l(-7.5f, 3.8f, -4, 3.8f); circ(-1.5f, 3.8f, 2.3f); l(1, 3.8f, 7.5f, 3.8f);
    }
    if (id == Icon::plugin) {
        for (int y : {-5, 1})
            for (int x : {-5, 1})
                d->AddRect(pt(float(x), float(y)), pt(float(x + 4), float(y + 4)),
                           color(cl), dpi(), 0, 1.4f * dpi() * z);
    }
    if (id == Icon::link) {
        circ(-3.8f, 0, 5.5f);
        circ(3.8f, 0, 5.5f);
    }
    if (id == Icon::folder) {
        l(-7.5f, -4.8f, -2, -4.8f); l(-2, -4.8f, 0, -2.8f); l(0, -2.8f, 7.5f, -2.8f);
        l(7.5f, -2.8f, 7.5f, 5.8f); l(7.5f, 5.8f, -7.5f, 5.8f); l(-7.5f, 5.8f, -7.5f, -4.8f);
    }
    if (id == Icon::back) {
        l(2, -4.5f, -2.5f, 0);
        l(-2.5f, 0, 2, 4.5f);
    }
    if (id == Icon::refresh) {
        const float e = angle + 5.15f, r = 6.5f;
        d->PathArcTo(c, r * z * dpi(), angle + 0.35f, e, 24);
        d->PathStroke(color(cl), 0, 1.55f * z * dpi());
        const float ca = std::cos(e), sa = std::sin(e);
        const float tx = -sa, ty = ca;
        const ImVec2 tip_pt = pt(r * ca, r * sa);
        const ImVec2 a_tip{tip_pt.x + tx * 2.2f * dpi() * z, tip_pt.y + ty * 2.2f * dpi() * z};
        const ImVec2 a_out{tip_pt.x + (-tx * 3.2f + ca * 2.8f) * dpi() * z,
                           tip_pt.y + (-ty * 3.2f + sa * 2.8f) * dpi() * z};
        const ImVec2 a_in{tip_pt.x + (-tx * 3.2f - ca * 2.6f) * dpi() * z,
                          tip_pt.y + (-ty * 3.2f - sa * 2.6f) * dpi() * z};
        d->AddTriangleFilled(a_tip, a_out, a_in, color(cl));
    }
}

// Anticipation pullback (-24 deg, 65ms) then crisp ease-out spin (+384 deg, 315ms).
float rotation(double start, bool spinning = false) {
    if (mokufu::reduced_motion()) return 0.f;
    if (spinning) return float(std::fmod(G::GetTime() * 4.8, 6.2831853));
    const float t = float(G::GetTime() - start);
    if (t < 0.f || t > 0.38f) return 0.f;
    return 0.01745329f * (t < 0.065f
                              ? -24.f * mokufu::ease::out_cubic(t / 0.065f)
                              : -24.f + 384.f * mokufu::ease::out_cubic(unit((t - 0.065f) / 0.315f)));
}

// Volume-preserving press squash button with centered icon + text.
bool action(const char* id, const S& name, ImVec2 p, float w, Icon ico, double time = -10, bool spinning = false) {
    bool click = hit(id, p, w, 34);
    bool active = G::IsItemActive();
    float press = unit(spring(id, 1, active ? 1.f : 0.f, 480, 28));
    float h = unit(spring(id, 2, hover() ? 1.f : 0.f, 320, 26));
    const float dx = -0.8f * press; // slight horizontal expand on press (volume preservation)
    const float dy = 1.0f * press;  // slight vertical squash on press
    const ImVec2 q = at(p, dx, dy);
    const float qw = w - 2.f * dx, qh = 34.f - 2.f * dy;
    rect(q, qw, qh, blend(soft, sel, h * 0.65f), 8, blend(border, border_hi, h));
    const float tw = textw(name, 14);
    const float content_w = 18.f + (name.empty() ? 0.f : 6.f + tw);
    const float start_x = std::max(10.f, (qw - content_w) * 0.5f);
    icon(ico, at(q, start_x + 7.f + 1.5f * h, qh * 0.5f), blend(mute, fg, 0.7f + 0.3f * h),
         rotation(time, spinning), 0.95f);
    if (!name.empty()) text_mid(q, qh, start_x + 22.f, name, 14, fg, qw - start_x - 26.f);
    return click;
}

// Disney-tuned toggle switch: exact even 20px track centered at y=13, underdamped spring,
// volume-preserving squash & stretch, soft cyan glow bloom, and ON confirmation ripple.
bool toggle(const char* id, bool on, ImVec2 p) {
    bool clicked = hit(id, p, 38, 26);
    bool hot = hover();
    auto* st = G::GetStateStorage();
    auto widget = G::GetID(id);
    const auto prevKey = ImHashStr("/previous", 0, widget);
    const auto prevOn = ImHashStr("/on", 0, widget);
    const auto ringKey = ImHashStr("/ring", 0, widget);
    float v = spring(id, 0, on ? 1.f : 0.f, 340, 22);
    float old = st->GetFloat(prevKey, v);
    st->SetFloat(prevKey, v);
    if (st->GetInt(prevOn, on) != int(on)) {
        if (on) st->SetFloat(ringKey, float(G::GetTime()));
        st->SetInt(prevOn, on);
    }
    float h = unit(spring(id, 2, hot ? 1.f : 0.f, 320, 24));
    float pr = unit(spring(id, 3, G::IsItemActive() ? 1.f : 0.f, 500, 28));
    auto* d = G::GetWindowDrawList();
    const float v_clamped = std::clamp(v, 0.f, 1.f);
    if (v_clamped > 0.02f) {
        d->AddRectFilled(at(p, -1, 2), at(p, 39, 24), with_alpha(accent, 0.14f * v_clamped), px(11));
    }
    // Track: exact y=3..23 (height 20px, center y=13.0)
    d->AddRectFilled(at(p, 0, 3 + 0.6f * pr), at(p, 38, 23 - 0.6f * pr), blend(rail, accent, v_clamped), px(10));
    if (h > 0.01f) {
        d->AddRect(at(p, -0.5f, 2.5f), at(p, 38.5f, 23.5f), blend(transparent, accent_soft, 0.55f * h),
                   px(10.5f), 0, std::max(1.f, dpi()));
    }
    const ImVec2 c = at(p, 10.f + 18.f * std::clamp(v, -0.09f, 1.09f), 13.f);
    const float speed = std::abs(v - old) / std::max(0.001f, G::GetIO().DeltaTime);
    const float stretch = mokufu::reduced_motion() ? 1.f : 1.f + std::min(0.32f, speed * 0.032f) + 0.08f * pr;
    const float r = (7.0f + 0.45f * h) * dpi();
    d->AddEllipseFilled(c, {r * stretch, r / stretch}, color(fg), 0.f, 24);
    const float rt = step(st->GetFloat(ringKey, -10.f), 0.26f);
    if (rt < 1.f && !mokufu::reduced_motion()) {
        const float re = mokufu::ease::out_cubic(rt);
        d->AddCircle(c, (8.f + 7.f * re) * dpi(), with_alpha(accent_soft, (1.f - re) * 0.55f), 24, std::max(1.f, dpi()));
    }
    return clicked;
}

int resize_input(ImGuiInputTextCallbackData* d) {
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto& s = *static_cast<S*>(d->UserData);
        s.resize(d->BufTextLen);
        d->Buf = s.data();
    }
    return 0;
}

void search(const char* id, const char* hint, S& s, float w, TooltipState& tips) {
    G::PushID(id);
    auto p = pos();
    auto* d = G::GetWindowDrawList();
    rect(p, w, 34, bar, 8, border);
    place(at(p, 30, 1));
    G::SetNextItemWidth(px(std::max(8.f, w - 58)));
    Font ft(14);
    const float vpad = std::max(0.f, (px(32) - G::GetTextLineHeight()) * 0.5f);
    G::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(1), std::floor(vpad)));
    for (auto c : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive})
        G::PushStyleColor(c, transparent);
    G::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    G::InputTextWithHint("##input", hint, s.data(), s.capacity() + 1,
                         ImGuiInputTextFlags_CallbackResize, resize_input, &s);
    const bool focus = G::IsItemActive();
    const bool hovered = G::IsItemHovered();
    G::PopStyleColor(3);
    G::PopStyleVar(2);

    const float h = unit(spring("##input", 1, focus ? 1.f : hovered ? 0.35f : 0.f, 340, 26));
    const ImU32 mag_col = blend(mute, accent_soft, focus ? 1.f : h * 0.6f);
    d->AddCircle(at(p, 14, 16), 4.8f * dpi(), color(mag_col), 20, 1.45f * dpi());
    line(at(p, 17.5f, 19.5f), at(p, 21.5f, 23.5f), mag_col, 1.45f);
    if (h > 0.01f) {
        if (focus) {
            d->AddRect(at(p, -1.5f, -1.5f), at(p, w + 1.5f, 35.5f), with_alpha(accent, h * 0.22f),
                       px(9.5f), 0, 2.f * dpi());
        }
        d->AddRect(p, at(p, w, 34), blend(border, accent, h), px(8), 0, std::max(1.f, dpi()));
    }
    const float clear_vis = unit(spring("##clear_vis", 0, s.empty() ? 0.f : 1.f, 380, 26));
    if (!s.empty()) {
        if (hit("##clear", at(p, w - 28, 2), 26, 30)) s.clear();
        const float ch = unit(spring("##clear", 1, hover() ? 1.f : 0.f, 360, 26));
        const float cs = 3.2f * (0.7f + 0.3f * clear_vis + 0.1f * ch);
        const ImVec2 cc = at(p, w - 15, 17);
        const ImU32 cl = blend(mute, fg, ch);
        line({cc.x - px(cs), cc.y - px(cs)}, {cc.x + px(cs), cc.y + px(cs)}, cl, 1.45f);
        line({cc.x + px(cs), cc.y - px(cs)}, {cc.x - px(cs), cc.y + px(cs)}, cl, 1.45f);
        tips.offer("清空搜索");
    }
    finish(p, 34);
    G::PopID();
}
} // namespace

struct HostUi::Impl {
    enum class Page { overview, avatar, debug, module };
    Page page = Page::overview;
    S selected, shown, error, toast, module_filter, param_filter, bus_filter, confirm_remove;
    std::map<S, bool> drawers;
    std::map<S, Value> prior;
    std::map<S, double> changed;
    TooltipState tips;
    UpdateUi updates;
    double entered = -10, toast_time = -10, discover_time = -10, reload_time = -10, last_rx = -1000, rate_time = -1;
    uint64_t last_seen{}, old_rx{}, old_tx{};
    double rx_rate{}, tx_rate{};
    bool first = true;
    int port{};

    template <class F>
    bool command(std::mutex& m, F&& fn) {
        try {
            std::lock_guard lock(m);
            fn();
            error.clear();
            return true;
        } catch (const std::exception& ex) {
            error = ex.what();
            return false;
        }
    }
    void note(S s) { toast = std::move(s); toast_time = G::GetTime(); }
    const Module& live(Backend& b, const Frame& f, const Module& orig) {
        const auto& mods = b.runtime.modules();
        auto i = std::ranges::find(mods, orig.id, &Module::id);
        if (i == mods.end() || b.runtime.revision() != f.revision || i->enabled != orig.enabled)
            throw std::runtime_error("插件刚刚更新，请重试。");
        return *i;
    }
    void enable(Backend& b, std::mutex& m, const Frame& f, const Module& mod) {
        command(m, [&] {
            auto& x = live(b, f, mod);
            b.runtime.set_enabled(x.id, !x.enabled);
        });
    }
    void publish(Backend& b, std::mutex& m, const Frame& f, const Module& mod, const S& k, float v) {
        if (!std::isfinite(v)) return;
        command(m, [&] {
            auto& x = live(b, f, mod);
            if (!x.enabled || !b.runtime.applies_to_avatar(x) || k.starts_with("osc:") ||
                !std::ranges::any_of(x.routes, [&](const Route& r) { return r.state == k; }))
                throw std::runtime_error("此控件当前不可写。");
            if (!b.runtime.publish(k, std::clamp(v, 0.f, 1.f)))
                throw std::runtime_error("输出已暂停。");
        });
    }
    void query(Backend& b, std::mutex& m) {
        if (command(m, [&] { if (!b.querying) b.query_endpoint(port); })) discover_time = G::GetTime();
    }
    void pause(Backend& b, std::mutex& m, const Frame& f) {
        command(m, [&] {
            if (b.user_paused() != f.user_pause) throw std::runtime_error("暂停状态刚刚改变，请重试。");
            b.set_user_paused(!f.user_pause);
            note(!f.user_pause ? "已暂停输出"
                 : b.runtime.transport_suspended() ? "已取消手动暂停，等待确认端点"
                                                   : "已恢复输出");
        });
    }
    void reload(Backend& b, std::mutex& m) {
        command(m, [&] {
            b.runtime.reload();
            reload_time = G::GetTime();
            note(b.runtime.issues().empty()
                     ? "扫描完成 · " + std::to_string(b.runtime.modules().size()) + " 个插件"
                     : "扫描完成，有清单问题待查看");
        });
    }
    void open_folder(const Options& o) {
        auto rc = reinterpret_cast<INT_PTR>(
            ShellExecuteW(nullptr, L"open", o.modules.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        if (rc <= 32) error = "无法打开插件目录：" + pathstr(o.modules) + "（" + std::to_string(rc) + "）";
    }
    void import_plugin(Backend& b, std::mutex& m, const Options& o) {
        HWND owner = static_cast<HWND>(G::GetMainViewport()->PlatformHandleRaw);
        auto chosen = pick_manifest_file(owner, L"选择要导入的插件清单 (.json)");
        if (!chosen) return;
        try {
            auto res = host::install_manifest(*chosen, o.modules, o.config);
            command(m, [&] { b.runtime.reload(); reload_time = G::GetTime(); });
            selected = res.id;
            note("已导入插件：" + res.name);
        } catch (const std::exception& ex) { error = ex.what(); }
    }
    void update_plugin(Backend& b, std::mutex& m, const Options& o, const Module& mod) {
        HWND owner = static_cast<HWND>(G::GetMainViewport()->PlatformHandleRaw);
        auto chosen = pick_manifest_file(owner, L"选择新的插件清单 (.json)");
        if (!chosen) return;
        try {
            auto preview = host::parse_manifest(*chosen);
            if (preview.id != mod.id)
                throw std::runtime_error("所选清单的插件 ID（" + preview.id + "）与当前插件（" + mod.id + "）不一致。");
            auto res = host::update_manifest(*chosen, o.modules, o.config);
            command(m, [&] { b.runtime.reload(); reload_time = G::GetTime(); });
            note("已更新插件：" + res.name);
        } catch (const std::exception& ex) { error = ex.what(); }
    }
    void remove_plugin(Backend& b, std::mutex& m, const Options& o, const Module& mod) {
        try {
            auto res = host::remove_manifest(mod.id, o.modules, o.config);
            command(m, [&] { b.runtime.reload(); reload_time = G::GetTime(); });
            confirm_remove.clear();
            page = Page::overview;
            note("已移除插件：" + res.name);
        } catch (const std::exception& ex) { error = ex.what(); }
    }
    void update_rates(const Frame& f) {
        double t = G::GetTime();
        if (last_seen != f.received) {
            if (!first) last_rx = t;
            last_seen = f.received;
        }
        if (rate_time < 0 || t - rate_time >= 0.5) {
            if (rate_time >= 0 && t > rate_time) {
                rx_rate = double(f.received - old_rx) / (t - rate_time);
                tx_rate = double(f.sent - old_tx) / (t - rate_time);
            }
            old_rx = f.received;
            old_tx = f.sent;
            rate_time = t;
        }
    }
    std::pair<S, ImU32> status(const Frame& f) const {
        if (!f.udp.empty() || !f.receiver_error.empty()) return {"连接异常", red};
        if (f.user_pause) return {"输出已暂停", amber};
        if (f.transport_pause) return {"等待确认端点", amber};
        if (f.connected || (!f.avatar.empty() && G::GetTime() - last_rx < 4)) return {"VRChat 已连接", accent};
        if (G::GetTime() - last_rx < 4) return {"正在接收 OSC", accent};
        return {f.querying ? "正在发现 VRChat" : "等待 VRChat", mute};
    }
    S modstate(const Frame& f, const Module& m) const {
        if (!m.enabled) return "已停用";
        if (!f.applies.contains(m.id)) return "等待匹配头像";
        if (f.suspended) return "输出已暂停";
        if (m.pending_validation) return "映射待核对";
        return "已启用";
    }
    S applicability(const Frame& f, const Module& m) const {
        return m.avatar_ids.empty() ? "通用头像" : f.applies.contains(m.id) ? "匹配当前头像" : "等待匹配头像";
    }
    S page_title(const Frame& f) const {
        if (page == Page::avatar) return "我的头像";
        if (page == Page::debug) return "连接与调试";
        if (page == Page::module) {
            auto i = std::ranges::find(f.modules, selected, &Module::id);
            if (i != f.modules.end()) return label(*i);
        }
        return "概览";
    }

    void top(Backend& b, std::mutex& m, const Frame& f, ImVec2 p, float w) {
        constexpr float H = 46.f;
        rect(p, w, H, bar, 0, 0);
        line(at(p, 0, H - 1), at(p, w, H - 1));
        icon(Icon::link, at(p, 24, H * 0.5f), accent, 0, 1.08f);

        auto [st, c] = status(f);
        const float rw = 34.f;
        const float pause_w = w < 520 ? 40.f : 108.f;
        const float sw = std::min(textw(st, 14) + 28.f, std::max(24.f, w * 0.3f));
        const float refresh_x = w - rw - 14.f;
        const float pause_x = refresh_x - pause_w - 14.f;
        const float status_x = pause_x - sw - 16.f;

        text_mid(p, H, 46.f, page_title(f), 16, fg, status_x - 56.f);

        // Status pill (clickable -> Diagnostics) with gentle breathing halo when live
        if (hit("##connection", at(p, status_x, 6), sw, 34)) page = Page::debug;
        const float sh = unit(spring("##connection", 0, hover() ? 1.f : 0.f, 340, 26));
        if (sh > 0.01f) rect(at(p, status_x, 6), sw, 34, with_alpha(soft, sh), 8, 0);
        const ImVec2 dc = at(p, status_x + 11.f, H * 0.5f);
        if (c == accent && !mokufu::reduced_motion()) {
            const float pulse = 0.5f + 0.5f * std::sin(float(G::GetTime()) * 2.4f);
            G::GetWindowDrawList()->AddCircleFilled(dc, (5.2f + 2.4f * pulse) * dpi(),
                                                    with_alpha(accent, 0.14f * (1.f - 0.45f * pulse)), 20);
        }
        dot(dc, 3.5f, c);
        text_mid(p, H, status_x + 21.f, st, 14, fg, sw - 24.f);
        tips.offer("UDP " + std::to_string(f.listen) + " → " + std::to_string(f.target) + "\n" + f.query);

        line(at(p, pause_x - 8, 14), at(p, pause_x - 8, 32));
        if (pause_w > 50.f) text_mid(p, H, pause_x, "暂停输出", 14, mute, 62.f);
        // Toggle center is +13 -> at y=10, toggle center = 23 == H/2!
        if (toggle("##output-pause", f.user_pause, at(p, pause_x + pause_w - 38.f, 10.f))) pause(b, m, f);
        tips.offer(f.user_pause ? "取消手动暂停；仍须通过端点安全确认。" : "暂停插件输出，保留接收与端点发现。");

        line(at(p, refresh_x - 7, 14), at(p, refresh_x - 7, 32));
        G::BeginDisabled(f.querying || port < 0 || port > 65535);
        bool go = hit("##refresh", at(p, refresh_x, 6), rw, 34);
        float rh = unit(spring("##refresh", 0, hover() ? 1.f : 0.f, 340, 26));
        if (rh > 0.01f) rect(at(p, refresh_x, 6), rw, 34, with_alpha(soft, rh), 8, 0);
        icon(Icon::refresh, at(p, refresh_x + rw * 0.5f, H * 0.5f), blend(mute, fg, 0.6f + 0.4f * rh),
             rotation(discover_time, f.querying));
        tips.offer("重新发现 VRChat 端点");
        G::EndDisabled();
        if (go) query(b, m);
    }

    void sidebar(Backend& b, std::mutex& m, const Frame& f, ImVec2 p, float w, float h) {
        place(p);
        G::PushStyleColor(ImGuiCol_ChildBg, panel);
        G::BeginChild("sidebar", wh(w, h), 0, immobile);
        G::PopStyleColor();

        constexpr std::array pages = {Page::overview, Page::avatar, Page::debug};
        constexpr const char* ids[] = {"overview", "avatar", "debug"};
        constexpr const char* names[] = {"概览", "我的头像", "连接与调试"};
        constexpr Icon icons[] = {Icon::home, Icon::person, Icon::sliders};

        auto* d = G::GetWindowDrawList();
        const float rw = w - 24.f;
        const float nav_alpha = unit(spring("nav/vis", 0, page != Page::module ? 1.f : 0.f, 320, 26));
        if (nav_alpha > 0.01f) {
            const int index = page == Page::avatar ? 1 : page == Page::debug ? 2 : 0;
            const float yp = spring("nav/pill", 0, 16.f + 42.f * index, 270, 23);
            const float yd = spring("nav/dot", 0, 35.f + 42.f * index, 190, 20);
            rect(at(p, 12, yp), rw, 38, with_alpha(sel, nav_alpha), 8, 0);
            dot(at(p, w - 28, yd), 3.4f, with_alpha(accent, nav_alpha));
        }

        for (int i = 0; i < 3; i++) {
            G::PushID(ids[i]);
            const ImVec2 q = at(p, 12, 16.f + 42.f * i);
            if (hit("##page", q, rw, 38)) page = pages[i];
            const float hv = unit(spring("##page", 0, hover() ? 1.f : 0.f, 340, 26));
            if (hv > 0.01f && page != pages[i])
                d->AddRectFilled(q, at(q, rw, 38), with_alpha(soft, hv * 0.85f), px(8));
            icon(icons[i], at(q, 17.f + 2.5f * hv, 19.f), page == pages[i] ? accent_soft : blend(mute, fg, hv * 0.5f));
            text_mid(q, 38.f, 36.f, names[i], 15, page == pages[i] ? fg : blend(fg, fg, 1.f), rw - 56.f);
            if (i == 0 && page != Page::overview && updates.phase() == UpdatePhase::available)
                dot(at(q, rw - 16.f, 19.f), 3.1f, accent);
            if (i == 2 && (!f.issues.empty() || !f.catalog.empty() || !f.udp.empty() || !f.receiver_error.empty()))
                dot(at(q, rw - 16.f, 19.f), 3.1f, amber);
            G::PopID();
        }

        line(at(p, 14, 152), at(p, w - 14, 152));
        place(at(p, 14, 168));
        search("module-search", "搜索插件…", module_filter, w - 28.f, tips);
        text_at(at(p, 16, 218), "已加载插件", 12, faint, w - 32.f);

        place(at(p, 0, 240));
        G::BeginChild("module-list", wh(w, std::max(1.f, h - 240.f)), 0, ImGuiWindowFlags_NoBackground);
        auto start = pos();
        auto* ld = G::GetWindowDrawList();
        const float mw = width() - 24.f;
        const float row_h = 44.f;
        const float row_step = 48.f;

        // Pass 1: find active module Y for smooth gliding selection pill
        float active_y = -1.f;
        float scan_y = 0.f;
        for (const auto& mod : f.modules) {
            S name = label(mod);
            if (!has(name, module_filter) && !has(mod.name, module_filter) && !has(mod.id, module_filter)) continue;
            if (page == Page::module && selected == mod.id) active_y = scan_y;
            scan_y += row_step;
        }
        const float mod_pill_alpha = unit(spring("mod/vis", 0, active_y >= 0.f ? 1.f : 0.f, 320, 26));
        if (mod_pill_alpha > 0.01f && active_y >= 0.f) {
            const float mp = spring("mod/pill", 0, active_y, 270, 23);
            const float md = spring("mod/dot", 0, active_y + row_h * 0.5f, 190, 20);
            rect(at(start, 12, mp), mw, row_h, with_alpha(sel, mod_pill_alpha), 8, 0);
            dot(at(start, 12 + 7.f, md), 2.8f, with_alpha(accent, mod_pill_alpha));
        }

        float y = 0.f;
        for (const auto& mod : f.modules) {
            S name = label(mod);
            if (!has(name, module_filter) && !has(mod.name, module_filter) && !has(mod.id, module_filter)) continue;
            G::PushID(mod.id.c_str());
            const ImVec2 q = at(start, 12, y);
            const bool active = page == Page::module && selected == mod.id;
            const bool go = hit("##select", q, mw - 46.f, row_h);
            const float hv = unit(spring("##select", 0, hover() ? 1.f : 0.f, 340, 26));
            if (go) { page = Page::module; selected = mod.id; }
            if (!active && hv > 0.01f)
                ld->AddRectFilled(q, at(q, mw, row_h), with_alpha(soft, hv * 0.85f), px(8));
            icon(Icon::plugin, at(q, 20.f + 2.f * hv, row_h * 0.5f), active ? accent_soft : blend(mute, fg, hv * 0.5f), 0, 0.92f);
            text_mid(q, row_h, 36.f, name, 14, fg, mw - 84.f);
            tips.offer(name + "\n" + mod.id);
            // Toggle height=26 centered in 44px row -> y = (44 - 26) / 2 = 9.0
            if (toggle("##enabled", mod.enabled, at(q, mw - 42.f, 9.f))) enable(b, m, f, mod);
            tips.offer(mod.enabled ? "停用插件" : "启用插件");
            G::PopID();
            y += row_step;
        }
        if (y == 0.f) {
            text_at(at(start, 16, 6), module_filter.empty() ? "暂无插件" : "没有匹配的插件", 13, mute, w - 32.f);
            y = 32.f;
        }
        finish(start, y);
        G::EndChild();
        G::EndChild();
    }

    struct Block {
        ImVec2 anchor;
        float dy;
        Block(double entered, int i) : anchor(pos()) {
            float t = phase(entered + std::min(i, 2) * 0.045, 0.24f);
            dy = std::round(16.f * (1.f - t));
            place(at(anchor, 0, dy));
            G::PushStyleVar(ImGuiStyleVar_Alpha, G::GetStyle().Alpha * t);
        }
        ~Block() {
            G::PopStyleVar();
            if (dy != 0.f) G::GetCurrentWindow()->DC.CursorPos.y -= px(dy);
        }
    };

    void status_card(const char* id, ImVec2 q, float w, Page dst, Icon ico, const S& name, const S& sub, ImU32 dot_col = 0) {
        constexpr float H = 90.f;
        const bool go = hit(id, q, w, H);
        const bool act = G::IsItemActive();
        const float hv = unit(spring(id, 1, hover() ? 1.f : 0.f, 340, 26));
        const float pr = unit(spring(id, 2, act ? 1.f : 0.f, 500, 28));
        if (go) page = dst;
        const ImVec2 cq = at(q, 0, pr * 1.2f);
        if (hv > 0.02f) mokufu::draw_shadow(G::GetWindowDrawList(), cq, at(cq, w, H), px(12), hv * 1.2f);
        rect(cq, w, H, blend(card, card_hover, hv), 12, blend(border, border_hi, hv * 0.75f));
        icon(ico, at(cq, 26.f + 2.5f * hv, H * 0.5f), blend(mute, fg, 0.6f + 0.4f * hv), 0, 1.15f);
        line(at(cq, 48, 24), at(cq, 48, H - 24));
        if (dot_col) {
            const float h1 = lineh_px(18), h2 = lineh_px(14), g = px(6);
            const float y1 = snap(cq.y + (px(H) - (h1 + g + h2)) * 0.5f);
            const float y2 = snap(y1 + h1 + g);
            text_at({cq.x + px(62), y1}, name, 18, fg, w - 76.f);
            dot({snap(cq.x + px(66)), snap(y2 + h2 * 0.5f)}, 3.3f, dot_col);
            text_at({cq.x + px(76), y2}, sub, 14, mute, w - 90.f);
        } else {
            text_stack(cq, H, 62.f, name, 18, fg, sub, 14, mute, 6.f, w - 76.f);
        }
        tips.offer(sub);
    }

    void overview(Backend& b, std::mutex& m, const Frame& f, const Options& o) {
        {
            Block a(entered, 0);
            const auto phase = updates.phase();
            const bool busy = phase == UpdatePhase::checking || phase == UpdatePhase::downloading ||
                              phase == UpdatePhase::verified || phase == UpdatePhase::launched;
            const bool install = updates.release().has_value();
            const char* label = install ? "下载并安装" : "检查更新";
            if (phase == UpdatePhase::checking) label = "正在检查";
            if (phase == UpdatePhase::downloading) label = "正在下载和校验";
            if (phase == UpdatePhase::verified || phase == UpdatePhase::launched) label = "正在启动安装";
            const auto p = pos();
            const float w = width(), bw = std::min(154.f, w);
            title("概览");
            const float y = w < 250.f ? 40.f : 0.f;
            G::BeginDisabled(busy);
            if (action("##app-update", label, at(p, y ? 0.f : w - bw, y), bw, Icon::refresh, -10, busy)) {
                if (install) updates.download();
                else updates.check();
            }
            G::EndDisabled();
            finish(p, y + 36.f);
            gap(4);
            S status = "风弦 MFO " MFO_VERSION;
            if (install) status += "  →  " + updates.release()->version + "  ·  GitHub / pcwl049/mfo";
            else if (phase == UpdatePhase::current) status += "  ·  已是最新版本";
            paragraph(status, install ? accent_soft : mute, 14);
            if (phase == UpdatePhase::available)
                paragraph("校验通过后将关闭 MFO，打开安装程序。", mute, 13);
            if (phase == UpdatePhase::failed)
                paragraph(updates.error(), red, 13);
        }
        gap(22);
        {
            Block a(entered, 1);
            auto p = pos();
            float w = width();
            bool narrow = w < 420.f;
            float cw = narrow ? w : (w - 18.f) * 0.5f;
            auto [st, stc] = status(f);
            status_card("##connection-card", p, cw, Page::debug, Icon::link, "VRChat 连接", st, stc);
            S identity = f.avatar.empty() ? "尚未识别" : f.avatar;
            status_card("##avatar-card", at(p, narrow ? 0.f : cw + 18.f, narrow ? 102.f : 0.f), cw,
                        Page::avatar, Icon::person, "当前头像", identity + " · " + f.face());
            finish(p, narrow ? 192.f : 90.f);
        }
        gap(26);
        {
            Block a(entered, 2);
            float w = width();
            auto p = pos();
            bool narrow = w < 520.f;
            text_mid(p, 34.f, 0.f, "快捷插件", 20, fg, narrow ? w : w - 360.f);
            float x = narrow ? 0.f : w - 350.f;
            float y = narrow ? 40.f : 0.f;
            if (action("##import", "导入插件", at(p, x, y), 102.f, Icon::plus)) import_plugin(b, m, o);
            tips.offer("校验并导入外部 .json 插件清单");
            if (action("##rescan", "重新扫描", at(p, x + 110.f, y), 106.f, Icon::refresh, reload_time)) reload(b, m);
            if (action("##folder", "打开插件目录", at(p, x + 224.f, y), 126.f, Icon::folder)) open_folder(o);
            tips.offer(pathstr(o.modules));
            finish(p, y + 36.f);
            gap(10);

            if (f.modules.empty()) {
                auto q = pos();
                constexpr float EH = 96.f;
                rect(q, w, EH);
                icon(Icon::folder, at(q, 30, EH * 0.5f), mute, 0, 1.15f);
                text_stack(q, EH, 56.f, "还没有插件", 17, fg, "将插件清单放入目录，然后点击右上角重新扫描。", 14, mute, 6.f, w - 76.f);
                finish(q, EH);
            }
            for (const auto& mod : f.modules) {
                G::PushID(mod.id.c_str());
                auto q = pos();
                constexpr float H = 68.f;
                const bool go = hit("##select", q, w - 62.f, H);
                const bool act = G::IsItemActive();
                const float hv = unit(spring("##select", 0, hover() ? 1.f : 0.f, 340, 26));
                const float pr = unit(spring("##select", 1, act ? 1.f : 0.f, 500, 28));
                if (go) { selected = mod.id; page = Page::module; }
                const ImVec2 cq = at(q, 0, pr * 1.0f);
                if (hv > 0.02f) mokufu::draw_shadow(G::GetWindowDrawList(), cq, at(cq, w, H), px(12), hv * 1.0f);
                rect(cq, w, H, blend(card, card_hover, hv), 12, blend(border, border_hi, hv * 0.75f));
                icon(Icon::plugin, at(cq, 24.f + 2.5f * hv, H * 0.5f), blend(mute, accent_soft, hv * 0.6f), 0, 1.05f);
                S name = label(mod);
                S desc = mod.description.empty() ? mod.id : mod.description;
                const float name_w = std::min(w * 0.36f, textw(name, 16) + 8.f);
                const float div_x = 54.f + name_w;
                if (w >= 520.f) {
                    text_mid(cq, H, 46.f, name, 16, fg, name_w);
                    line(at(cq, div_x, 20), at(cq, div_x, H - 20));
                    text_stack(cq, H, div_x + 16.f, desc, 14, fg, applicability(f, mod), 12, mute, 4.f, w - div_x - 84.f);
                } else {
                    text_stack(cq, H, 46.f, name, 16, fg, applicability(f, mod) + " · " + desc, 13, mute, 4.f, w - 112.f);
                }
                tips.offer(desc + "\n" + applicability(f, mod));
                // Toggle height=26 centered in 68px card -> y = (68 - 26) / 2 = 21.0
                if (toggle("##enabled", mod.enabled, at(cq, w - 54.f, 21.f))) enable(b, m, f, mod);
                tips.offer(modstate(f, mod));
                finish(q, H);
                gap(8);
                G::PopID();
            }
        }
    }

    void knob(Backend& b, std::mutex& m, const Frame& f, const Module& mod, const S& k, ImVec2 p, float w) {
        auto it = f.states.find(k);
        const auto route = std::ranges::find(mod.routes, k, &Route::state);
        float v = route != mod.routes.end() ? route->initial.value_or(0.f) : 0.f;
        if (it != f.states.end()) {
            if (auto a = std::get_if<float>(&it->second)) v = *a;
            else if (auto a = std::get_if<int32_t>(&it->second)) v = float(*a);
            else if (auto a = std::get_if<bool>(&it->second)) v = *a ? 1.f : 0.f;
        }
        if (!std::isfinite(v)) v = 0.f;
        v = unit(v);
        G::PushID(k.c_str());
        G::BeginDisabled(!mod.enabled || f.suspended || !f.applies.contains(mod.id));

        constexpr float row_cy = 34.f; // exact center line of label, track, and thumb
        const float lw = std::min(126.f, w * 0.28f);
        const float sw = std::max(16.f, w - lw);
        text_mid(at(p, 0, row_cy - 16.f), 32.f, 0.f, keylabel(mod, k), 15, fg, lw - 10.f);

        if (route != mod.routes.end() && route->toggle) {
            const bool on = v >= 0.5f;
            if (toggle("##face-toggle", on, at(p, lw + 8.f, row_cy - 13.f)))
                publish(b, m, f, mod, k, on ? 0.f : 1.f);
            text_mid(at(p, lw + 56.f, row_cy - 16.f), 32.f, 0.f, on ? "开启" : "关闭", 14, mute);
            G::EndDisabled();
            G::PopID();
            return;
        }

        const ImVec2 sp = at(p, lw, row_cy - 15.f);
        place(sp);
        G::SetNextItemWidth(px(sw));
        G::PushStyleVar(ImGuiStyleVar_FramePadding, wh(0, std::max(0.f, (30.f - lu(G::GetTextLineHeight())) * 0.5f)));
        for (auto c : {ImGuiCol_FrameBg, ImGuiCol_FrameBgActive, ImGuiCol_FrameBgHovered,
                       ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive, ImGuiCol_Border})
            G::PushStyleColor(c, transparent);
        if (G::SliderFloat("##slider", &v, 0, 1, "", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput))
            publish(b, m, f, mod, k, v);
        const bool active = G::IsItemActive();
        const bool hot = hover() || active;
        G::PopStyleColor(6);
        G::PopStyleVar();

        const float lift = unit(spring("##slider", 1, hot ? 1.f : 0.f, 360, 22));
        const float x = unit(spring("##slider", 2, v, 560, 42));
        const float len = std::max(1.f, sw - 16.f);
        const float left = lw + 8.f;
        const float xp = left + len * x;
        auto* d = G::GetWindowDrawList();
        rect(at(p, left, row_cy - 2.f), len, 4.f, rail, 2.f, 0);
        if (x > 0.002f) {
            if (lift > 0.02f) {
                d->AddRectFilled(at(p, left, row_cy - 3.5f), at(p, left + len * x, row_cy + 3.5f),
                                 with_alpha(accent, 0.16f * lift), px(3.5f));
            }
            rect(at(p, left, row_cy - 2.f), len * x, 4.f, accent, 2.f, 0);
        }
        const ImVec2 thumb = at(p, xp, row_cy);
        if (lift > 0.02f) {
            d->AddCircleFilled(thumb, (9.5f + 2.5f * lift) * dpi(), with_alpha(accent, 0.22f * lift), 24);
        }
        dot(thumb, 6.8f + 1.1f * lift, fg);

        char n[16];
        std::snprintf(n, sizeof n, "%d%%", int(std::lround(v * 100)));
        const float bw = std::max(38.f, textw(n, 13) + 14.f);
        const float bx = std::clamp(xp - bw * 0.5f, lw, std::max(lw, w - bw));
        const float pop = mokufu::reduced_motion() ? float(hot) : mokufu::ease::out_back(lift);
        const ImVec2 bp = at(p, bx, 2.f - 3.5f * pop);
        if (pop > 0.01f) {
            rect(bp, bw, 22.f, blend(card, soft, unit(pop)), 6.f, with_alpha(border_hi, unit(pop) * 0.8f));
            const ImVec2 tri_c = at(p, std::clamp(xp, bx + 7.f, bx + bw - 7.f), 24.f - 3.5f * pop);
            d->AddTriangleFilled({tri_c.x - px(4), tri_c.y - px(0.5f)},
                                 {tri_c.x + px(4), tri_c.y - px(0.5f)},
                                 {tri_c.x, tri_c.y + px(3.5f)}, color(blend(card, soft, unit(pop))));
        }
        text_center(bp, bw, 22.f, n, 13, blend(mute, fg, 0.55f + 0.45f * unit(pop)));
        G::EndDisabled();
        G::PopID();
    }

    void drawer(Backend& b, std::mutex& m, const Frame& f, const Options& o, const Module& mod) {
        auto p = pos();
        float w = width();
        auto& open = drawers[mod.id];
        constexpr float H = 46.f;
        const bool go = hit("##advanced", p, w, H);
        const bool hot = hover();
        if (go) { open = !open; confirm_remove.clear(); }
        const float t = unit(spring("##advanced", 1, open ? 1.f : 0.f, 240, 23));
        const float hv = unit(spring("##advanced", 2, hot ? 1.f : 0.f, 340, 26));
        rect(p, w, H, blend(card, card_hover, hv), 10, blend(border, border_hi, hv * 0.7f));
        const ImVec2 c = at(p, 22, H * 0.5f);
        const float co = std::cos(t * 1.5708f), si = std::sin(t * 1.5708f);
        auto pt = [&](float x, float y) { return at(c, x * co - y * si, x * si + y * co); };
        line(pt(-2, -4.5f), pt(2.5f, 0), blend(mute, fg, hv), 1.5f);
        line(pt(2.5f, 0), pt(-2, 4.5f), blend(mute, fg, hv), 1.5f);
        const auto route_count = mod.routes.size() + mod.face_input.has_value();
        text_mid(p, H, 40.f, "高级详情 · 路由与清单管理（" + std::to_string(route_count) + " 项）", 14, fg, w - 54.f);
        finish(p, H);
        if (t < 0.002f) return;

        const float ht = std::clamp(206.f + 32.f * route_count + 20.f * mod.avatar_ids.size(), 215.f, 400.f);
        G::PushStyleVar(ImGuiStyleVar_WindowPadding, wh(18, 14));
        G::PushStyleColor(ImGuiCol_ChildBg, panel);
        G::BeginChild("mapping", wh(w, std::max(1.f, ht * t)), ImGuiChildFlags_AlwaysUseWindowPadding);
        G::PopStyleColor();
        G::PopStyleVar();
        G::PushStyleVar(ImGuiStyleVar_Alpha, G::GetStyle().Alpha * t);
        paragraph("插件 ID：" + mod.id + "    版本：" + (mod.version.empty() ? "未声明" : mod.version), fg, 14);
        paragraph("清单：" + pathstr(mod.path), mute, 13);
        S ids;
        for (const auto& id : mod.avatar_ids) ids += (ids.empty() ? "" : "、") + id;
        paragraph("适用头像：" + (ids.empty() ? "全部头像" : ids), mute, 13);
        if (mod.pending_validation) paragraph("此清单标记了待核对的映射。", amber, 13);
        gap(4);
        if (G::Button("更新清单…")) update_plugin(b, m, o, mod);
        G::SameLine();
        if (confirm_remove == mod.id) {
            G::PushStyleColor(ImGuiCol_Text, red);
            if (G::Button("确认移除")) remove_plugin(b, m, o, mod);
            G::PopStyleColor();
            G::SameLine();
            if (G::Button("取消")) confirm_remove.clear();
        } else if (G::Button("移除插件")) {
            confirm_remove = mod.id;
        }
        gap(6);
        if (route_count && G::BeginTable("routes", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH)) {
            G::TableSetupColumn("来源", ImGuiTableColumnFlags_WidthStretch, 0.34f);
            G::TableSetupColumn("目标", ImGuiTableColumnFlags_WidthStretch, 0.46f);
            G::TableSetupColumn("路由", ImGuiTableColumnFlags_WidthStretch, 0.20f);
            G::TableHeadersRow();
            if (const auto& input = mod.face_input) {
                G::TableNextRow();
                G::TableNextColumn();
                const auto endpoint = "127.0.0.1:" + std::to_string(input->listen_port);
                G::TextUnformatted(endpoint.c_str());
                G::TableNextColumn();
                G::TextUnformatted(face_address.data(), face_address.data() + face_address.size());
                G::TableNextColumn();
                const auto kind = "Blob · P" + std::to_string(input->priority);
                G::TextUnformatted(kind.c_str());
                tips.offer("输入超时 " + std::to_string(input->timeout.count()) + " ms");
            }
            for (auto& r : mod.routes) {
                G::TableNextRow();
                G::TableNextColumn();
                G::TextUnformatted(r.state.c_str());
                tips.offer(r.state);
                G::TableNextColumn();
                G::TextUnformatted(r.target.c_str());
                tips.offer(r.target);
                G::TableNextColumn();
                auto k = r.kind == RouteKind::face ? "Face · P" + std::to_string(r.priority) : S("OSC");
                G::TextUnformatted(k.c_str());
            }
            G::EndTable();
        } else if (!route_count) {
            paragraph("清单未声明路由。", mute, 13);
        }
        auto claimed = mod.face_input ? mod.face_input->channels : FaceChannelMask{};
        for (const auto& r : mod.routes)
            if (r.kind == RouteKind::face) {
                auto i = FaceMux::key_index(r.target);
                if (i < claimed.size()) claimed[i] = true;
            }
        const auto count = claimed.count();
        if (count) {
            gap(6);
            paragraph("Face 通道声明  " + std::to_string(count) + " / " + std::to_string(face_channel_count), fg, 14);
            auto q = pos();
            float pitch = width() / 34.f;
            for (size_t i = 0; i < claimed.size(); i++)
                rect(at(q, (i % 34) * pitch, float(i / 34) * 7.f), std::max(1.f, pitch - 2.f), 4.f,
                     claimed[i] ? accent : rail, 1.f, 0);
            finish(q, 21);
            paragraph("高优先级的有效声明优先；同优先级按插件 ID 排序。", faint, 12);
        }
        G::PopStyleVar();
        G::EndChild();
    }

    void detail(Backend& b, std::mutex& m, const Frame& f, const Options& o, const Module& mod) {
        G::PushID(mod.id.c_str());
        float w = width();
        {
            Block a(entered, 0);
            auto p = pos();
            constexpr float BH = 26.f;
            if (hit("##back", p, 86.f, BH)) page = Page::overview;
            const float bhv = unit(spring("##back", 0, hover() ? 1.f : 0.f, 340, 26));
            icon(Icon::back, at(p, 6.f - 2.f * bhv, BH * 0.5f), blend(mute, fg, bhv));
            text_mid(p, BH, 18.f, "返回概览", 13, blend(mute, fg, bhv), 68.f);
            finish(p, BH + 4.f);

            p = pos();
            constexpr float HH = 36.f; // single shared optical band for title, badge, label & toggle!
            S name = label(mod), st = modstate(f, mod);
            const float tw = textw(name, 26);
            const float bw = textw(st, 12) + 18.f;
            const bool badge = tw + bw + 132.f < w;
            const float max_title = w - 52.f;
            text_mid(p, HH, 0.f, name, 26, fg, std::min(max_title, badge ? tw + 4.f : max_title));
            if (badge) {
                const ImVec2 bpos = at(p, tw + 14.f, (HH - 24.f) * 0.5f);
                rect(bpos, bw, 24.f, soft, 6.f, border);
                text_center(bpos, bw, 24.f, st, 12, mod.enabled ? accent : mute);
            }
            const bool wide = w - tw - (badge ? bw + 24.f : 0.f) > 145.f;
            if (wide) text_mid(p, HH, w - 110.f, "启用插件", 14, mute, 64.f);
            // Toggle height=26 centered in HH=36 -> y = (36 - 26) / 2 = 5.0
            if (toggle("##detail-toggle", mod.enabled, at(p, w - 38.f, 5.f))) enable(b, m, f, mod);
            tips.offer(st);
            finish(p, HH + 4.f);
            if (!badge) paragraph(st, mod.enabled ? accent : mute, 13);
            paragraph(mod.description.empty() ? "查看此插件的控件、路由与适用头像。" : mod.description, mute, 14);
        }
        gap(20);
        std::set<S> existing;
        std::vector<S> keys;
        for (auto& r : mod.routes) {
            auto i = f.states.find(r.state);
            bool numeric = i == f.states.end() || !std::holds_alternative<S>(i->second);
            if (numeric && !r.state.starts_with("osc:") && existing.insert(r.state).second) keys.push_back(r.state);
        }
        if (!keys.empty()) {
            {
                Block a(entered, 1);
                auto p = pos();
                const float ht = 68.f + 56.f * keys.size();
                rect(p, w, ht);
                text_mid(at(p, 0, 14.f), 28.f, 22.f, "快捷调节", 17, fg, w - 44.f);
                for (size_t i = 0; i < keys.size(); ++i)
                    knob(b, m, f, mod, keys[i], at(p, 22.f, 50.f + 56.f * i), w - 44.f);
                finish(p, ht);
            }
            gap(18);
        }
        {
            Block a(entered, 2);
            drawer(b, m, f, o, mod);
        }
        G::PopID();
    }

    void avatar(Backend& b, std::mutex& m, const Frame& f) {
        float w = width();
        {
            Block a(entered, 0);
            auto p = pos();
            constexpr float HH = 36.f;
            text_mid(p, HH, 0.f, "我的头像", 26, fg, w - 120.f);
            G::BeginDisabled(f.querying || port < 0 || port > 65535);
            bool go = action("##rediscover", "重新发现", at(p, w - 110.f, 1.f), 110.f, Icon::refresh, discover_time, f.querying);
            G::EndDisabled();
            if (go) query(b, m);
            finish(p, HH + 4.f);
            paragraph("查看当前头像，以及实际观测到的参数值。", mute, 14);
        }
        gap(18);
        {
            Block a(entered, 1);
            auto p = pos();
            constexpr float H = 88.f;
            const bool clickable = !f.avatar.empty();
            bool clicked = false;
            float hv = 0.f;
            if (clickable) {
                clicked = hit("##avatar-id", p, w, H);
                hv = unit(spring("##avatar-id", 0, hover() ? 1.f : 0.f, 340, 26));
            }
            rect(p, w, H, blend(card, card_hover, hv), 12, blend(border, border_hi, hv * 0.7f));
            icon(Icon::person, at(p, 32, H * 0.5f), blend(mute, accent_soft, hv * 0.5f), 0, 1.45f);
            S name = f.avatar.empty() ? "等待头像标识" : f.avatar;
            text_stack(p, H, 62.f, name, 16, fg, f.face(), 14, mute, 6.f, w - 84.f);
            if (clickable) {
                if (clicked) { G::SetClipboardText(f.avatar.c_str()); note("已复制头像 ID"); }
                tips.offer("点击复制：" + f.avatar);
            }
            finish(p, H);
        }
        gap(20);
        {
            Block a(entered, 2);
            paragraph("头像参数  " + std::to_string(f.params.size()), fg, 18);
            gap(4);
            search("param-search", "筛选参数路径或观测值…", param_filter, w, tips);
            gap(6);
            using Entry = decltype(f.params)::value_type;
            std::vector<const Entry*> rows;
            for (auto& kv : f.params)
                if (has(kv.first, param_filter) || (kv.second && has(val(*kv.second), param_filter)))
                    rows.push_back(&kv);
            if (rows.empty()) {
                gap(8);
                paragraph(f.params.empty() ? "尚未发现头像参数。可点击重新发现，或等待头像发出 OSC。" : "没有匹配的参数。", mute, 14);
            } else if (G::BeginTable("parameters", 3,
                                     ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH,
                                     {0, std::max(px(120), G::GetContentRegionAvail().y - px(4))})) {
                G::TableSetupScrollFreeze(0, 1);
                G::TableSetupColumn("参数", ImGuiTableColumnFlags_WidthStretch, 0.62f);
                G::TableSetupColumn("观测值", ImGuiTableColumnFlags_WidthStretch, 0.38f);
                G::TableSetupColumn("操作", ImGuiTableColumnFlags_WidthFixed, px(54));
                G::TableHeadersRow();
                ImGuiListClipper clip;
                clip.Begin(int(rows.size()));
                while (clip.Step()) {
                    for (int j = clip.DisplayStart; j < clip.DisplayEnd; j++) {
                        auto& [k, v] = *rows[j];
                        G::PushID(k.c_str());
                        G::TableNextRow();
                        G::TableNextColumn();
                        G::AlignTextToFramePadding();
                        SV n = k;
                        if (n.starts_with("/avatar/parameters/")) n.remove_prefix(19);
                        G::TextUnformatted(n.data(), n.data() + n.size());
                        tips.offer(k);
                        G::TableNextColumn();
                        G::AlignTextToFramePadding();
                        S s = v ? val(*v) : "未观测";
                        auto end = s.find_first_of("\r\n");
                        G::TextUnformatted(s.data(), s.data() + (end == s.npos ? s.size() : end));
                        tips.offer(s);
                        G::TableNextColumn();
                        if (G::SmallButton("复制")) { G::SetClipboardText(k.c_str()); note("已复制参数路径"); }
                        G::PopID();
                    }
                }
                G::EndTable();
            }
        }
    }

    void debug(Backend& b, std::mutex& m, const Frame& f, const Options& o) {
        {
            Block a(entered, 0);
            title("连接与调试");
            gap(4);
            paragraph("端点、接收服务与实时状态总线。", mute, 14);
        }
        gap(18);
        {
            Block a(entered, 1);
            paragraph("OSC 连接", fg, 18);
            gap(4);
            auto p = pos();
            float w = width();
            text_mid(p, 34.f, 0.f, "UDP 接收：" + std::to_string(f.listen) + "    目标：" + std::to_string(f.target),
                     14, fg, w - 120.f);
            if (action("##rebind", "重试绑定", at(p, w - 108.f, 0.f), 108.f, Icon::refresh))
                command(m, [&] {
                    b.retry_udp();
                    note(b.socket_error.empty() ? "UDP 已绑定，当前无需重试" : "已请求重试 UDP 绑定");
                });
            finish(p, 38.f);
            char bfr[192];
            std::snprintf(bfr, sizeof bfr, "接收 %.1f 包/秒 · 累计 %llu     发送 %.1f 包/秒 · 累计 %llu",
                          rx_rate, static_cast<unsigned long long>(f.received),
                          tx_rate, static_cast<unsigned long long>(f.sent));
            paragraph(bfr, mute, 14);
            paragraph(S("输出：") + (f.user_pause ? "手动暂停" : f.transport_pause ? "暂停，正在确认端点" : "未暂停") +
                          (f.user_pause && f.transport_pause ? " · 同时等待端点确认" : ""),
                      mute, 14);
            if (!f.udp.empty()) paragraph("UDP：" + f.udp, red, 14);
            paragraph("本地 OSCQuery：" + (f.http ? "127.0.0.1:" + std::to_string(f.http) : S("等待接收服务")), mute, 14);
            if (f.http) {
                const S base = "http://127.0.0.1:" + std::to_string(f.http);
                if (G::SmallButton("复制 /?MODULES")) { G::SetClipboardText((base + "/?MODULES").c_str()); note("已复制 /?MODULES 地址"); }
                G::SameLine();
                if (G::SmallButton("复制 /?AVATAR_STATE")) { G::SetClipboardText((base + "/?AVATAR_STATE").c_str()); note("已复制 /?AVATAR_STATE 地址"); }
            }
            if (!f.receiver.empty() && f.receiver != f.receiver_error) paragraph(f.receiver, mute, 13);
            if (!f.receiver_error.empty()) paragraph("接收服务：" + f.receiver_error, red, 14);
            gap(6);
            G::AlignTextToFramePadding();
            G::TextUnformatted("远端 HTTP");
            G::SameLine();
            G::SetNextItemWidth(px(84));
            G::InputInt("##port", &port, 0, 0);
            G::SameLine();
            G::BeginDisabled(f.querying || port < 0 || port > 65535);
            if (G::Button("查询 VRChat")) query(b, m);
            G::EndDisabled();
            paragraph(port < 0 || port > 65535 ? "端口范围为 0–65535。" : "0 表示自动发现，也可指定 VRChat 的 HTTP 端口。", faint, 12);
            paragraph((f.querying ? S("查询中：") : S("最近查询：")) + f.query, mute, 13);
            if (f.remote) paragraph("最近发现的远端 HTTP：" + std::to_string(f.remote), mute, 13);
            gap(10);
            paragraph("插件目录", fg, 17);
            paragraph(pathstr(o.modules), mute, 13);
            if (!f.catalog.empty()) paragraph(f.catalog, red, 13);
            for (const auto& i : f.issues) {
                const auto status = i.kind == ModuleIssueKind::face_input ? "面捕输入异常" :
                                    (i.retained ? "保留上个有效版本" : "未加载");
                paragraph(pathstr(i.path.filename()) + " · " + status + " · " + i.message,
                          amber, 13);
            }
        }
        gap(16);
        {
            Block a(entered, 2);
            paragraph("实时状态总线", fg, 18);
            gap(4);
            search("bus-search", "筛选状态、类型或值…", bus_filter, width(), tips);
            gap(6);
            using Entry = decltype(f.states)::value_type;
            std::vector<const Entry*> rows;
            for (auto& kv : f.states)
                if (has(kv.first, bus_filter) || has(type_name(kv.second), bus_filter) || has(val(kv.second), bus_filter))
                    rows.push_back(&kv);
            if (rows.empty()) {
                paragraph(f.states.empty() ? "尚未收到状态。" : "没有匹配的状态。", mute, 14);
            } else if (G::BeginTable("live-bus", 3,
                                     ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH,
                                     {0, std::max(px(140), G::GetContentRegionAvail().y - px(4))})) {
                G::TableSetupScrollFreeze(0, 1);
                G::TableSetupColumn("状态", ImGuiTableColumnFlags_WidthStretch, 0.57f);
                G::TableSetupColumn("类型", ImGuiTableColumnFlags_WidthFixed, px(62));
                G::TableSetupColumn("当前值", ImGuiTableColumnFlags_WidthStretch, 0.43f);
                G::TableHeadersRow();
                ImGuiListClipper clip;
                clip.Begin(int(rows.size()));
                while (clip.Step()) {
                    for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
                        auto& [k, v] = *rows[i];
                        G::TableNextRow();
                        G::TableNextColumn();
                        G::TextUnformatted(k.c_str());
                        tips.offer(k);
                        G::TableNextColumn();
                        G::TextUnformatted(type_name(v));
                        G::TableNextColumn();
                        S s = val(v);
                        auto e = s.find_first_of("\r\n");
                        auto ch = changed.find(k);
                        float t = ch != changed.end() ? phase(ch->second, 0.48f) : 1.f;
                        G::PushStyleColor(ImGuiCol_Text, blend(accent, fg, t));
                        G::TextUnformatted(s.data(), s.data() + (e == s.npos ? s.size() : e));
                        G::PopStyleColor();
                        tips.offer(s);
                    }
                }
                G::EndTable();
            }
        }
    }

    void draw_toast(ImVec2 p, float w, float h) {
        if (toast.empty()) return;
        const double age = G::GetTime() - toast_time;
        if (age > 2.4) { toast.clear(); return; }
        float t = phase(toast_time, 0.20f);
        if (age > 2.22 && !mokufu::reduced_motion()) {
            float out = step(toast_time + 2.22, 0.18f);
            t = 1.f - out * out * out; // fast ease-in exit
        }
        constexpr float TH = 36.f;
        const float tw = std::min(std::max(1.f, w - 16.f), textw(toast, 14) + 32.f);
        const ImVec2 q = at(p, std::max(8.f, w - tw - 20.f), h - TH - 18.f + 10.f * (1.f - t));
        auto* d = G::GetForegroundDrawList();
        const ImVec2 qmax = at(q, tw, TH);
        mokufu::draw_shadow(d, q, qmax, px(9), 1.8f * t);
        d->AddRectFilled(q, qmax, with_alpha(IM_COL32(28, 39, 52, 250), t), px(9));
        d->AddRect(q, qmax, with_alpha(border_hi, t * 0.9f), px(9), 0, std::max(1.f, dpi()));
        {
            Font ft(14);
            const ImVec2 tsz = G::CalcTextSize(toast.c_str());
            const ImVec2 tp{snap(q.x + (px(tw) - tsz.x) * 0.5f), snap(q.y + (px(TH) - tsz.y) * 0.5f)};
            d->PushClipRect(q, qmax, true);
            d->AddText(tp, with_alpha(fg, t), toast.c_str());
            d->PopClipRect();
        }
    }

    void draw(Backend& b, std::mutex& m, const Options& o) {
        if (first && !o.smoke) updates.check(true);
        updates.poll();
        tips.begin_frame();
        Frame f = Frame::read(b, m);
        if (first) port = o.query_port;
        update_rates(f);
        if (page == Page::module && std::ranges::find(f.modules, selected, &Module::id) == f.modules.end())
            page = Page::overview;

        Skin skin;
        auto* root = G::GetCurrentWindow();
        auto origin = G::GetWindowPos(), actual = G::GetWindowSize();
        auto savedMax = root->DC.CursorMaxPos, savedIdeal = root->DC.IdealMaxPos, savedCursor = root->DC.CursorPos;
        const float w = lu(actual.x), h = lu(actual.y);
        G::PushClipRect(origin, {origin.x + actual.x, origin.y + actual.y}, false);
        place(origin);
        G::BeginChild("##osc-surface", actual, 0, immobile | ImGuiWindowFlags_NoBackground);
        top(b, m, f, origin, w);
        const float sw = std::min(240.f, std::max(100.f, w * 0.37f));
        const float ch = std::max(1.f, h - 46.f);
        const ImVec2 body = at(origin, 0, 46);
        sidebar(b, m, f, body, sw, ch);
        const ImVec2 work = at(body, sw, 0);
        place(work);
        const float ww = w - sw;
        const float edge = std::clamp((ww - 190.f) * 0.5f, 8.f, 40.f);
        const float inset = std::max(edge, (ww - 820.f) * 0.5f);
        G::PushStyleVar(ImGuiStyleVar_WindowPadding, wh(inset, 32));
        G::BeginChild("workspace", wh(std::max(1.f, ww), ch), ImGuiChildFlags_AlwaysUseWindowPadding);
        G::PopStyleVar();

        const S key = page == Page::module ? "module/" + selected
                    : page == Page::overview ? "overview"
                    : page == Page::avatar ? "avatar" : "debug";
        if (key != shown) {
            entered = first ? -10 : G::GetTime();
            shown = key;
            G::SetScrollY(0);
        }
        if (!error.empty()) {
            paragraph("操作未完成：" + error, red, 14);
            if (G::SmallButton("关闭提示")) error.clear();
            gap(6);
        }
        if (page == Page::overview) {
            overview(b, m, f, o);
        } else if (page == Page::module) {
            auto it = std::ranges::find(f.modules, selected, &Module::id);
            if (it != f.modules.end()) detail(b, m, f, o, *it);
        } else if (page == Page::avatar) {
            avatar(b, m, f);
        } else {
            const double now = G::GetTime();
            for (const auto& [k, v] : f.states) {
                auto i = prior.find(k);
                if (!prior.empty() && (i == prior.end() || i->second != v)) changed[k] = now;
            }
            std::erase_if(changed, [&](const auto& kv) { return now - kv.second > 0.5 || !f.states.contains(kv.first); });
            debug(b, m, f, o);
            prior = std::move(f.states);
        }
        if (page != Page::debug) { prior.clear(); changed.clear(); }
        first = false;
        G::EndChild();
        line(work, at(work, 0, ch));
        G::EndChild();

        root->DC.CursorMaxPos = savedMax;
        root->DC.IdealMaxPos = savedIdeal;
        root->DC.CursorPos = savedCursor;
        G::PopClipRect();

        draw_toast(origin, w, h);
        tips.draw(origin, actual);
    }
};

HostUi::HostUi() : impl_(std::make_unique<Impl>()) {}
HostUi::~HostUi() = default;
bool HostUi::draw(host::Backend& b, std::mutex& m, const host::Options& o) {
    impl_->draw(b, m, o);
    return impl_->updates.phase() == host::UpdatePhase::verified && impl_->updates.launch();
}
