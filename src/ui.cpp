#include <mokufu/glass.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ui.hpp"
#include "backdrop.hpp"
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
constexpr ImU32 fg          = IM_COL32(24, 47, 48, 255);
constexpr ImU32 mute        = IM_COL32(54, 77, 77, 255);
constexpr ImU32 faint       = IM_COL32(68, 89, 89, 255);
constexpr ImU32 accent      = IM_COL32(24, 100, 99, 255);
constexpr ImU32 accent_soft = IM_COL32(30, 87, 85, 255);
constexpr ImU32 border      = IM_COL32(166, 186, 184, 255);
constexpr ImU32 border_hi   = IM_COL32(94, 133, 130, 255);
constexpr ImU32 card        = IM_COL32(239, 244, 242, 255);
constexpr ImU32 card_hover  = IM_COL32(227, 238, 235, 255);
constexpr ImU32 panel       = IM_COL32(225, 234, 231, 255);
constexpr ImU32 bar         = IM_COL32(25, 56, 61, 255);
constexpr ImU32 soft        = IM_COL32(222, 232, 229, 255);
constexpr ImU32 sel         = IM_COL32(200, 223, 217, 255);
constexpr ImU32 rail        = IM_COL32(110, 132, 131, 255);
constexpr ImU32 amber       = IM_COL32(144, 92, 31, 255);
constexpr ImU32 red         = IM_COL32(158, 59, 54, 255);
constexpr ImU32 transparent = IM_COL32(0, 0, 0, 0);

constexpr ImU32 glass_text = IM_COL32(239,248,255,255);
constexpr ImU32 glass_secondary = IM_COL32(193, 220, 223, 255);
constexpr ImU32 glass_accent = IM_COL32(153, 232, 243, 255);
constexpr ImU32 glass_error = IM_COL32(255, 182, 173, 255);
constexpr ImU32 shell_rule = IM_COL32(74, 109, 111, 255);
constexpr ImU32 shell_hover = IM_COL32(47, 83, 86, 255);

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
    if (fill) {
        const bool material = fill == card || fill == panel || fill == bar || fill == soft
                           || (edge != 0 && r >= 7.f && h >= 30.f);
        const bool frosted = material && (native_backdrop_active() || mokufu::draw_backdrop(d, p, at(p, w, h), px(r), color(IM_COL32_WHITE)));
        d->AddRectFilled(p, at(p, w, h), color(frosted ? with_alpha(fill, .96f) : fill), px(r));
    }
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
    G::PushStyleColor(ImGuiCol_Text, glass_text);
    G::TextUnformatted(s.data(), s.data() + s.size());
    G::PopStyleColor();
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
S keylabel(const Route& r) {
    if (!r.label.empty()) return r.label;
    const SV t = r.target;
    if (t.starts_with("/avatar/parameters/")) return S(t.substr(19));
    if (!t.empty()) return S(t);
    const auto& k = r.state;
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
        if (!G::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !(G::GetIO().NavVisible && G::IsItemFocused())) return;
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
        const bool frost = mokufu::draw_backdrop(d, pmin, pmax, r, with_alpha(IM_COL32_WHITE, t));
        d->AddRectFilled(pmin, pmax, with_alpha(card, t * (frost ? .75f : 1.f)), r);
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
    // Visible local OSC controls in the selected module, including unknown values.
    std::map<size_t, ControlState> controls;
    std::set<S> applies;
    S avatar, query, catalog, udp, receiver_error, receiver;
    bool suspended{}, user_pause{}, transport_pause{}, querying{}, connected{};
    int listen{}, target{}, http{}, remote{};
    uint64_t sent{}, received{}, revision{};

    static Frame read(Backend& b, std::mutex& mutex, SV detail_id) {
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
        f.querying = b.manual_query_pending();
        f.connected = b.connected();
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
            for (size_t i = 0; i < mod.routes.size(); ++i) {
                const auto& r = mod.routes[i];
                if (r.kind == RouteKind::osc) add(r.target, false);
                if (r.state.starts_with("osc:")) add(r.state.substr(4), false);
                else if (mod.id == detail_id && r.kind == RouteKind::osc && b.runtime.control_visible(mod, r))
                    f.controls.emplace(i, b.runtime.control_state(r));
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
        set(ImGuiCol_HeaderHovered, card_hover);
        set(ImGuiCol_HeaderActive, sel);
        set(ImGuiCol_CheckMark, accent);
        set(ImGuiCol_SliderGrab, accent);
        set(ImGuiCol_SliderGrabActive, accent_soft);
        set(ImGuiCol_TextSelectedBg, sel);
        set(ImGuiCol_TableRowBgAlt, IM_COL32(90, 128, 123, 16));
        set(ImGuiCol_TableHeaderBg, transparent);
        set(ImGuiCol_TableBorderLight, border);
        set(ImGuiCol_NavCursor, IM_COL32(53, 154, 149, 255));
        // Neutral full-length track and proportional thumb; sliders keep the violet value fill.
        set(ImGuiCol_ScrollbarBg, IM_COL32(65, 95, 96, 80));
        set(ImGuiCol_ScrollbarGrab, IM_COL32(115, 147, 145, 235));
        set(ImGuiCol_ScrollbarGrabHovered, IM_COL32(139, 172, 167, 255));
        set(ImGuiCol_ScrollbarGrabActive, IM_COL32(165, 196, 187, 255));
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

struct GlassControls {
    GlassControls() {
        G::PushStyleColor(ImGuiCol_Text, glass_text);
        G::PushStyleColor(ImGuiCol_Button, transparent);
        G::PushStyleColor(ImGuiCol_ButtonHovered, shell_hover);
        G::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(49,91,93,255));
        G::PushStyleColor(ImGuiCol_Header, IM_COL32(29,63,68,255));
        G::PushStyleColor(ImGuiCol_HeaderHovered, shell_hover);
        G::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(49,91,93,255));
        G::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(32,69,74,255));
        G::PushStyleColor(ImGuiCol_FrameBgHovered, shell_hover);
        G::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(49,91,93,255));
        G::PushStyleColor(ImGuiCol_CheckMark, glass_accent);
        G::PushStyleColor(ImGuiCol_TableHeaderBg, transparent);
        G::PushStyleColor(ImGuiCol_TableBorderLight, shell_rule);
        G::PushStyleColor(ImGuiCol_TableBorderStrong, shell_rule);
        G::PushStyleColor(ImGuiCol_Border, shell_rule);
    }
    ~GlassControls() { G::PopStyleColor(15); }
};

bool action(const char* id, const S& name, ImVec2 p, float w, Icon ico, double time = -10, bool spinning = false, bool primary = false) {
    const bool clicked = hit(id, p, w, 34);
    const bool hot = hover(), down = G::IsItemActive();
    const ImU32 fill = primary ? (down ? accent_soft : accent) : down ? IM_COL32(49,91,93,255) : hot ? shell_hover : transparent;
    rect(p, w, 34, fill, 7, primary ? accent_soft : hot ? shell_rule : 0);
    const float start = std::max(6.f, (w - (name.empty() ? 14.f : 22.f + textw(name, 14))) * .5f);
    const ImU32 ink = primary ? glass_text : glass_secondary;
    icon(ico, at(p, start + 7.f, 17), ink, rotation(time, spinning), .92f);
    if (!name.empty()) text_mid(p, 34, start + 22.f, name, 14, ink, w - start - 24.f);
    return clicked;
}

bool toggle(const char* id, bool on, ImVec2 p) {
    const bool clicked = hit(id, p, 38, 26);
    const float t = mokufu::reduced_motion() ? float(on) : unit(spring(id, 0, on ? 1.f : 0.f, 420, 38));
    auto* d = G::GetWindowDrawList();
    d->AddRectFilled(at(p, 0, 3), at(p, 38, 23), color(blend(rail, accent, t)), px(10));
    d->AddRect(at(p, 0, 3), at(p, 38, 23), color(hover() ? glass_accent : border_hi), px(10), 0, std::max(1.f,dpi()));
    dot(at(p, 10.f + 18.f * t, 13), 6.7f, IM_COL32_WHITE);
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
    rect(p, w, 34, bar, 8, shell_rule);
    const auto input_pos = at(p, 30, 1);
    const float input_width = px(std::max(8.f, w - 58));
    place(input_pos);
    G::SetNextItemWidth(input_width);
    Font ft(14);
    const float vpad = std::max(0.f, (px(32) - G::GetTextLineHeight()) * 0.5f);
    G::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(1), std::floor(vpad)));
    for (auto c : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive})
        G::PushStyleColor(c, transparent);
    G::PushStyleColor(ImGuiCol_Text, glass_text);
    G::PushStyleColor(ImGuiCol_TextDisabled, glass_secondary);
    G::PushStyleColor(ImGuiCol_TextSelectedBg, IM_COL32(45, 106, 116, 255));
    G::PushStyleColor(ImGuiCol_InputTextCursor, glass_accent);
    G::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    auto& ctx = *G::GetCurrentContext();
    const ImGuiID input_id = G::GetID("##input");
    const ImRect bounds(p, at(p, w, 34));
    const ImRect input_bounds(input_pos, {input_pos.x + input_width, input_pos.y + G::GetFrameHeight()});
    const ImRect clear_bounds(at(p, w - 28, 2), at(p, w - 2, 32));
    const bool padding_hovered = !input_bounds.Contains(ctx.IO.MousePos) &&
        (s.empty() || !clear_bounds.Contains(ctx.IO.MousePos)) &&
        G::ItemHoverable(bounds, input_id, ctx.CurrentItemFlags);
    const bool padding_clicked = padding_hovered &&
        G::IsMouseClicked(ImGuiMouseButton_Left, ImGuiInputFlags_None, input_id);
    const ImGuiID previous_reactivate = ctx.InputTextReactivateId;
    // Focus in this frame without forwarding a padding click as a caret click.
    if (padding_clicked) ctx.InputTextReactivateId = input_id;
    G::InputTextWithHint("##input", hint, s.data(), s.capacity() + 1,
                         ImGuiInputTextFlags_CallbackResize, resize_input, &s);
    ctx.InputTextReactivateId = previous_reactivate;
    const bool focus = G::IsItemActive();
    if (padding_clicked && focus) ctx.InputTextState.SelectedAllMouseLock = true;
    const bool hovered = padding_hovered || G::IsItemHovered();
    G::PopStyleColor(7);
    G::PopStyleVar(2);

    const float h = unit(spring("##input", 1, focus ? 1.f : hovered ? 0.35f : 0.f, 340, 26));
    const ImU32 mag_col = blend(glass_secondary, glass_accent, focus ? 1.f : h * 0.6f);
    d->AddCircle(at(p, 14, 16), 4.8f * dpi(), color(mag_col), 20, 1.45f * dpi());
    line(at(p, 17.5f, 19.5f), at(p, 21.5f, 23.5f), mag_col, 1.45f);
    if (h > 0.01f) {
        if (focus) {
            d->AddRect(at(p, -1.5f, -1.5f), at(p, w + 1.5f, 35.5f), with_alpha(glass_accent, h * 0.22f),
                       px(9.5f), 0, 2.f * dpi());
        }
        d->AddRect(p, at(p, w, 34), blend(shell_rule, glass_accent, h), px(8), 0, std::max(1.f, dpi()));
    }
    const float clear_vis = unit(spring("##clear_vis", 0, s.empty() ? 0.f : 1.f, 380, 26));
    if (!s.empty()) {
        if (hit("##clear", at(p, w - 28, 2), 26, 30)) s.clear();
        const float ch = unit(spring("##clear", 1, hover() ? 1.f : 0.f, 360, 26));
        const float cs = 3.2f * (0.7f + 0.3f * clear_vis + 0.1f * ch);
        const ImVec2 cc = at(p, w - 15, 17);
        const ImU32 cl = blend(glass_secondary, glass_text, ch);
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
    struct {
        ImGuiID id{};
        ImRect bounds, anchor, clip;
        std::vector<std::pair<ImVec2, S>> labels;
        float opacity{}, from{};
        double started{};
        int frame{};
        bool open{}, instant{}, drawn{}, exit_visible{};
    } select_motion;
    static constexpr ImU32 select_popup_bg = IM_COL32(24, 52, 57, 255);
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
    bool publish(Backend& b, std::mutex& m, const Frame& f, const Module& mod, size_t index, Value v) {
        if (const auto* slider = std::get_if<float>(&v); slider && !std::isfinite(*slider)) return false;
        return command(m, [&] {
            auto& x = live(b, f, mod);
            const auto& r = x.routes.at(index);
            if (!x.enabled || f.avatar != b.avatar || !b.runtime.applies_to_avatar(x) || r.state.starts_with("osc:") ||
                (r.kind == RouteKind::osc && !b.runtime.control_visible(x, r)))
                throw std::runtime_error("此控件当前不可写。");
            if (!b.runtime.publish(r.state, std::move(v)))
                throw std::runtime_error("输出已暂停。");
        });
    }
    void query(Backend& b, std::mutex& m) {
        if (command(m, [&] { b.query_endpoint(port); })) discover_time = G::GetTime();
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
            if (!command(m, [&] {
                res.path = std::filesystem::absolute(res.path).lexically_normal();
                b.runtime.reload();
                reload_time = G::GetTime();
                const auto& issues = b.runtime.issues();
                if (auto issue = std::ranges::find(issues, res.path, &ModuleIssue::path); issue != issues.end())
                    throw std::runtime_error(issue->message);
                const auto& modules = b.runtime.modules();
                const auto loaded = std::ranges::find(modules, res.id, &Module::id);
                if (loaded == modules.end() || loaded->path != res.path)
                    throw std::runtime_error("请重新扫描，或在连接与调试中查看原因。");
            })) {
                error = "清单已保存，但插件未加载。" + error;
                return;
            }
            if (!has(res.name, module_filter) && !has(res.id, module_filter)) module_filter.clear();
            selected = res.id;
            // The overview is already rendering; detail reads a fresh snapshot next frame.
            page = Page::module;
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
        line(at(p, 0, H - 1), at(p, w, H - 1), shell_rule);
        icon(Icon::link, at(p, 24, H * 0.5f), glass_text, 0, 1.08f);

        auto [st, c] = status(f);
        const float rw = 34.f;
        const float pause_w = w < 520 ? 40.f : 108.f;
        const float sw = std::min(textw(st, 14) + 28.f, std::max(24.f, w * 0.3f));
        const float refresh_x = w - rw - 14.f;
        const float pause_x = refresh_x - pause_w - 14.f;
        const float status_x = pause_x - sw - 16.f;

        text_mid(p, H, 46.f, "MFO", 16, glass_text, status_x - 56.f);

        if (hit("##connection", at(p, status_x, 6), sw, 34)) page = Page::debug;
        if (hover()) rect(at(p, status_x, 6), sw, 34, shell_hover, 7, 0);
        const ImU32 signal = c == accent ? glass_accent : c == amber ? IM_COL32(249,203,135,255) : c == red ? glass_error : glass_secondary;
        dot(at(p, status_x + 11.f, H * .5f), 3.f, signal);
        text_mid(p, H, status_x + 21.f, st, 14, glass_text, sw - 24.f);
        tips.offer("UDP " + std::to_string(f.listen) + " → " + std::to_string(f.target) + "\n" + f.query);

        line(at(p, pause_x - 8, 14), at(p, pause_x - 8, 32), shell_rule);
        if (pause_w > 50.f) text_mid(p, H, pause_x, "暂停输出", 14, glass_text, 62.f);
        // Toggle center is +13 -> at y=10, toggle center = 23 == H/2!
        if (toggle("##output-pause", f.user_pause, at(p, pause_x + pause_w - 38.f, 10.f))) pause(b, m, f);
        tips.offer(f.user_pause ? "取消手动暂停；仍须通过端点安全确认。" : "暂停插件输出，保留接收与端点发现。");

        line(at(p, refresh_x - 7, 14), at(p, refresh_x - 7, 32), shell_rule);
        G::BeginDisabled(f.querying || port < 0 || port > 65535);
        bool go = hit("##refresh", at(p, refresh_x, 6), rw, 34);
        float rh = unit(spring("##refresh", 0, hover() ? 1.f : 0.f, 340, 26));
        if (rh > 0.01f) rect(at(p, refresh_x, 6), rw, 34, with_alpha(shell_hover, rh), 7, 0);
        icon(Icon::refresh, at(p, refresh_x + rw * 0.5f, H * 0.5f), glass_text,
             rotation(discover_time, f.querying));
        tips.offer("重新发现 VRChat 端点");
        G::EndDisabled();
        if (go) query(b, m);
    }

    void navigation(const Frame& f, ImVec2 p, float w) {
        constexpr float H = 52.f;
        line(at(p, 0, H - 1), at(p, w, H - 1), shell_rule);
        constexpr std::array pages = {Page::overview, Page::avatar, Page::debug};
        constexpr const char* names[] = {"概览", "我的头像", "连接与调试"};
        constexpr Icon icons[] = {Icon::home, Icon::person, Icon::link};
        const float tw = std::min(164.f, (w - 34.f) / 3.f);
        for (int i = 0; i != 3; ++i) {
            G::PushID(i);
            const auto q = at(p, 12.f + i * (tw + 5.f), 5.f);
            if (hit("##page", q, tw, 38)) page = pages[i];
            const bool active = page == pages[i] || (i == 0 && page == Page::module);
            const bool has_fill = hover();
            if (has_fill) rect(q, tw, 38, shell_hover, 6, 0);
            if (active) rect(at(q, 8, 43), tw - 16.f, 2, glass_accent, 1, 0);
            icon(icons[i], at(q, 17, 19), active ? glass_accent : glass_secondary);
            text_mid(q, 38, 34, names[i], 15, active ? glass_text : glass_secondary, tw - 42.f);
            if (i == 0 && updates.phase() == UpdatePhase::available) dot(at(q, tw - 9.f, 9), 3, accent);
            if (i == 2 && (!f.issues.empty() || !f.catalog.empty() || !f.udp.empty() || !f.receiver_error.empty()))
                dot(at(q, tw - 9.f, 9), 3, amber);
            G::PopID();
        }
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

    void identity_rail(const Frame& f) {
        const float w = width();
        const auto p = pos();
        constexpr float h = 68.f;
        if (hit("##identity", p, w, h)) page = Page::avatar;
        const auto fill = hover() ? shell_hover : IM_COL32(29,63,68,255);
        rect(p, w, h, fill, 10, shell_rule);
        icon(Icon::person, at(p, 22.f, h * .5f), glass_accent);
        const auto name = f.avatar.empty() ? S("尚未识别头像") : f.avatar;
        text_stack(p, h, 44.f, name, 15, glass_text,
                   "头像参数 · " + f.face(), 13, glass_secondary, 4.f, w - 54.f);
        tips.offer(name);
        finish(p, h);
        gap(8);
        const auto q = pos();
        if (action("##connection-card", "查看连接详情", q, std::min(w, 140.f), Icon::link))
            page = Page::debug;
        finish(q, 34.f);
    }

    void overview(Backend& b, std::mutex& m, const Frame& f, const Options& o, bool stacked) {
        {
            Block a(entered, 2);
            float w = width();
            auto p = pos();
            bool narrow = w < 570.f;
            text_mid(p, 34.f, 34.f, "插件  " + std::to_string(f.modules.size()), 23, glass_text, narrow ? w - 34.f : w - 392.f);
            icon(Icon::plugin, at(p, 13, 17), glass_text, 0, 1.20f);
            float x = narrow ? 0.f : w - 350.f;
            const bool wrap = w < 350.f;
            float y = narrow ? 40.f : 0.f;
            if (action("##import", "导入插件", at(p, x, y), 102.f, Icon::plus, -10, false, true)) import_plugin(b, m, o);
            tips.offer("校验并导入外部 .json 插件清单");
            if (action("##rescan", "重新扫描", at(p, x + 110.f, y), 106.f, Icon::refresh, reload_time)) reload(b, m);
            if (action("##folder", "打开插件目录", at(p, wrap ? x : x + 224.f, wrap ? y + 40.f : y), 126.f, Icon::folder)) open_folder(o);
            tips.offer(pathstr(o.modules));
            finish(p, y + (wrap ? 76.f : 36.f));
            gap(10);

            search("module-search", "搜索已加载插件", module_filter, std::min(w, 320.f), tips);
            gap(12);
            bool any = false;
            for (const auto& mod : f.modules) if (has(label(mod), module_filter) || has(mod.name, module_filter) || has(mod.id, module_filter)) any = true;
            if (!any) {
                auto q = pos();
                constexpr float EH = 96.f;
                rect(q, w, EH, IM_COL32(29,63,68,255), 8, shell_rule);
                icon(Icon::folder, at(q, 30, EH * 0.5f), glass_accent, 0, 1.15f);
                text_stack(q, EH, 56.f, module_filter.empty() ? "还没有插件" : "没有匹配的插件", 17, glass_text, module_filter.empty() ? "导入清单，或放入插件目录后重新扫描。" : "试试插件名称或 ID。", 14, glass_secondary, 6.f, w - 76.f);
                finish(q, EH);
            }
            for (const auto& mod : f.modules) {
                if (!has(label(mod), module_filter) && !has(mod.name, module_filter) && !has(mod.id, module_filter)) continue;
                G::PushID(mod.id.c_str());
                auto q = pos();
                constexpr float H = 64.f;
                const bool go = hit("##select", q, w - 62.f, H);
                const bool act = G::IsItemActive();
                const float hv = unit(spring("##select", 0, hover() ? 1.f : 0.f, 340, 26));
                const float pr = unit(spring("##select", 1, act ? 1.f : 0.f, 500, 28));
                if (go) { selected = mod.id; page = Page::module; }
                const ImVec2 cq = at(q, 0, pr * 1.0f);
                const auto row_tint=with_alpha(shell_hover,hv);
                rect(cq,w,H,row_tint,8,0);
                line(at(cq,0,H),at(cq,w,H),shell_rule);
                S name = label(mod);
                S desc = mod.description.empty() ? mod.id : mod.description;
                icon(Icon::plugin, at(cq, 25, H * .5f), glass_accent, 0, 1.05f);
                text_stack(cq,H,50,name,18,glass_text,desc,14,glass_secondary,5.f,w-118.f);
                tips.offer(desc + "\n" + applicability(f, mod));
                if (toggle("##enabled", mod.enabled, at(cq, w - 54.f, (H - 26.f) / 2.f))) enable(b, m, f, mod);
                tips.offer(modstate(f, mod));
                finish(q, H);
                gap(8);
                G::PopID();
            }
        }
        if (stacked) { gap(24); identity_rail(f); }
        gap(24);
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
            text_mid(p, 36.f, 0.f, "应用更新", 17, glass_text, w < 250.f ? w : w - bw - 8.f);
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
            paragraph(status, install ? glass_accent : glass_secondary, 14);
            if (phase == UpdatePhase::available)
                paragraph("校验通过后将关闭 MFO，打开安装程序。", glass_secondary, 13);
            if (phase == UpdatePhase::failed)
                paragraph(updates.error(), glass_error, 13);
        }
    }

    void knob(Backend& b, std::mutex& m, const Frame& f, const Module& mod, size_t index, ImVec2 p, float w) {
        const auto& route = mod.routes[index];
        const bool face = route.kind == RouteKind::face;
        const auto it = f.states.find(route.state);
        const auto* value = it == f.states.end() ? nullptr : &it->second;
        SV unavailable, delivery;
        if (!face) {
            const auto& state = f.controls.at(index);
            value = state.value ? &*state.value : nullptr;
            if (state.status == ControlStatus::queued) delivery = "待发送";
            else if (state.status == ControlStatus::sent) delivery = "已发送";
            if (state.status == ControlStatus::type_mismatch) unavailable = "类型不匹配";
            else if (state.status == ControlStatus::invalid_value)
                unavailable = route.control == ControlKind::select ? "未知选项" : "值超出范围";
            else unavailable = route.target.starts_with("/avatar/parameters/") ? "等待回报" : "未设置";
        }
        bool known = face || value;
        G::PushID(static_cast<int>(index));
        G::BeginDisabled(!mod.enabled || f.suspended || !f.applies.contains(mod.id));

        constexpr float row_cy = 34.f; // exact center line of label, track, and thumb
        const float lw = std::min(126.f, w * 0.28f);
        const float sw = std::max(16.f, w - lw);
        text_mid(at(p, 0, row_cy - 16.f), 32.f, 0.f, keylabel(route), 15, glass_text, lw - 10.f);
        if (value && !delivery.empty())
            text_mid(at(p, 0, row_cy + 9.f), 18.f, 0.f, delivery, 12, glass_secondary, lw - 10.f);

        float v = route.initial.value_or(0.f);
        if (value) {
            if (const auto* a = std::get_if<float>(value)) v = *a;
            else if (const auto* a = std::get_if<int32_t>(value)) v = float(*a);
            else if (const auto* a = std::get_if<bool>(value)) v = *a ? 1.f : 0.f;
        }
        v = std::isfinite(v) ? unit(v) : 0.f;

        if (route.toggle || route.control == ControlKind::toggle) {
            const bool on = v >= 0.5f;
            if (toggle("##toggle", on, at(p, lw + 8.f, row_cy - 13.f)))
                publish(b, m, f, mod, index, face ? Value(on ? 0.f : 1.f) : Value(!on));
            text_mid(at(p, lw + 56.f, row_cy - 16.f), 32.f, 0.f,
                     !known ? unavailable : on ? "开启" : "关闭", 14, glass_secondary, sw - 56.f);
            G::EndDisabled();
            G::PopID();
            return;
        }

        if (route.control == ControlKind::select) {
            GlassControls dark;
            const auto* current = value ? std::get_if<int32_t>(value) : nullptr;
            const auto selected = current ? std::ranges::find(route.options, *current, &ControlOption::value) : route.options.end();
            const float combo_height = lu(G::GetFrameHeight());
            place(at(p, lw, row_cy - combo_height * 0.5f));
            G::SetNextItemWidth(px(sw));
            constexpr ImU32 selected_bg = IM_COL32(43, 87, 92, 255);
            constexpr ImU32 hovered_bg = IM_COL32(55, 104, 108, 255);
            G::PushStyleColor(ImGuiCol_PopupBg, select_popup_bg);
            G::PushStyleColor(ImGuiCol_Header, selected_bg);
            G::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(62, 115, 118, 255));
            G::PushStyleVar(ImGuiStyleVar_WindowPadding, wh(8, 10));
            G::PushStyleVar(ImGuiStyleVar_ItemSpacing, wh(8, 10));
            const auto id = G::GetID("##select");
            const auto& context = *G::GetCurrentContext();
            const int frame = G::GetFrameCount();
            const bool reduced = mokufu::reduced_motion();
            const float dt = G::GetIO().DeltaTime;
            auto& motion = select_motion;
            const bool open = G::BeginCombo("##select", nullptr, ImGuiComboFlags_NoArrowButton);
            if (open && (motion.id != id || motion.frame < frame - 1)) {
                motion = {};
                motion.id = id;
            }
            if (motion.id == id) {
                if (!open && motion.frame < frame - 1) {
                    motion = {};
                } else {
                    if (motion.open != open) {
                        motion.open = open;
                        motion.from = motion.opacity;
                        motion.started = G::GetTime();
                        if (open) motion.instant = context.NavActivateId == id;
                        else if (G::IsKeyPressed(ImGuiKey_Escape, false) || G::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
                            motion.instant = true;
                    }
                    motion.frame = frame;
                    const float target = open ? 1.f : 0.f;
                    motion.opacity = reduced || motion.instant ? target :
                        ImLerp(motion.from, target, phase(motion.started, open ? .18f : .15f));
                }
            }
            if (open) {
                auto* popup = G::GetCurrentWindow();
                const bool can_hover = G::GetIO().MouseSource != ImGuiMouseSource_TouchScreen;
                if (!popup->Hidden) motion.labels.clear();
                G::PushID(static_cast<int>(id)); // The native combo window is shared by controls at this depth.
                for (const auto& option : route.options) {
                    const bool is_selected = current && option.value == *current;
                    G::PushID(option.value);
                    const S caption = option.label + "###option";
                    const auto option_id = G::GetID(caption.c_str());
                    const bool hovered = can_hover && context.HoveredIdPreviousFrame == option_id;
                    const float highlight = mokufu::anim().tween(mokufu::channel_key(option_id, 0), hovered,
                                                                dt, .09f, mokufu::ease::out_cubic);
                    const ImU32 idle = is_selected ? selected_bg : IM_COL32(55, 104, 108, 0);
                    G::PushStyleColor(ImGuiCol_HeaderHovered, !can_hover ? idle : reduced ? hovered_bg : blend(idle, hovered_bg, highlight));
                    const auto label_pos = G::GetCursorScreenPos();
                    if (G::Selectable(caption.c_str(), is_selected,
                                      can_hover && highlight > .01f ? ImGuiSelectableFlags_Highlight : ImGuiSelectableFlags_None)) {
                        if (context.NavActivateId == option_id) motion.instant = true;
                        publish(b, m, f, mod, index, option.value);
                    }
                    G::PopStyleColor();
                    if (!popup->Hidden && G::IsItemVisible())
                        motion.labels.emplace_back(label_pos, caption.substr(0, caption.find("##")));
                    if (is_selected) G::SetItemDefaultFocus();
                    G::PopID();
                }
                G::PopID();
                G::EndCombo();
                if (!popup->Hidden) {
                    motion.bounds = popup->Rect();
                    motion.clip = popup->InnerClipRect;
                    motion.drawn = true;
                    // Fade decorations and contents together, including the frame BeginCombo first opens.
                    if (motion.opacity < 1.f) {
                        for (auto& vertex : popup->DrawList->VtxBuffer) {
                            const auto alpha = vertex.col >> IM_COL32_A_SHIFT;
                            vertex.col = (vertex.col & ~IM_COL32_A_MASK) |
                                (static_cast<ImU32>(std::lround(alpha * motion.opacity)) << IM_COL32_A_SHIFT);
                        }
                    }
                }
            }
            const ImRect anchor(G::GetItemRectMin(), G::GetItemRectMax());
            if (motion.id == id && open) motion.anchor = anchor;
            if (motion.id == id)
                motion.exit_visible = !open && G::IsItemVisible() &&
                    anchor.Min.x == motion.anchor.Min.x && anchor.Min.y == motion.anchor.Min.y &&
                    anchor.Max.x == motion.anchor.Max.x && anchor.Max.y == motion.anchor.Max.y;
            if (G::IsItemVisible()) {
                auto* draw = G::GetWindowDrawList();
                const auto style = G::GetStyle().FramePadding;
                const float arrow_area = std::min(anchor.GetHeight(), anchor.GetWidth());
                const ImVec2 center(anchor.Max.x - arrow_area * .5f, anchor.GetCenter().y);
                const float amount = motion.id == id ? motion.opacity : 0.f;
                const float angle = amount * 3.14159265f;
                const float co = std::cos(angle), si = std::sin(angle);
                const float scale = dpi();
                const auto point = [&](float x, float y) {
                    return ImVec2(center.x + scale * (x * co - y * si), center.y + scale * (x * si + y * co));
                };
                const ImVec2 arrow[] = {point(-4.f, -2.f), point(0.f, 2.f), point(4.f, -2.f)};
                draw->AddPolyline(arrow, 3, color(glass_text), 0, 1.5f * scale);
                draw->PushClipRect(anchor.Min, ImVec2(anchor.Max.x - arrow_area, anchor.Max.y), true);
                const auto preview = selected != route.options.end() ? selected->label.c_str() :
                    (known ? "未知选项" : unavailable.data());
                draw->AddText(ImVec2(anchor.Min.x + style.x, anchor.Min.y + style.y), color(glass_text),
                              preview);
                draw->PopClipRect();

            }
            G::PopStyleVar(2);
            G::PopStyleColor(3);
            G::EndDisabled();
            G::PopID();
            return;
        }

        // The row-local hit area covers the outer glow and the value bubble.
        const ImVec2 sp = at(p, lw - 5.f, -3.f);
        const float item_width = px(sw) + 2.f * px(5.f);
        constexpr float grab_padding = 2.f; // SliderBehavior padding in screen pixels.
        const float grab_width = std::min(2.f * (px(13.f) - grab_padding), item_width - 2.f * grab_padding - 1.f);
        place(sp);
        G::SetNextItemWidth(item_width);
        G::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.f, std::max(0.f, (px(51.f) - G::GetTextLineHeight()) * 0.5f)));
        G::PushStyleVar(ImGuiStyleVar_GrabMinSize, grab_width);
        for (auto c : {ImGuiCol_FrameBg, ImGuiCol_FrameBgActive, ImGuiCol_FrameBgHovered,
                       ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive, ImGuiCol_Border})
            G::PushStyleColor(c, transparent);
        // Use an out-of-range UI value so choosing zero also commits an unknown slider.
        float input = known ? v : -1.f;
        if (G::SliderFloat("##slider", &input, 0, 1, "", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput) &&
            publish(b, m, f, mod, index, unit(input))) {
            v = unit(input);
            known = true;
        }
        const bool hot = G::IsItemHovered() || G::IsItemActive() || (G::GetIO().NavVisible && G::IsItemFocused());
        const float inset = grab_padding + grab_width * 0.5f;
        const float left = lu(G::GetItemRectMin().x + inset - p.x);
        const float len = lu(G::GetItemRectSize().x - 2.f * inset);
        G::PopStyleColor(6);
        G::PopStyleVar(2);

        const float lift = unit(spring("##slider", 1, hot ? 1.f : 0.f, 360, 38));
        const float xp = left + len * v;
        auto* d = G::GetWindowDrawList();
        rect(at(p, left, row_cy - 2.f), len, 4.f, rail, 2.f, 0);
        if (v > 0.002f) {
            if (lift > 0.02f) {
                d->AddRectFilled(at(p, left, row_cy - 3.5f), at(p, xp, row_cy + 3.5f),
                                 with_alpha(accent, 0.16f * lift), px(3.5f));
            }
            rect(at(p, left, row_cy - 2.f), len * v, 4.f, glass_accent, 2.f, 0);
        }
        const ImVec2 thumb = at(p, xp, row_cy);
        if (lift > 0.02f) {
            d->AddCircleFilled(thumb, (9.5f + 2.5f * lift) * dpi(), with_alpha(accent, 0.22f * lift), 24);
        }
        dot(thumb, 6.8f + 1.1f * lift, glass_accent);

        char n[16];
        std::snprintf(n, sizeof n, "%d%%", int(std::lround(v * 100)));
        const SV display = known ? SV(n) : unavailable;
        const float bw = std::max(38.f, textw(display, 13) + 14.f);
        const float bx = std::clamp(xp - bw * 0.5f, lw, std::max(lw, w - bw));
        const float pop = mokufu::reduced_motion() ? float(hot) : lift;
        const ImVec2 bp = at(p, bx, 2.f - 3.5f * pop);
        if (pop > 0.01f) {
            const auto end = at(bp, bw, 22.f);
            const auto shade = blend(card, soft, unit(pop));
            const bool frost = mokufu::draw_backdrop(d, bp, end, px(6), color(IM_COL32_WHITE));
            d->AddRectFilled(bp, end, color(frost ? with_alpha(shade, .77f) : shade), px(6));
            d->AddRect(bp, end, color(with_alpha(border_hi, unit(pop) * .8f)), px(6), 0, std::max(1.f, dpi()));
            const ImVec2 tri_c = at(p, std::clamp(xp, bx + 7.f, bx + bw - 7.f), 24.f - 3.5f * pop);
            d->AddTriangleFilled({tri_c.x - px(4), tri_c.y - px(0.5f)},
                                 {tri_c.x + px(4), tri_c.y - px(0.5f)},
                                 {tri_c.x, tri_c.y + px(3.5f)}, color(blend(card, soft, unit(pop))));
        }
        text_center(bp, bw, 22.f, display, 13, pop > .01f ? fg : glass_secondary);
        G::EndDisabled();
        G::PopID();
    }

    void draw_select_exit() {
        const auto& motion = select_motion;
        if (motion.frame != G::GetFrameCount() || !motion.exit_visible || !motion.drawn || motion.opacity <= .01f ||
            G::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return;

        // Replay only the visible labels from the popup's final scroll position.
        auto* draw = G::GetForegroundDrawList(G::GetWindowViewport());
        const float rounding = G::GetStyle().PopupRounding;
        draw->AddRectFilled(motion.bounds.Min, motion.bounds.Max, with_alpha(select_popup_bg, motion.opacity), rounding);
        draw->AddRect(motion.bounds.Min, motion.bounds.Max, with_alpha(shell_rule, motion.opacity), rounding);
        draw->PushClipRect(motion.clip.Min, motion.clip.Max, true);
        for (const auto& [position, caption] : motion.labels)
            draw->AddText(position, with_alpha(glass_text, motion.opacity), caption.c_str());
        draw->PopClipRect();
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
        rect(p,w,H,blend(IM_COL32(29,63,68,255),shell_hover,hv),9,shell_rule);
        const ImVec2 c = at(p, 22, H * 0.5f);
        const float co = std::cos(t * 1.5708f), si = std::sin(t * 1.5708f);
        auto pt = [&](float x, float y) { return at(c, x * co - y * si, x * si + y * co); };
        line(pt(-2, -4.5f), pt(2.5f, 0), blend(glass_secondary,glass_text,hv),1.5f);
        line(pt(2.5f, 0), pt(-2, 4.5f), blend(glass_secondary,glass_text,hv),1.5f);
        const auto route_count = mod.routes.size() + mod.face_input.has_value();
        text_mid(p, H, 40.f, "路由与清单（" + std::to_string(route_count) + " 项）", 14,glass_text,w-54.f);
        finish(p, H);
        if (t < 0.002f) return;

        const float ht = std::clamp(206.f + 32.f * route_count + 20.f * mod.avatar_ids.size(), 215.f, 400.f);
        G::PushStyleVar(ImGuiStyleVar_WindowPadding, wh(18, 14));
        const float drawer_h = std::max(1.f, ht * t);
        const ImVec2 top = pos(), end = at(top, w, drawer_h);
        auto* d = G::GetWindowDrawList();

        d->AddRectFilled(top, end, color(IM_COL32(24,51,56,255)), px(8));
        GlassControls dark;
        G::BeginChild("mapping", wh(w, drawer_h), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground);
        G::PopStyleVar();
        G::PushStyleVar(ImGuiStyleVar_Alpha, G::GetStyle().Alpha * t);
        paragraph("插件 ID：" + mod.id + "    版本：" + (mod.version.empty() ? "未声明" : mod.version), glass_text, 14);
        paragraph("清单：" + pathstr(mod.path), glass_secondary, 13);
        S ids;
        for (const auto& id : mod.avatar_ids) ids += (ids.empty() ? "" : "、") + id;
        paragraph("适用头像：" + (ids.empty() ? "全部头像" : ids), glass_secondary, 13);
        if (mod.pending_validation) paragraph("此清单标记了待核对的映射。", IM_COL32(249,203,135,255), 13);
        gap(4);
        if (G::Button("更新清单…")) update_plugin(b, m, o, mod);
        G::SameLine();
        if (confirm_remove == mod.id) {
            G::PushStyleColor(ImGuiCol_Text, glass_error);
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
            paragraph("清单未声明路由。", glass_secondary, 13);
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
            paragraph("Face 通道声明  " + std::to_string(count) + " / " + std::to_string(face_channel_count), glass_text, 14);
            auto q = pos();
            float pitch = width() / 34.f;
            for (size_t i = 0; i < claimed.size(); i++)
                rect(at(q, (i % 34) * pitch, float(i / 34) * 7.f), std::max(1.f, pitch - 2.f), 4.f,
                     claimed[i] ? glass_accent : rail, 1.f, 0);
            finish(q, 21);
            paragraph("高优先级的有效声明优先；同优先级按插件 ID 排序。", glass_secondary, 12);
        }
        G::PopStyleVar();
        G::EndChild();
    }

    void route_conflicts(const Frame& f, const Module& mod) {
        if (!mod.enabled || !f.applies.contains(mod.id)) return;

        using Controls = std::map<std::pair<SV, SV>, const Route*>;
        std::map<SV, Controls> targets, states;
        for (const auto& route : mod.routes) {
            if (route.kind == RouteKind::osc) targets.try_emplace(route.target);
            if (!route.state.starts_with("osc:")) states.try_emplace(route.state);
        }
        if (targets.empty() && states.empty()) return;

        for (const auto& included : f.modules) {
            if (!included.enabled || !f.applies.contains(included.id)) continue;
            for (const auto& route : included.routes) {
                const auto key = std::pair<SV, SV>{included.id, route.state};
                if (route.kind == RouteKind::osc) {
                    if (auto group = targets.find(route.target); group != targets.end())
                        group->second.try_emplace(key, &route);
                }
                if (auto group = states.find(route.state); group != states.end())
                    group->second.try_emplace(key, &route);
            }
        }

        bool heading = false;
        auto show = [&](const S& title, const Controls& controls) {
            if (!heading) {
                paragraph("路由冲突", IM_COL32(249,203,135,255), 15);
                heading = true;
            }
            paragraph(title, glass_text, 14);
            for (const auto& [key, route] : controls) {
                const auto name = keylabel(*route);
                paragraph(S(key.first) + " · " + S(key.second) + (name == key.second ? "" : "（" + name + "）"),
                          glass_secondary, 13);
            }
            gap(6);
        };
        for (const auto& [target, controls] : targets)
            if (controls.size() > 1) show("共同写入 " + S(target), controls);
        for (const auto& [state, controls] : states)
            if (controls.size() > 1) show("共享状态（联动） " + S(state), controls);
        if (heading) gap(12);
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
            icon(Icon::back, at(p, 6.f - 2.f * bhv, BH * 0.5f), blend(glass_secondary, glass_text, bhv));
            text_mid(p, BH, 18.f, "返回概览", 13, blend(glass_secondary, glass_text, bhv), 68.f);
            finish(p, BH + 4.f);

            p = pos();
            constexpr float HH = 36.f; // single shared optical band for title, badge, label & toggle!
            S name = label(mod), st = modstate(f, mod);
            const float tw = textw(name, 26);
            const float bw = textw(st, 12) + 18.f;
            const bool badge = tw + bw + 132.f < w;
            const float max_title = w - 52.f;
            text_mid(p, HH, 0.f, name, 26, glass_text, std::min(max_title, badge ? tw + 4.f : max_title));
            if (badge) {
                const ImVec2 bpos = at(p, tw + 14.f, (HH - 24.f) * 0.5f);
                rect(bpos,bw,24.f,IM_COL32(29,63,68,255),6,shell_rule);
                text_center(bpos, bw, 24.f, st, 12, mod.enabled ? glass_accent : glass_secondary);
            }
            const bool wide = w - tw - (badge ? bw + 24.f : 0.f) > 145.f;
            if (wide) text_mid(p, HH, w - 110.f, "启用插件", 14, glass_secondary, 64.f);
            // Toggle height=26 centered in HH=36 -> y = (36 - 26) / 2 = 5.0
            if (toggle("##detail-toggle", mod.enabled, at(p, w - 38.f, 5.f))) enable(b, m, f, mod);
            tips.offer(st);
            finish(p, HH + 4.f);
            if (!badge) paragraph(st, mod.enabled ? glass_accent : glass_secondary, 13);
            if (!mod.description.empty()) paragraph(mod.description, glass_secondary, 14);
        }
        gap(20);
        std::set<SV> existing;
        std::vector<size_t> controls;
        for (size_t i = 0; i < mod.routes.size(); ++i) {
            const auto& r = mod.routes[i];
            if (r.state.starts_with("osc:")) continue;
            if (r.kind == RouteKind::osc) {
                if (!f.controls.contains(i)) continue;
            } else if (auto state = f.states.find(r.state);
                       state != f.states.end() && std::holds_alternative<S>(state->second)) {
                continue;
            }
            if (existing.insert(r.state).second) controls.push_back(i);
        }
        if (!controls.empty()) {
            {
                Block a(entered, 1);
                auto p = pos();
                const float ht = 68.f + 56.f * controls.size();
                rect(p,w,ht,IM_COL32(29,63,68,255),10,shell_rule);
                text_mid(at(p, 0, 14.f), 28.f, 22.f, "参数控制  " + std::to_string(controls.size()), 17,glass_text,w-44.f);
                for (size_t i = 0; i < controls.size(); ++i)
                    knob(b, m, f, mod, controls[i], at(p, 22.f, 50.f + 56.f * i), w - 44.f);
                finish(p, ht);
            }
            gap(18);
        }
        {
            Block a(entered, 2);
            route_conflicts(f, mod);
            drawer(b, m, f, o, mod);
        }
        draw_select_exit();
        G::PopID();
    }

    void avatar(Backend& b, std::mutex& m, const Frame& f) {
        GlassControls dark;
        float w = width();
        {
            Block a(entered, 0);
            auto p = pos();
            constexpr float HH = 36.f;
            text_mid(p, HH, 0.f, "当前头像", 19, glass_text, w - 120.f);
            G::BeginDisabled(f.querying || port < 0 || port > 65535);
            bool go = action("##rediscover", "重新发现", at(p, w - 110.f, 1.f), 110.f, Icon::refresh, discover_time, f.querying, true);
            G::EndDisabled();
            if (go) query(b, m);
            finish(p, HH + 4.f);
        }
        gap(18);
        {
            Block a(entered, 1);
            auto p = pos();
            constexpr float H = 68.f;
            const bool clickable = !f.avatar.empty();
            bool clicked = false;
            float hv = 0.f;
            if (clickable) {
                clicked = hit("##avatar-id", p, w, H);
                hv = unit(spring("##avatar-id", 0, hover() ? 1.f : 0.f, 340, 26));
            }
            rect(p,w,H,blend(IM_COL32(29,63,68,255),shell_hover,hv),10,shell_rule);
            icon(Icon::person, at(p, 32, H * 0.5f), glass_accent, 0, 1.45f);
            S name = f.avatar.empty() ? "等待头像标识" : f.avatar;
            text_stack(p, H, 62.f, name,16,glass_text,f.face(),14,glass_secondary, 6.f, w - 84.f);
            if (clickable) {
                if (clicked) { G::SetClipboardText(f.avatar.c_str()); note("已复制头像 ID"); }
                tips.offer("点击复制：" + f.avatar);
            }
            finish(p, H);
        }
        gap(20);
        {
            Block a(entered, 2);
            paragraph("头像参数  " + std::to_string(f.params.size()), glass_text, 18);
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
                paragraph(f.params.empty() ? "尚未发现头像参数。可点击重新发现，或等待头像发出 OSC。" : "没有匹配的参数。", glass_secondary, 14);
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
                        G::PushStyleColor(ImGuiCol_Text, glass_text);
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
                        G::PopStyleColor();
                        tips.offer(s);
                        G::TableNextColumn();
                        if (G::Button("复制")) { G::SetClipboardText(k.c_str()); note("已复制参数路径"); }
                        G::PopID();
                    }
                }
                G::EndTable();
            }
        }
    }

    void debug(Backend& b, std::mutex& m, const Frame& f, const Options& o) {
        GlassControls dark;
        {
            Block a(entered, 1);
            const float w=width();
            auto p=pos();
            const bool wide=w>=610;
            const float nw=wide?(w-48)/3:w;
            const bool paused=f.user_pause || f.transport_pause || f.suspended;
            const S gate=f.user_pause && f.transport_pause ? "手动暂停 / 等待端点" : f.user_pause ? "手动暂停" :
                         f.transport_pause ? "等待端点确认" : f.suspended ? "输出已暂停" : "输出未暂停";
            auto node=[&](int i, SV name, SV state, ImU32 ink) {
                auto q=wide?at(p,i*(nw+24),0):at(p,0,i*65.f);
                rect(q,nw,wide?61.f:54.f,IM_COL32(29,63,68,255),8,shell_rule);
                line(at(q,2,12),at(q,2,wide?49.f:43.f),ink==red?glass_error:ink==amber?IM_COL32(249,203,135,255):shell_rule,2);
                text_mid(q,31,12,name,17,glass_text,nw-24);
                text_mid(at(q,0,wide?29.f:25.f),26,12,state,14,ink==red?glass_error:ink==amber?IM_COL32(249,203,135,255):glass_secondary,nw-24);
                if(i==2) return;
                auto e=wide?at(q,nw+19,30):at(q,19,63);
                line(wide?at(e,-15,0):at(e,0,-12),e,glass_accent,2);
                line(wide?at(e,-5,-4):at(e,-4,-5),e,glass_accent,2);
                line(wide?at(e,-5,4):at(e,4,-5),e,glass_accent,2);
            };
            const bool rx_error=!f.udp.empty() || !f.receiver_error.empty();
            node(0,"01   UDP 输入",rx_error?"接收异常":rx_rate>0?"正在接收":f.received?"当前无流量":"尚未收到数据",rx_error?red:mute);
            node(1,"02   MFO 路由",gate,paused?amber:mute);
            node(2,"03   VRChat / OSC 目标",!f.udp.empty()?"UDP 异常":paused?"输出已暂停":tx_rate>0?"正在向目标发送":f.sent?"当前无流量":"尚未发送数据",
                 !f.udp.empty()?red:paused?amber:mute);
            finish(p,wide?61.f:184.f);
            gap(8);
            p=pos();
            const bool paired=w>=416;
            const float mw=paired?(w-8)/2:w;
            auto meter=[&](ImVec2 q, SV name,double rate,uint64_t count) {
                char speed[64],total[80];
                std::snprintf(speed,sizeof speed,"%.1f 包/秒",rate);
                std::snprintf(total,sizeof total,"累计 %llu 包",static_cast<unsigned long long>(count));
                line(at(q,0,0),at(q,mw,0),border,1);
                text_mid(q,26,12,name,14,glass_secondary,mw-24);
                text_mid(at(q,0,25),34,12,speed,24,glass_text,mw-24);
                text_mid(at(q,0,60),24,12,total,14,glass_secondary,mw-24);
            };
            meter(p,"RX   接收速率",rx_rate,f.received);
            meter(paired?at(p,mw+8,0):at(p,0,94), "TX   发送速率",tx_rate,f.sent);
            finish(p,paired?88.f:182.f);
            gap(8);
            paragraph("监听 UDP " + (f.listen?std::to_string(f.listen):S("未知")) + "   /   目标 UDP " +
                      (f.target?std::to_string(f.target):S("未知")) + "   /   " +
                      (f.connected?"已发现远端 OSCQuery":"远端 OSCQuery 未确认"),glass_secondary,14);
            if (!f.udp.empty()) paragraph("UDP：" + f.udp, glass_error, 14);
            if (!f.receiver_error.empty()) paragraph("接收服务：" + f.receiver_error, glass_error, 14);
            gap(6);
            if (G::CollapsingHeader("端点与接收服务###debug-endpoints")) {
                G::PushID("endpoint-tools");
                const auto section = [&](const char* title, bool discovery) {
                    const auto p = G::GetCursorScreenPos();
                    const auto at = [&](float x, float y) { return ImVec2(p.x+px(x),p.y+px(y)); };
                    if (discovery) {
                        G::GetWindowDrawList()->AddCircle(at(7,8),px(4.5f),color(glass_accent),16,px(1.4f));
                        line(at(10,11),at(15,16),glass_accent,1.4f);
                    } else {
                        line(at(8,2),at(8,11),glass_accent,1.4f);
                        line(at(4,7),at(8,11),glass_accent,1.4f);
                        line(at(8,11),at(12,7),glass_accent,1.4f);
                        line(at(2,12),at(2,16),glass_accent,1.4f);
                        line(at(2,16),at(14,16),glass_accent,1.4f);
                        line(at(14,16),at(14,12),glass_accent,1.4f);
                    }
                    G::Dummy(wh(18,18)); G::SameLine();
                    paragraph(title,glass_text,16);
                };
                gap(4);
                const auto local = [&]{
                section("本机接收",false);
                paragraph("OSC 输入 · UDP   " + (f.listen ? std::to_string(f.listen) : S("未绑定")),
                          f.listen ? glass_text : glass_secondary,14);
                if (G::Button("重试 UDP 绑定##rebind"))
                    command(m,[&]{
                        b.retry_udp();
                        note(b.socket_error.empty()?"UDP 已绑定，当前无需重试":"已请求重试 UDP 绑定");
                    });
                const S base = f.http ? "http://127.0.0.1:" + std::to_string(f.http) : S{};
                paragraph("本机 OSCQuery   " + (base.empty()?S("等待接收服务"):base),glass_secondary,14);
                G::BeginDisabled(base.empty());
                if (G::Button("复制模块列表链接")) { G::SetClipboardText((base+"/?MODULES").c_str()); note("已复制模块列表链接"); }
                if (width()>=350.f) G::SameLine();
                if (G::Button("复制头像状态链接")) { G::SetClipboardText((base+"/?AVATAR_STATE").c_str()); note("已复制头像状态链接"); }
                G::EndDisabled();
                if (!f.receiver.empty() && f.receiver != f.receiver_error) paragraph(f.receiver, glass_secondary,13);
                if (!f.receiver_error.empty()) paragraph(f.receiver_error, glass_error, 13);
                };
                const auto discovery = [&]{
                section("发现 VRChat",true);
                auto* state = G::GetStateStorage();
                const auto modeId=G::GetID("manual-mode"), draftId=G::GetID("manual-port");
                bool manual=state->GetBool(modeId,port!=0);
                int draft=state->GetInt(draftId, port!=0 ? port : 0);
                G::BeginDisabled(f.querying);
                G::PushStyleColor(ImGuiCol_Text, glass_text);
                if (G::RadioButton("自动发现",!manual)) { manual=false; port=0; state->SetBool(modeId,false); }
                if (width()>=250.f) G::SameLine();
                if (G::RadioButton("手动端口",manual)) { manual=true; state->SetBool(modeId,true); }
                G::PopStyleColor();
                if (manual) {
                    paragraph("VRChat 的 OSCQuery HTTP 端口",glass_secondary,13);
                    G::SetNextItemWidth(std::min(px(126),G::GetContentRegionAvail().x));
                    if (G::InputInt("##manual-http",&draft,0,0)) state->SetInt(draftId,draft);
                    if (draft<1 || draft>65535) paragraph("请输入 1 至 65535 之间的端口。",glass_error,13);
                }
                G::BeginDisabled(manual && (draft<1 || draft>65535));
                if (G::Button(f.querying?"正在查询…###query":"查询 VRChat###query")) {
                    port=manual?draft:0;
                    query(b,m);
                }
                G::EndDisabled(); G::EndDisabled();
                if (f.querying) paragraph("正在等待 OSCQuery 响应。",glass_accent,13);
                else paragraph("最近查询：" + (f.query.empty()?S("暂无结果"):f.query),glass_secondary,13);
                if (f.remote) paragraph("最近发现的远端 HTTP 端口：" + std::to_string(f.remote),glass_secondary,13);
                };
                if (width()>=600.f && G::BeginTable("endpoint-layout",2,
                     ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_BordersInnerV)) {
                    G::TableNextColumn(); local();
                    G::TableNextColumn(); discovery();
                    G::EndTable();
                } else {
                    local(); gap(6); G::Separator(); gap(6); discovery();
                }
                G::PopID();
            }
            const S label="插件诊断 · "+std::to_string(f.issues.size()+(f.catalog.empty()?0u:1u))+" 项异常###debug-plugins";
            if (G::CollapsingHeader(label.c_str())) {
                paragraph("插件目录", glass_text, 17);
                paragraph(pathstr(o.modules), glass_secondary, 13);
                if (!f.catalog.empty()) paragraph(f.catalog, glass_error, 13);
                for (const auto& i : f.issues) {
                    const auto status = i.kind == ModuleIssueKind::face_input ? "面捕输入异常" :
                                        (i.retained ? "保留上个有效版本" : "未加载");
                    paragraph(pathstr(i.path.filename()) + " · " + status + " · " + i.message,
                              glass_error, 14);
                }
            }
        }
        gap(16);
        {
            Block a(entered, 2);
            paragraph("实时状态  " + std::to_string(f.states.size()), glass_text, 18);
            gap(4);
            search("bus-search", "筛选状态、类型或值…", bus_filter, width(), tips);
            gap(6);
            using Entry = decltype(f.states)::value_type;
            std::vector<const Entry*> rows;
            for (auto& kv : f.states)
                if (has(kv.first, bus_filter) || has(type_name(kv.second), bus_filter) || has(val(kv.second), bus_filter))
                    rows.push_back(&kv);
            if (rows.empty()) {
                paragraph(f.states.empty() ? "尚未收到状态。" : "没有匹配的状态。", glass_secondary, 14);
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
                        G::PushStyleColor(ImGuiCol_Text, glass_text); G::TextUnformatted(k.c_str()); G::PopStyleColor();
                        tips.offer(k);
                        G::TableNextColumn();
                        G::PushStyleColor(ImGuiCol_Text, glass_secondary); G::TextUnformatted(type_name(v)); G::PopStyleColor();
                        G::TableNextColumn();
                        S s = val(v);
                        auto e = s.find_first_of("\r\n");
                        auto ch = changed.find(k);
                        float t = ch != changed.end() ? phase(ch->second, 0.48f) : 1.f;
                        G::PushStyleColor(ImGuiCol_Text, blend(glass_accent, glass_text, t));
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
        const bool frost = mokufu::draw_backdrop(d, q, qmax, px(9), with_alpha(IM_COL32_WHITE, t));
        d->AddRectFilled(q, qmax, with_alpha(card, t * (frost ? .75f : 1.f)), px(9));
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
        Frame f = Frame::read(b, m, page == Page::module ? SV(selected) : SV{});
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
        navigation(f, at(origin, 0, 46), w);
        const float ch = std::max(1.f, h - 98.f);
        const ImVec2 body = at(origin, 0, 98);
        const bool split = page == Page::overview && w >= 760.f;
        const float rw = split ? std::clamp(w * .26f, 232.f, 360.f) : 0.f;
        const float ww = w - rw;
        const float inset = std::clamp(ww * .035f, 12.f, 34.f);
        place(body);
        G::PushStyleVar(ImGuiStyleVar_WindowPadding, wh(inset, 24));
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
            paragraph("操作未完成：" + error, glass_error, 14);
            if (G::Button("关闭提示")) error.clear();
            gap(6);
        }
        if (page == Page::overview) {
            overview(b, m, f, o, !split);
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
        if (split) {
            const auto q = at(body, ww, 0);
            line(q, at(q, 0, ch), shell_rule);
            place(q);
            G::PushStyleVar(ImGuiStyleVar_WindowPadding, wh(19, 24));
            G::BeginChild("identity-rail", wh(rw, ch), ImGuiChildFlags_AlwaysUseWindowPadding);
            G::PopStyleVar();
            identity_rail(f);
            G::EndChild();
        }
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
