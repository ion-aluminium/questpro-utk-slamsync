#include "ui/app_ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "imgui.h"
#include "ui/i18n.hpp"

namespace ts {
namespace {

constexpr float kPi = 3.14159265358979323846f;

constexpr ImVec4 hex_col(uint32_t rgb, float a = 1.0f) {
    return ImVec4(
        static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f,
        static_cast<float>(rgb & 0xFFu) / 255.0f,
        a
    );
}

float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

ImVec4 lerp_col(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), lerpf(a.z, b.z, t), lerpf(a.w, b.w, t));
}

float smoothstep01(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Damped cubic ease-out for restrained architectural convergence (zero cartoon overshoot)
float ease_out_cubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float u = 1.0f - t;
    return 1.0f - u * u * u;
}

// Dual-theme monochrome token palette (Light and Dark)
struct UiPalette {
    ImVec4 bg_window;
    ImVec4 bg_card;
    ImVec4 bg_canvas;
    ImVec4 bg_subtle;
    ImVec4 bg_hover;
    ImVec4 bg_active;
    ImVec4 border_subtle;
    ImVec4 border_strong;
    ImVec4 text_primary;
    ImVec4 text_secondary;
    ImVec4 text_muted;
    ImVec4 cta_bg;
    ImVec4 cta_bg_hover;
    ImVec4 cta_text;
    ImVec4 apply_bg;
    ImVec4 apply_bg_hover;
    ImVec4 apply_text;
    ImVec4 danger_text;
    ImVec4 danger_border;
    ImVec4 danger_hover;
    ImVec4 status_ok;
    ImVec4 status_warn;
    ImVec4 status_err;
    ImVec4 cloud_headset;
    ImVec4 cloud_tracker;
    ImVec4 cloud_lock;
    ImVec4 cloud_hmd;

    // Derived surface & drafting tokens cleanly adapted per theme
    ImVec4 grid_minor;
    ImVec4 grid_major;
    ImVec4 axis_x;
    ImVec4 pill_bg;
    ImVec4 modal_dim;
    ImVec4 warn_banner_bg;
    ImVec4 warn_banner_border;
    ImVec4 warn_banner_text;
    ImVec4 err_banner_bg;
    ImVec4 err_banner_border;
    ImVec4 err_banner_text;
};

UiPalette dark_palette() {
    return UiPalette{
        hex_col(0x09090B), // bg_window
        hex_col(0x111113), // bg_card
        hex_col(0x050506), // bg_canvas
        hex_col(0x161619), // bg_subtle
        hex_col(0x1F1F24), // bg_hover
        hex_col(0x27272C), // bg_active
        hex_col(0x222226), // border_subtle
        hex_col(0x323238), // border_strong
        hex_col(0xF4F4F5), // text_primary
        hex_col(0xA1A1AA), // text_secondary
        hex_col(0x71717A), // text_muted
        hex_col(0xF4F4F5), // cta_bg
        hex_col(0xFFFFFF), // cta_bg_hover
        hex_col(0x09090B), // cta_text
        hex_col(0x16A34A), // apply_bg
        hex_col(0x22C55E), // apply_bg_hover
        hex_col(0xFFFFFF), // apply_text
        hex_col(0xFB7185), // danger_text
        hex_col(0x3F2229), // danger_border
        hex_col(0x2A1419), // danger_hover
        hex_col(0x22C55E), // status_ok
        hex_col(0xEAB308), // status_warn
        hex_col(0xEF4444), // status_err
        hex_col(0x38BDF8), // cloud_headset (Crisp Sky Blue)
        hex_col(0xF59E0B), // cloud_tracker (Warm Amber)
        hex_col(0x34D399), // cloud_lock    (Clean Emerald)
        hex_col(0xFFFFFF), // cloud_hmd     (Pure White)

        ImVec4(1.0f, 1.0f, 1.0f, 0.05f), // grid_minor
        ImVec4(1.0f, 1.0f, 1.0f, 0.10f), // grid_major
        hex_col(0xF87171),               // axis_x
        hex_col(0x111113, 0.90f),        // pill_bg
        ImVec4(0.00f, 0.00f, 0.00f, 0.68f), // modal_dim
        hex_col(0x231C09),               // warn_banner_bg
        hex_col(0x713F12),               // warn_banner_border
        hex_col(0xFEF08A),               // warn_banner_text
        hex_col(0x281216),               // err_banner_bg
        hex_col(0x7F1D1D),               // err_banner_border
        hex_col(0xFECDD3),               // err_banner_text
    };
}

UiPalette light_palette() {
    return UiPalette{
        hex_col(0xFAFAFA), // bg_window
        hex_col(0xFFFFFF), // bg_card
        hex_col(0xF4F4F5), // bg_canvas
        hex_col(0xF0F0F3), // bg_subtle
        hex_col(0xE8E8EC), // bg_hover
        hex_col(0xDFDFE5), // bg_active
        hex_col(0xE4E4E7), // border_subtle
        hex_col(0xD4D4D8), // border_strong
        hex_col(0x09090B), // text_primary
        hex_col(0x52525B), // text_secondary
        hex_col(0x71717A), // text_muted
        hex_col(0x111113), // cta_bg
        hex_col(0x27272A), // cta_bg_hover
        hex_col(0xFFFFFF), // cta_text
        hex_col(0x15803D), // apply_bg
        hex_col(0x166534), // apply_bg_hover
        hex_col(0xFFFFFF), // apply_text
        hex_col(0xBE123C), // danger_text
        hex_col(0xFECDD3), // danger_border
        hex_col(0xFFF1F2), // danger_hover
        hex_col(0x16A34A), // status_ok
        hex_col(0xD97706), // status_warn
        hex_col(0xDC2626), // status_err
        hex_col(0x0284C7), // cloud_headset (Architectural Cobalt Blue)
        hex_col(0xD97706), // cloud_tracker (Warm Drafting Ochre)
        hex_col(0x059669), // cloud_lock    (Swiss Emerald)
        hex_col(0x09090B), // cloud_hmd     (Ink Black)

        ImVec4(0.0f, 0.0f, 0.0f, 0.06f), // grid_minor
        ImVec4(0.0f, 0.0f, 0.0f, 0.11f), // grid_major
        hex_col(0xDC2626),               // axis_x
        hex_col(0xFFFFFF, 0.92f),        // pill_bg
        ImVec4(0.035f, 0.035f, 0.043f, 0.36f), // modal_dim
        hex_col(0xFEFCE8),               // warn_banner_bg
        hex_col(0xFDE047),               // warn_banner_border
        hex_col(0x854D0E),               // warn_banner_text
        hex_col(0xFFF1F2),               // err_banner_bg
        hex_col(0xFECDD3),               // err_banner_border
        hex_col(0x9F1239),               // err_banner_text
    };
}

UiPalette make_palette(float light_t) {
    float t = std::clamp(light_t, 0.0f, 1.0f);
    if (t <= 0.0005f) return dark_palette();
    if (t >= 0.9995f) return light_palette();
    const UiPalette d = dark_palette();
    const UiPalette l = light_palette();
    return UiPalette{
        lerp_col(d.bg_window, l.bg_window, t),
        lerp_col(d.bg_card, l.bg_card, t),
        lerp_col(d.bg_canvas, l.bg_canvas, t),
        lerp_col(d.bg_subtle, l.bg_subtle, t),
        lerp_col(d.bg_hover, l.bg_hover, t),
        lerp_col(d.bg_active, l.bg_active, t),
        lerp_col(d.border_subtle, l.border_subtle, t),
        lerp_col(d.border_strong, l.border_strong, t),
        lerp_col(d.text_primary, l.text_primary, t),
        lerp_col(d.text_secondary, l.text_secondary, t),
        lerp_col(d.text_muted, l.text_muted, t),
        lerp_col(d.cta_bg, l.cta_bg, t),
        lerp_col(d.cta_bg_hover, l.cta_bg_hover, t),
        lerp_col(d.cta_text, l.cta_text, t),
        lerp_col(d.apply_bg, l.apply_bg, t),
        lerp_col(d.apply_bg_hover, l.apply_bg_hover, t),
        lerp_col(d.apply_text, l.apply_text, t),
        lerp_col(d.danger_text, l.danger_text, t),
        lerp_col(d.danger_border, l.danger_border, t),
        lerp_col(d.danger_hover, l.danger_hover, t),
        lerp_col(d.status_ok, l.status_ok, t),
        lerp_col(d.status_warn, l.status_warn, t),
        lerp_col(d.status_err, l.status_err, t),
        lerp_col(d.cloud_headset, l.cloud_headset, t),
        lerp_col(d.cloud_tracker, l.cloud_tracker, t),
        lerp_col(d.cloud_lock, l.cloud_lock, t),
        lerp_col(d.cloud_hmd, l.cloud_hmd, t),
        lerp_col(d.grid_minor, l.grid_minor, t),
        lerp_col(d.grid_major, l.grid_major, t),
        lerp_col(d.axis_x, l.axis_x, t),
        lerp_col(d.pill_bg, l.pill_bg, t),
        lerp_col(d.modal_dim, l.modal_dim, t),
        lerp_col(d.warn_banner_bg, l.warn_banner_bg, t),
        lerp_col(d.warn_banner_border, l.warn_banner_border, t),
        lerp_col(d.warn_banner_text, l.warn_banner_text, t),
        lerp_col(d.err_banner_bg, l.err_banner_bg, t),
        lerp_col(d.err_banner_border, l.err_banner_border, t),
        lerp_col(d.err_banner_text, l.err_banner_text, t),
    };
}

ImU32 col_u32(const ImVec4& c, float alpha_mul = 1.0f) {
    float style_a = std::clamp(ImGui::GetStyle().Alpha, 0.0f, 1.0f);
    ImVec4 out(c.x, c.y, c.z, std::clamp(c.w * alpha_mul * style_a, 0.0f, 1.0f));
    return ImGui::ColorConvertFloat4ToU32(out);
}

void apply_palette_to_style(const UiPalette& pal) {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 0.0f;
    s.ChildRounding = 8.0f;
    s.FrameRounding = 6.0f;
    s.PopupRounding = 8.0f;
    s.GrabRounding = 6.0f;
    s.TabRounding = 6.0f;
    s.WindowPadding = ImVec2(16.0f, 8.0f);
    s.FramePadding = ImVec2(10.0f, 6.0f);
    s.ItemSpacing = ImVec2(8.0f, 8.0f);
    s.WindowBorderSize = 0.0f;
    s.ChildBorderSize = 1.0f;
    s.FrameBorderSize = 1.0f;
    s.PopupBorderSize = 1.0f;

    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = pal.bg_window;
    c[ImGuiCol_ChildBg] = pal.bg_card;
    c[ImGuiCol_PopupBg] = pal.bg_card;
    c[ImGuiCol_Border] = pal.border_subtle;
    c[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_Text] = pal.text_primary;
    c[ImGuiCol_TextDisabled] = pal.text_muted;
    c[ImGuiCol_FrameBg] = pal.bg_subtle;
    c[ImGuiCol_FrameBgHovered] = pal.bg_hover;
    c[ImGuiCol_FrameBgActive] = pal.bg_active;
    c[ImGuiCol_Button] = pal.bg_card;
    c[ImGuiCol_ButtonHovered] = pal.bg_hover;
    c[ImGuiCol_ButtonActive] = pal.bg_active;
    c[ImGuiCol_CheckMark] = pal.cta_bg;
    c[ImGuiCol_SliderGrab] = pal.text_secondary;
    c[ImGuiCol_SliderGrabActive] = pal.text_primary;
    c[ImGuiCol_Header] = pal.bg_subtle;
    c[ImGuiCol_HeaderHovered] = pal.bg_hover;
    c[ImGuiCol_HeaderActive] = pal.bg_active;
    c[ImGuiCol_Separator] = pal.border_subtle;
    c[ImGuiCol_SeparatorHovered] = pal.border_strong;
    c[ImGuiCol_SeparatorActive] = pal.border_strong;
    c[ImGuiCol_TitleBg] = pal.bg_subtle;
    c[ImGuiCol_TitleBgActive] = pal.bg_subtle;
    c[ImGuiCol_TitleBgCollapsed] = pal.bg_subtle;
    c[ImGuiCol_TableHeaderBg] = pal.bg_subtle;
    c[ImGuiCol_TableBorderStrong] = pal.border_strong;
    c[ImGuiCol_TableBorderLight] = pal.border_subtle;
    c[ImGuiCol_TableRowBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(pal.bg_subtle.x, pal.bg_subtle.y, pal.bg_subtle.z, 0.55f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_ScrollbarGrab] = pal.border_strong;
    c[ImGuiCol_ScrollbarGrabHovered] = pal.text_muted;
    c[ImGuiCol_ScrollbarGrabActive] = pal.text_secondary;
    c[ImGuiCol_TextSelectedBg] = ImVec4(pal.cloud_headset.x, pal.cloud_headset.y, pal.cloud_headset.z, 0.24f);
}

// Minimal crisp vector Dual-SLAM emblem (interlocking geometric pentagons + solid lock point, zero glow)
void draw_trackersync_emblem(ImDrawList* dl, const UiPalette& pal, ImVec2 center, float radius) {
    ImVec2 p_headset[5];
    ImVec2 p_tracker[5];
    ImVec2 c_headset(center.x - radius * 0.20f, center.y - radius * 0.12f);
    ImVec2 c_tracker(center.x + radius * 0.20f, center.y + radius * 0.12f);
    float r_pent = radius * 0.70f;

    for (int i = 0; i < 5; ++i) {
        float a1 = -kPi * 0.5f + static_cast<float>(i) * (2.0f * kPi / 5.0f);
        float a2 = -kPi * 0.5f + kPi / 5.0f + static_cast<float>(i) * (2.0f * kPi / 5.0f);
        p_headset[i] = ImVec2(c_headset.x + std::cos(a1) * r_pent, c_headset.y + std::sin(a1) * r_pent);
        p_tracker[i] = ImVec2(c_tracker.x + std::cos(a2) * r_pent, c_tracker.y + std::sin(a2) * r_pent);
    }

    dl->AddPolyline(p_tracker, 5, col_u32(pal.cloud_tracker, 0.92f), ImDrawFlags_Closed, 1.45f);
    dl->AddPolyline(p_headset, 5, col_u32(pal.cloud_headset, 0.96f), ImDrawFlags_Closed, 1.45f);
    dl->AddCircleFilled(center, radius * 0.20f, col_u32(pal.cloud_lock, 1.0f), 12);
}

// Crisp flat high-contrast primary CTA (solid monochrome or solid emerald apply; 1px press shift only, zero glow)
enum class PrimaryTone { Monochrome, Apply };

bool draw_primary_button(const UiPalette& pal, const char* id, const char* label, ImVec2 size, PrimaryTone tone) {
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, size);
    bool hovered = ImGui::IsItemHovered();
    bool active = ImGui::IsItemActive();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    float dy = active ? 1.0f : 0.0f;
    ImVec2 r0(p0.x, p0.y + dy);
    ImVec2 r1(p0.x + size.x, p0.y + size.y + dy);
    const float rad = 6.0f;

    ImVec4 bg_col = (tone == PrimaryTone::Apply)
        ? (hovered && !active ? pal.apply_bg_hover : pal.apply_bg)
        : (hovered && !active ? pal.cta_bg_hover : pal.cta_bg);
    ImVec4 tx_col = (tone == PrimaryTone::Apply) ? pal.apply_text : pal.cta_text;

    dl->AddRectFilled(r0, r1, col_u32(bg_col), rad);

    ImVec2 tsz = ImGui::CalcTextSize(label);
    dl->AddText(
        ImVec2(r0.x + (size.x - tsz.x) * 0.5f, r0.y + (size.y - tsz.y) * 0.5f),
        col_u32(tx_col),
        label
    );
    return clicked;
}

// Flat secondary action button with crisp 1px hairline border
bool draw_secondary_button(const UiPalette& pal, const char* id, const char* label, ImVec2 size, bool subtle = false) {
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, size);
    bool hovered = ImGui::IsItemHovered();
    bool active = ImGui::IsItemActive();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 r0(p0.x, p0.y);
    ImVec2 r1(p0.x + size.x, p0.y + size.y);
    const float rad = 6.0f;

    ImVec4 bg = active ? pal.bg_active : (hovered ? pal.bg_hover : (subtle ? pal.bg_subtle : pal.bg_card));
    ImVec4 bd = (hovered || !subtle) ? pal.border_strong : pal.border_subtle;
    ImVec4 tx = (subtle && !hovered) ? pal.text_secondary : pal.text_primary;

    dl->AddRectFilled(r0, r1, col_u32(bg), rad);
    dl->AddRect(r0, r1, col_u32(bd), rad, 0, 1.0f);

    ImVec2 tsz = ImGui::CalcTextSize(label);
    dl->AddText(
        ImVec2(r0.x + (size.x - tsz.x) * 0.5f, r0.y + (size.y - tsz.y) * 0.5f),
        col_u32(tx),
        label
    );
    return clicked;
}

// Quiet flat ghost button for Undo / Discard actions (crisp rose border + rose/crimson text)
bool draw_ghost_danger_button(const UiPalette& pal, const char* id, const char* label, ImVec2 size) {
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, size);
    bool hovered = ImGui::IsItemHovered();
    bool active = ImGui::IsItemActive();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 r0(p0.x, p0.y);
    ImVec2 r1(p0.x + size.x, p0.y + size.y);
    const float rad = 6.0f;

    ImVec4 bg = (hovered || active) ? pal.danger_hover : pal.bg_card;
    dl->AddRectFilled(r0, r1, col_u32(bg), rad);
    dl->AddRect(r0, r1, col_u32(pal.danger_border), rad, 0, 1.0f);

    ImVec2 tsz = ImGui::CalcTextSize(label);
    dl->AddText(
        ImVec2(r0.x + (size.x - tsz.x) * 0.5f, r0.y + (size.y - tsz.y) * 0.5f),
        col_u32(pal.danger_text),
        label
    );
    return clicked;
}

// Minimal vector Sun / Moon theme toggle button for the titlebar (centered in 28px control row)
bool draw_theme_toggle_button(const UiPalette& pal, bool is_light, UiLang lang) {
    const ImVec2 sz(28.0f, 28.0f);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 b0(p0.x, p0.y);
    ImGui::SetCursorScreenPos(b0);
    bool clicked = ImGui::InvisibleButton("##theme_toggle_btn", sz);
    bool hovered = ImGui::IsItemHovered();
    bool active = ImGui::IsItemActive();

    if (hovered) {
        const char* tip = is_light
            ? pick_lang(lang, "Switch to Night Black theme", "切换暗黑主题", "ダークテーマに切替", "다크 테마로 전환")
            : pick_lang(lang, "Switch to Daylight White theme", "切换浅色主题", "ライトテーマに切替", "라이트 테마로 전환");
        ImGui::SetTooltip("%s", tip);
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 b1(b0.x + sz.x, b0.y + sz.y);
    ImVec4 bg = active ? pal.bg_active : (hovered ? pal.bg_hover : pal.bg_subtle);
    ImVec4 bd = hovered ? pal.border_strong : pal.border_subtle;
    dl->AddRectFilled(b0, b1, col_u32(bg), 6.0f);
    dl->AddRect(b0, b1, col_u32(bd), 6.0f, 0, 1.0f);

    ImU32 fg = col_u32(hovered ? pal.text_primary : pal.text_secondary);
    ImVec2 c(b0.x + sz.x * 0.5f, b0.y + sz.y * 0.5f);

    if (!is_light) {
        // Dark active -> draw crisp Sun icon (click switches to Daylight White)
        dl->AddCircle(c, 3.1f, fg, 16, 1.3f);
        for (int i = 0; i < 8; ++i) {
            float a = static_cast<float>(i) * (kPi * 0.25f);
            float ca = std::cos(a);
            float sa = std::sin(a);
            dl->AddLine(
                ImVec2(c.x + ca * 4.9f, c.y + sa * 4.9f),
                ImVec2(c.x + ca * 6.5f, c.y + sa * 6.5f),
                fg, 1.25f
            );
        }
    } else {
        // Light active -> draw mathematically exact closed crescent Moon outline (no background-cutout seam)
        const float R = 5.4f;
        const float r = 4.6f;
        const float ocx = 2.45f;
        const float ocy = -2.15f;
        const float dist = std::hypot(ocx, ocy);
        const float ux = ocx / dist;
        const float uy = ocy / dist;
        const float a = (R * R - r * r + dist * dist) / (2.0f * dist);
        const float h = std::sqrt(std::max(0.0f, R * R - a * a));
        const float ix1 = a * ux - h * uy;
        const float iy1 = a * uy + h * ux;
        const float ix2 = a * ux + h * uy;
        const float iy2 = a * uy - h * ux;

        auto norm_delta_ccw = [](float a0, float a1) {
            float d = a1 - a0;
            while (d < 0.0f) d += 2.0f * kPi;
            while (d >= 2.0f * kPi) d -= 2.0f * kPi;
            return d;
        };

        float oa1 = std::atan2(iy1, ix1);
        float oa2 = std::atan2(iy2, ix2);
        float od = norm_delta_ccw(oa1, oa2);
        if (od < kPi) {
            // Ensure we trace the major outer arc away from the inner circle center
            std::swap(oa1, oa2);
            od = norm_delta_ccw(oa1, oa2);
        }

        float ia_start = std::atan2(std::sin(oa2) * R - ocy, std::cos(oa2) * R - ocx);
        float ia_end = std::atan2(std::sin(oa1) * R - ocy, std::cos(oa1) * R - ocx);
        float id_cw = norm_delta_ccw(ia_end, ia_start); // clockwise sweep from ia_start back to ia_end
        if (id_cw > kPi) {
            id_cw = -(2.0f * kPi - id_cw);
        }

        ImVec2 pts[28];
        int n = 0;
        const int n_out = 16;
        for (int i = 0; i <= n_out; ++i) {
            float ang = oa1 + od * (static_cast<float>(i) / static_cast<float>(n_out));
            pts[n++] = ImVec2(c.x + std::cos(ang) * R, c.y + std::sin(ang) * R);
        }
        const int n_in = 10;
        for (int i = 1; i < n_in; ++i) {
            float ang = ia_start - id_cw * (static_cast<float>(i) / static_cast<float>(n_in));
            pts[n++] = ImVec2(c.x + ocx + std::cos(ang) * r, c.y + ocy + std::sin(ang) * r);
        }
        dl->AddPolyline(pts, n, fg, ImDrawFlags_Closed, 1.3f);
    }

    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y));
    ImGui::Dummy(ImVec2(sz.x, 28.0f));
    return clicked;
}

// Non-clickable flat neutral status indicator pill with crisp static 5.5px solid dot (zero pulse/glow)
float measure_status_pill_width(const char* label, bool compact) {
    float pad_x = compact ? 7.0f : 9.0f;
    return pad_x * 2.0f + 11.5f + ImGui::CalcTextSize(label).x;
}

void draw_status_pill(const UiPalette& pal, const char* label, bool ok, bool warn_only, bool compact) {
    const float pad_x = compact ? 7.0f : 9.0f;
    const float pill_h = 24.0f;
    ImVec2 tsz = ImGui::CalcTextSize(label);
    const float pill_w = pad_x * 2.0f + 11.5f + tsz.x;

    ImVec2 p0 = ImGui::GetCursorScreenPos();
    float y0 = p0.y + 2.0f; // centers 24px pill inside 28px titlebar row
    ImVec2 r0(p0.x, y0);
    ImVec2 r1(p0.x + pill_w, y0 + pill_h);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(r0, r1, col_u32(pal.bg_subtle), 12.0f);
    dl->AddRect(r0, r1, col_u32(pal.border_subtle), 12.0f, 0, 1.0f);

    const float dot_r = 2.75f; // crisp 5.5px diameter static semantic dot
    float cx = r0.x + pad_x + dot_r;
    float cy = r0.y + pill_h * 0.5f;
    ImVec4 dot_col = ok ? pal.status_ok : (warn_only ? pal.status_warn : pal.status_err);
    dl->AddCircleFilled(ImVec2(cx, cy), dot_r, col_u32(dot_col), 12);

    dl->AddText(
        ImVec2(cx + dot_r + 6.0f, r0.y + (pill_h - tsz.y) * 0.5f),
        col_u32(ok ? pal.text_primary : pal.text_secondary),
        label
    );
    ImGui::Dummy(ImVec2(pill_w, 28.0f));
}

// Custom frameless desktop window control button (Minimize / Maximize / Close)
enum class WinCtrlKind { Minimize, Maximize, Close };

bool draw_win_ctrl_button(const UiPalette& pal, const char* id, WinCtrlKind kind, bool is_maximized) {
    const ImVec2 sz(28.0f, 26.0f);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 b0(p0.x, p0.y + 1.0f); // centers 26px control inside 28px titlebar row
    ImGui::SetCursorScreenPos(b0);
    bool clicked = ImGui::InvisibleButton(id, sz);
    bool hovered = ImGui::IsItemHovered();
    bool active = ImGui::IsItemActive();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 b1(b0.x + sz.x, b0.y + sz.y);

    ImVec4 bg_fill = pal.bg_card;
    if (hovered || active) {
        bg_fill = (kind == WinCtrlKind::Close)
            ? pal.status_err
            : (active ? pal.bg_active : pal.bg_hover);
        dl->AddRectFilled(b0, b1, col_u32(bg_fill), 6.0f);
    }

    ImU32 fg = (kind == WinCtrlKind::Close && (hovered || active))
        ? col_u32(ImVec4(1.0f, 1.0f, 1.0f, 1.0f))
        : col_u32(hovered ? pal.text_primary : pal.text_secondary);
    float cx = b0.x + sz.x * 0.5f;
    float cy = b0.y + sz.y * 0.5f;

    if (kind == WinCtrlKind::Minimize) {
        dl->AddLine(ImVec2(cx - 4.5f, cy + 0.5f), ImVec2(cx + 4.5f, cy + 0.5f), fg, 1.25f);
    } else if (kind == WinCtrlKind::Maximize) {
        if (is_maximized) {
            dl->AddRect(ImVec2(cx - 2.5f, cy - 4.5f), ImVec2(cx + 4.5f, cy + 2.5f), fg, 1.0f, 0, 1.2f);
            dl->AddRectFilled(ImVec2(cx - 4.5f, cy - 2.5f), ImVec2(cx + 2.5f, cy + 4.5f), col_u32(bg_fill), 1.0f);
            dl->AddRect(ImVec2(cx - 4.5f, cy - 2.5f), ImVec2(cx + 2.5f, cy + 4.5f), fg, 1.0f, 0, 1.2f);
        } else {
            dl->AddRect(ImVec2(cx - 4.2f, cy - 4.2f), ImVec2(cx + 4.2f, cy + 4.2f), fg, 1.0f, 0, 1.25f);
        }
    } else {
        dl->AddLine(ImVec2(cx - 4.0f, cy - 4.0f), ImVec2(cx + 4.0f, cy + 4.0f), fg, 1.3f);
        dl->AddLine(ImVec2(cx + 4.0f, cy - 4.0f), ImVec2(cx - 4.0f, cy + 4.0f), fg, 1.3f);
    }

    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y));
    ImGui::Dummy(ImVec2(sz.x, 28.0f));
    return clicked;
}

// Crisp 1px architectural dashed guide line (zero allocations)
void draw_dashed_line_1px(
    ImDrawList* dl,
    ImVec2 a,
    ImVec2 b,
    float dash_len,
    float gap_len,
    ImU32 col
) {
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float dist = std::hypot(dx, dy);
    if (dist < 2.0f) return;
    float ux = dx / dist;
    float uy = dy / dist;
    float period = std::max(2.0f, dash_len + gap_len);
    for (float s = 0.0f; s < dist; s += period) {
        float s1 = std::min(dist, s + dash_len);
        if (s1 > s + 0.5f) {
            dl->AddLine(
                ImVec2(a.x + ux * s, a.y + uy * s),
                ImVec2(a.x + ux * s1, a.y + uy * s1),
                col, 1.0f
            );
        }
    }
}

// Crisp architectural '+' registration crosshair
void draw_crosshair_plus(ImDrawList* dl, ImVec2 p, float half_len, ImU32 col) {
    dl->AddLine(ImVec2(p.x - half_len, p.y), ImVec2(p.x + half_len, p.y), col, 1.0f);
    dl->AddLine(ImVec2(p.x, p.y - half_len), ImVec2(p.x, p.y + half_len), col, 1.0f);
}

// Crisp 1px dashed correspondence line with clean traveling marker dot (zero glow blob)
void draw_animated_flow_line(
    ImDrawList* dl,
    ImVec2 a,
    ImVec2 b,
    float t_now,
    float dash_len,
    float gap_len,
    ImU32 dash_col,
    ImU32 bead_col
) {
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float dist = std::hypot(dx, dy);
    if (dist < 4.0f) return;

    float ux = dx / dist;
    float uy = dy / dist;
    float period = dash_len + gap_len;
    float phase = std::fmod(t_now * 24.0f, period);

    for (float s = -period + phase; s < dist; s += period) {
        float s0 = std::max(0.0f, s);
        float s1 = std::min(dist, s + dash_len);
        if (s1 > s0 + 0.5f) {
            dl->AddLine(
                ImVec2(a.x + ux * s0, a.y + uy * s0),
                ImVec2(a.x + ux * s1, a.y + uy * s1),
                dash_col, 1.0f
            );
        }
    }

    float bead_u = std::fmod(t_now * 0.65f, 1.0f);
    float bs = bead_u * dist;
    ImVec2 bp(a.x + ux * bs, a.y + uy * bs);
    dl->AddCircleFilled(bp, 1.8f, bead_col, 8);
}

void check_row(const UiPalette& pal, const char* label, bool ok, const char* detail = nullptr) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float lh = ImGui::GetTextLineHeight();
    float cy = p.y + lh * 0.5f;
    float cx = p.x + 7.0f;

    if (ok) {
        dl->AddCircleFilled(ImVec2(cx, cy), 6.0f, col_u32(pal.status_ok, 0.12f), 16);
        dl->AddCircle(ImVec2(cx, cy), 6.0f, col_u32(pal.status_ok, 0.90f), 16, 1.2f);
        dl->AddLine(ImVec2(cx - 2.6f, cy + 0.1f), ImVec2(cx - 0.5f, cy + 2.3f), col_u32(pal.status_ok), 1.5f);
        dl->AddLine(ImVec2(cx - 0.5f, cy + 2.3f), ImVec2(cx + 3.0f, cy - 2.2f), col_u32(pal.status_ok), 1.5f);
    } else {
        dl->AddCircle(ImVec2(cx, cy), 5.5f, col_u32(pal.border_strong), 16, 1.2f);
    }

    ImGui::Dummy(ImVec2(18.0f, lh));
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::TextColored(ok ? pal.text_primary : pal.text_secondary, "%s", label);
    if (detail && detail[0] != '\0') {
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::TextColored(pal.text_muted, "%s", detail);
    }
}

void stage_row(const UiPalette& pal, int idx, const char* label, int current_step, bool active_busy, bool had_error, float t_now) {
    bool done = (current_step > idx) || (!active_busy && current_step >= idx && !had_error);
    bool active = active_busy && (current_step == idx);
    bool err_here = had_error && !active_busy && (current_step == idx);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float lh = ImGui::GetTextLineHeight();
    float cx = p.x + 7.5f;
    float cy = p.y + lh * 0.5f;

    if (done) {
        dl->AddCircleFilled(ImVec2(cx, cy), 5.8f, col_u32(pal.status_ok, 0.12f), 16);
        dl->AddCircle(ImVec2(cx, cy), 5.8f, col_u32(pal.status_ok, 0.90f), 16, 1.2f);
        dl->AddLine(ImVec2(cx - 2.5f, cy + 0.1f), ImVec2(cx - 0.5f, cy + 2.2f), col_u32(pal.status_ok), 1.45f);
        dl->AddLine(ImVec2(cx - 0.5f, cy + 2.2f), ImVec2(cx + 2.9f, cy - 2.1f), col_u32(pal.status_ok), 1.45f);
    } else if (active) {
        float a0 = t_now * 4.8f;
        dl->AddCircle(ImVec2(cx, cy), 5.8f, col_u32(pal.border_strong), 16, 1.2f);
        dl->PathClear();
        dl->PathArcTo(ImVec2(cx, cy), 5.8f, a0, a0 + kPi * 1.10f, 12);
        dl->PathStroke(col_u32(pal.text_primary), 0, 1.6f);
    } else if (err_here) {
        dl->AddCircleFilled(ImVec2(cx, cy), 5.8f, col_u32(pal.status_err, 0.12f), 16);
        dl->AddCircle(ImVec2(cx, cy), 5.8f, col_u32(pal.status_err, 0.90f), 16, 1.2f);
        dl->AddLine(ImVec2(cx - 2.3f, cy - 2.3f), ImVec2(cx + 2.3f, cy + 2.3f), col_u32(pal.status_err), 1.4f);
        dl->AddLine(ImVec2(cx + 2.3f, cy - 2.3f), ImVec2(cx - 2.3f, cy + 2.3f), col_u32(pal.status_err), 1.4f);
    } else {
        dl->AddCircle(ImVec2(cx, cy), 5.2f, col_u32(pal.border_strong), 16, 1.2f);
    }

    ImGui::Dummy(ImVec2(18.0f, lh));
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::TextColored(done || active ? pal.text_primary : (err_here ? pal.status_err : pal.text_muted), "%s", label);
}

// Flat solid monochrome / semantic progress bar (zero multi-color gradients)
void draw_pipeline_progress_bar(const UiPalette& pal, float progress, bool busy, bool had_error, float t_now) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float bar_w = ImGui::GetContentRegionAvail().x;
    float bar_h = 4.5f;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1(p0.x + bar_w, p0.y + bar_h);

    dl->AddRectFilled(p0, p1, col_u32(pal.bg_subtle), 2.5f);
    dl->AddRect(p0, p1, col_u32(pal.border_subtle), 2.5f, 0, 1.0f);

    float frac = std::clamp(progress, 0.0f, 1.0f);
    float fill_w = std::max(frac > 0.01f ? 6.0f : 0.0f, bar_w * frac);
    if (fill_w > 0.5f) {
        ImVec2 f1(p0.x + fill_w, p1.y);
        ImVec4 fill_col = had_error
            ? pal.status_err
            : ((frac >= 0.98f && !busy) ? pal.status_ok : pal.cta_bg);
        dl->AddRectFilled(p0, f1, col_u32(fill_col), 2.5f);

        if (busy && !had_error) {
            dl->PushClipRect(p0, f1, true);
            float sweep = std::fmod(t_now * 0.85f, 1.35f) - 0.20f;
            float sw = std::max(18.0f, fill_w * 0.22f);
            float sx0 = p0.x + sweep * fill_w;
            dl->AddRectFilled(ImVec2(sx0, p0.y), ImVec2(sx0 + sw, p1.y), col_u32(pal.cta_text, 0.22f), 2.0f);
            dl->PopClipRect();
        }
    }

    ImGui::Dummy(ImVec2(bar_w, bar_h + 2.0f));
}

const char* lock_strength_label(const UiStrings& L, double visual_conf, double edge_hit, bool has_metrics) {
    if (!has_metrics) return L.lock_pending;
    if (visual_conf >= 0.65 || edge_hit >= 0.55) return L.lock_strong;
    if (visual_conf >= 0.35 || edge_hit >= 0.35) return L.lock_medium;
    return L.lock_weak;
}

ImVec4 lock_strength_color(const UiPalette& pal, double visual_conf, double edge_hit, bool has_metrics) {
    if (!has_metrics) return pal.text_muted;
    if (visual_conf >= 0.65 || edge_hit >= 0.55) return pal.status_ok;
    if (visual_conf >= 0.35 || edge_hit >= 0.35) return pal.status_warn;
    return pal.status_err;
}

void draw_spatial_canvas(
    const UiPalette& pal,
    const SpatialMapPreview& pv,
    const UiSnapshot& snap,
    const UiStrings& L,
    UiLang lang,
    UiViewState& state,
    float canvas_w,
    float canvas_h
) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.bg_canvas);
    ImGui::PushStyleColor(ImGuiCol_Border, pal.border_subtle);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##spatial_canvas", ImVec2(canvas_w, canvas_h), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    const float strip_h = 36.0f;
    const float plot_h = std::max(140.0f, canvas_h - strip_h);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1 = ImVec2(p0.x + canvas_w, p0.y + plot_h);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
    float t_now = static_cast<float>(ImGui::GetTime());

    // Advance damped 1550 ms architectural 3D convergence animation on launch or new transform revision
    bool has_tf = pv.has_preview_transform || pv.has_applied_transform;
    if (pv.revision != state.last_preview_rev) {
        if (has_tf) {
            state.snap_anim_t = 0.0f;
            state.intro_fit_started = true;
        }
        state.last_preview_rev = pv.revision;
    } else if (!state.intro_fit_started && has_tf) {
        state.snap_anim_t = 0.0f;
        state.intro_fit_started = true;
    }
    if (state.snap_anim_t < 1.0f) {
        state.snap_anim_t = std::min(1.0f, state.snap_anim_t + dt / 1.55f);
    }
    float fit_u = std::clamp(state.snap_anim_t, 0.0f, 1.0f);

    // Smooth shortest-angle damping for HMD yaw
    if (pv.has_hmd) {
        if (!state.hmd_yaw_init) {
            state.hmd_yaw_smooth = pv.hmd_yaw_rad;
            state.hmd_yaw_init = true;
        } else {
            float diff = std::atan2(std::sin(pv.hmd_yaw_rad - state.hmd_yaw_smooth),
                                    std::cos(pv.hmd_yaw_rad - state.hmd_yaw_smooth));
            float yaw_k = 1.0f - std::exp(-dt * 12.0f);
            state.hmd_yaw_smooth += diff * yaw_k;
        }
    }

    // Active exact 3D RigidTransform for VUT -> Qraw
    RigidTransform target_tf = pv.has_preview_transform ? pv.preview_T_Q_Vraw : pv.applied_T_Q_Vraw;
    const float exact_yaw = has_tf ? static_cast<float>(target_tf.yaw_rad()) : 0.0f;
    const float exact_tx = has_tf ? static_cast<float>(target_tf.t.x) : 0.0f;
    const float exact_ty = has_tf ? static_cast<float>(target_tf.t.y) : 0.0f;
    const float exact_tz = has_tf ? static_cast<float>(target_tf.t.z) : 0.0f;

    // Build unified 3D source arrays (fallback cleanly to XZ if 3D vectors are empty)
    auto get_qp_pts3 = [&]() -> std::vector<Vec3f> {
        if (!pv.qp_points_3d.empty()) return pv.qp_points_3d;
        std::vector<Vec3f> out;
        out.reserve(pv.qp_points_xz.size());
        for (const auto& q : pv.qp_points_xz) out.push_back(Vec3f{q.x, 1.0f, q.z});
        return out;
    };
    auto get_vut_pts3 = [&]() -> std::vector<Vec3f> {
        if (!pv.vut_points_3d.empty()) return pv.vut_points_3d;
        std::vector<Vec3f> out;
        out.reserve(pv.vut_points_xz.size());
        for (const auto& v : pv.vut_points_xz) out.push_back(Vec3f{v.x, 1.0f, v.z});
        return out;
    };
    std::vector<Vec3f> qp_pts3 = get_qp_pts3();
    std::vector<Vec3f> vut_pts3 = get_vut_pts3();

    // Compute VUT cloud centroid in Vraw for radial wave-front convergence cascade
    Vec3f vut_c{0.0f, 1.0f, 0.0f};
    float vut_max_r = 1.0f;
    if (!vut_pts3.empty()) {
        double sx = 0.0, sy = 0.0, sz = 0.0;
        for (const auto& p : vut_pts3) { sx += p.x; sy += p.y; sz += p.z; }
        double inv = 1.0 / static_cast<double>(vut_pts3.size());
        vut_c = Vec3f{static_cast<float>(sx * inv), static_cast<float>(sy * inv), static_cast<float>(sz * inv)};
        for (const auto& p : vut_pts3) {
            float r = std::sqrt((p.x - vut_c.x) * (p.x - vut_c.x) +
                                (p.y - vut_c.y) * (p.y - vut_c.y) +
                                (p.z - vut_c.z) * (p.z - vut_c.z));
            vut_max_r = std::max(vut_max_r, r);
        }
    }

    // Start pose for fitting replay: real unaligned Vraw pose, plus gentle separation if near-identity
    const bool near_ident = (std::abs(exact_yaw) < 0.28f &&
                             std::sqrt(exact_tx * exact_tx + exact_tz * exact_tz) < 0.35f);
    const float start_yaw = near_ident ? (exact_yaw + 0.62f) : 0.0f;
    const float start_tx = near_ident ? (exact_tx + 0.42f) : 0.0f;
    const float start_ty = near_ident ? (exact_ty + 0.32f) : 0.0f;
    const float start_tz = near_ident ? (exact_tz - 0.36f) : 0.0f;

    // Evaluate a VUT 3D point at local convergence parameter loc in [0, 1].
    // CRITICAL INVARIANT: At loc == 1.0f, returns EXACT target_tf.apply(p_V) with 0.000 mm offset.
    auto eval_vut_3d = [&](const Vec3f& p_V, float loc) -> Vec3f {
        if (!has_tf) return p_V;
        if (loc >= 0.9999f) {
            Vec3 ex = target_tf.apply(Vec3{p_V.x, p_V.y, p_V.z});
            return Vec3f{static_cast<float>(ex.x), static_cast<float>(ex.y), static_cast<float>(ex.z)};
        }
        float sp = ease_out_cubic(loc);
        float cyaw = lerpf(start_yaw, exact_yaw, sp);
        float ctx = lerpf(start_tx, exact_tx, sp);
        float cty = lerpf(start_ty, exact_ty, sp);
        float ctz = lerpf(start_tz, exact_tz, sp);
        float c = std::cos(cyaw), s = std::sin(cyaw);
        float wx = c * p_V.x + s * p_V.z + ctx;
        float wy = p_V.y + cty;
        float wz = -s * p_V.x + c * p_V.z + ctz;

        // Restrained mid-flight sweep envelope (strictly 0.0 at loc=0 and loc=1)
        float env = std::sin(kPi * loc) * (1.0f - loc);
        float dx = p_V.x - vut_c.x;
        float dz = p_V.z - vut_c.z;
        wx += (-dz * 0.14f + dx * 0.09f) * env;
        wy += (0.28f + 0.10f * std::sin(dx * 1.6f + dz * 1.5f)) * env;
        wz += (dx * 0.14f + dz * 0.09f) * env;
        return Vec3f{wx, wy, wz};
    };

    auto point_delay = [&](const Vec3f& p_V) -> float {
        float r = std::sqrt((p_V.x - vut_c.x) * (p_V.x - vut_c.x) +
                            (p_V.z - vut_c.z) * (p_V.z - vut_c.z));
        return std::clamp(r / std::max(0.5f, vut_max_r), 0.0f, 1.0f) * 0.24f;
    };

    // Compute 3D bounding box of the EXACT settled scene so the 3D camera stays rock-steady
    float min_x = 1e6f, max_x = -1e6f;
    float min_y = 1e6f, max_y = -1e6f;
    float min_z = 1e6f, max_z = -1e6f;
    auto expand3 = [&](float x, float y, float z) {
        min_x = std::min(min_x, x); max_x = std::max(max_x, x);
        min_y = std::min(min_y, y); max_y = std::max(max_y, y);
        min_z = std::min(min_z, z); max_z = std::max(max_z, z);
    };
    for (const auto& p : qp_pts3) expand3(p.x, p.y, p.z);
    for (const auto& p : vut_pts3) {
        Vec3f q = eval_vut_3d(p, 1.0f);
        expand3(q.x, q.y, q.z);
    }
    if (pv.has_hmd) expand3(pv.hmd_pos_3d.x, pv.hmd_pos_3d.y, pv.hmd_pos_3d.z);
    for (const auto& tr : pv.trackers) {
        if (!tr.valid) continue;
        Vec3f tp = eval_vut_3d(Vec3f{static_cast<float>(tr.pos_Vraw.x),
                                     static_cast<float>(tr.pos_Vraw.y),
                                     static_cast<float>(tr.pos_Vraw.z)}, 1.0f);
        expand3(tp.x, tp.y, tp.z);
    }
    if (min_x > max_x) {
        min_x = -2.0f; max_x = 2.0f;
        min_y = 0.0f;  max_y = 2.2f;
        min_z = -2.0f; max_z = 2.0f;
    }

    float floor_y = std::clamp(min_y - 0.05f, -0.5f, 0.8f);
    float target_cx = 0.5f * (min_x + max_x);
    float target_cy = 0.5f * (min_y + max_y);
    float target_cz = 0.5f * (min_z + max_z);
    float span_r = 0.5f * std::sqrt(
        (max_x - min_x) * (max_x - min_x) +
        (max_y - min_y) * (max_y - min_y) +
        (max_z - min_z) * (max_z - min_z)
    );
    float target_radius = std::clamp(span_r * 1.12f, 1.5f, 6.5f);

    if (!state.cam_initialized) {
        state.view_cx = target_cx;
        state.view_cy = target_cy;
        state.view_cz = target_cz;
        state.view_radius = target_radius;
        state.cam_initialized = true;
    } else {
        float cam_k = 1.0f - std::exp(-dt * 7.5f);
        state.view_cx += (target_cx - state.view_cx) * cam_k;
        state.view_cy += (target_cy - state.view_cy) * cam_k;
        state.view_cz += (target_cz - state.view_cz) * cam_k;
        state.view_radius += (target_radius - state.view_radius) * cam_k;
    }

    // Reserve interactive 3D orbit area (top-right pills render after and take click priority)
    ImGui::SetCursorScreenPos(p0);
    ImGui::InvisibleButton("##canvas_3d_orbit", ImVec2(canvas_w, plot_h));
    ImGui::SetItemAllowOverlap();
    bool canvas_hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f)) {
        ImVec2 delta = ImGui::GetIO().MouseDelta;
        state.cam_yaw_rad -= delta.x * 0.0085f;
        state.cam_pitch_rad = std::clamp(state.cam_pitch_rad + delta.y * 0.0075f, 0.12f, 1.48f);
        state.cam_user_orbited = true;
    }
    if (canvas_hovered) {
        float wheel = ImGui::GetIO().MouseWheel;
        if (std::abs(wheel) > 0.001f) {
            state.cam_zoom = std::clamp(state.cam_zoom * std::pow(1.12f, wheel), 0.55f, 2.4f);
            state.cam_user_orbited = true;
        }
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            state.cam_yaw_rad = 0.62f;
            state.cam_pitch_rad = 0.50f;
            state.cam_zoom = 1.0f;
            state.cam_user_orbited = false;
        }
    }

    // 3D Perspective Orbit Camera basis (restrained architectural drift unless user orbited)
    float auto_yaw_drift = 0.0f;
    if (!state.cam_user_orbited) {
        if (snap.busy) auto_yaw_drift = t_now * 0.24f;
        else if (fit_u < 0.99f) auto_yaw_drift = (1.0f - ease_out_cubic(fit_u)) * -0.20f + std::sin(t_now * 0.30f) * 0.04f;
        else auto_yaw_drift = std::sin(t_now * 0.30f) * 0.05f;
    }
    const float cam_yaw = state.cam_yaw_rad + auto_yaw_drift;
    const float cam_pitch = std::clamp(state.cam_pitch_rad, 0.12f, 1.48f);
    const float cam_dist = std::max(state.view_radius * 2.45f, 3.2f) / std::clamp(state.cam_zoom, 0.55f, 2.4f);

    const float sy_c = std::sin(cam_yaw), cy_c = std::cos(cam_yaw);
    const float sp_c = std::sin(cam_pitch), cp_c = std::cos(cam_pitch);
    const Vec3f cam_pos{
        state.view_cx + cam_dist * sy_c * cp_c,
        state.view_cy + cam_dist * sp_c,
        state.view_cz + cam_dist * cy_c * cp_c
    };
    const Vec3f cam_fwd{-sy_c * cp_c, -sp_c, -cy_c * cp_c};
    const Vec3f cam_right{cy_c, 0.0f, -sy_c};
    const Vec3f cam_up{-sy_c * sp_c, cp_c, -cy_c * sp_c};

    const ImVec2 center(p0.x + canvas_w * 0.5f, p0.y + plot_h * 0.52f);
    const float focal = std::min(canvas_w, plot_h) * 1.18f;

    struct Proj3D {
        ImVec2 s;
        float depth;
        float scale;
        bool ok;
    };
    auto project3 = [&](float wx, float wy, float wz) -> Proj3D {
        float dx = wx - cam_pos.x;
        float dy = wy - cam_pos.y;
        float dz = wz - cam_pos.z;
        float cz = dx * cam_fwd.x + dy * cam_fwd.y + dz * cam_fwd.z;
        if (cz <= 0.18f) return Proj3D{{0.0f, 0.0f}, cz, 0.0f, false};
        float cx = dx * cam_right.x + dy * cam_right.y + dz * cam_right.z;
        float cy = dx * cam_up.x + dy * cam_up.y + dz * cam_up.z;
        float inv = focal / cz;
        return Proj3D{ImVec2(center.x + cx * inv, center.y - cy * inv), cz, inv, true};
    };

    dl->PushClipRect(p0, p1, true);

    // Layer 1: Crisp Architectural 3D Floor Plane Hairline Grid + Spatial Datum Axes (X / Z / Y Plumb)
    const float datum_x = state.view_cx;
    const float datum_z = state.view_cz;
    {
        const float grid_r = std::clamp(std::ceil(state.view_radius * 1.35f), 2.5f, 5.0f);
        const float gx_c = std::round(datum_x * 2.0f) * 0.5f;
        const float gz_c = std::round(datum_z * 2.0f) * 0.5f;
        const int half_n = static_cast<int>(grid_r * 2.0f);

        for (int i = -half_n; i <= half_n; ++i) {
            float off = static_cast<float>(i) * 0.5f;
            float fade = std::clamp(1.0f - std::abs(off) / (grid_r + 0.6f), 0.20f, 1.0f);
            bool major = (i % 2 == 0);
            ImU32 col = col_u32(major ? pal.grid_major : pal.grid_minor, fade);

            Proj3D a1 = project3(gx_c + off, floor_y, gz_c - grid_r);
            Proj3D b1 = project3(gx_c + off, floor_y, gz_c + grid_r);
            if (a1.ok && b1.ok) dl->AddLine(a1.s, b1.s, col, 1.0f);

            Proj3D a2 = project3(gx_c - grid_r, floor_y, gz_c + off);
            Proj3D b2 = project3(gx_c + grid_r, floor_y, gz_c + off);
            if (a2.ok && b2.ok) dl->AddLine(a2.s, b2.s, col, 1.0f);
        }

        // Principal X & Z dashed spatial datum axes passing through the room alignment center
        const float axis_r = grid_r * 0.96f;
        const ImU32 x_axis_col = col_u32(pal.axis_x, 0.44f);
        const ImU32 z_axis_col = col_u32(pal.cloud_headset, 0.44f);
        Proj3D dx0 = project3(datum_x - axis_r, floor_y, datum_z);
        Proj3D dx1 = project3(datum_x + axis_r, floor_y, datum_z);
        if (dx0.ok && dx1.ok) {
            draw_dashed_line_1px(dl, dx0.s, dx1.s, 6.0f, 4.0f, x_axis_col);
            dl->AddText(ImVec2(dx1.s.x + 4.0f, dx1.s.y - 6.0f), col_u32(pal.axis_x, 0.72f), "X");
        }
        Proj3D dz0 = project3(datum_x, floor_y, datum_z - axis_r);
        Proj3D dz1 = project3(datum_x, floor_y, datum_z + axis_r);
        if (dz0.ok && dz1.ok) {
            draw_dashed_line_1px(dl, dz0.s, dz1.s, 6.0f, 4.0f, z_axis_col);
            dl->AddText(ImVec2(dz1.s.x + 4.0f, dz1.s.y - 6.0f), col_u32(pal.cloud_headset, 0.72f), "Z");
        }

        // Crisp 1.0 m tick marks along principal X and Z datum axes
        const int max_tick = std::max(1, static_cast<int>(std::floor(axis_r)));
        for (int ti = -max_tick; ti <= max_tick; ++ti) {
            if (ti == 0) continue;
            float tf = static_cast<float>(ti);
            Proj3D xt0 = project3(datum_x + tf, floor_y, datum_z - 0.06f);
            Proj3D xt1 = project3(datum_x + tf, floor_y, datum_z + 0.06f);
            if (xt0.ok && xt1.ok) dl->AddLine(xt0.s, xt1.s, x_axis_col, 1.0f);

            Proj3D zt0 = project3(datum_x - 0.06f, floor_y, datum_z + tf);
            Proj3D zt1 = project3(datum_x + 0.06f, floor_y, datum_z + tf);
            if (zt0.ok && zt1.ok) dl->AddLine(zt0.s, zt1.s, z_axis_col, 1.0f);
        }

        // Subtle vertical Y plumb datum line at the room alignment center
        const float plumb_top_y = std::max(floor_y + 1.6f, max_y + 0.15f);
        Proj3D dy0 = project3(datum_x, floor_y, datum_z);
        Proj3D dy1 = project3(datum_x, plumb_top_y, datum_z);
        if (dy0.ok && dy1.ok) {
            draw_dashed_line_1px(dl, dy0.s, dy1.s, 4.0f, 4.0f, col_u32(pal.border_strong, 0.78f));
            draw_crosshair_plus(dl, dy0.s, 5.0f, col_u32(pal.text_secondary, 0.78f));
            dl->AddLine(ImVec2(dy1.s.x - 3.0f, dy1.s.y), ImVec2(dy1.s.x + 3.0f, dy1.s.y), col_u32(pal.border_strong, 0.85f), 1.0f);
            dl->AddText(ImVec2(dy1.s.x + 4.0f, dy1.s.y - 6.0f), col_u32(pal.text_muted, 0.80f), "Y");
        }

        // World-origin (0, floor_y, 0) drafting crosshair when distinct from datum center
        if (std::hypot(datum_x, datum_z) > 0.25f) {
            Proj3D ox0 = project3(-0.24f, floor_y, 0.0f);
            Proj3D ox1 = project3( 0.24f, floor_y, 0.0f);
            Proj3D oz0 = project3(0.0f, floor_y, -0.24f);
            Proj3D oz1 = project3(0.0f, floor_y,  0.24f);
            ImU32 cross_col = col_u32(pal.border_strong, 0.80f);
            if (ox0.ok && ox1.ok) dl->AddLine(ox0.s, ox1.s, cross_col, 1.0f);
            if (oz0.ok && oz1.ok) dl->AddLine(oz0.s, oz1.s, cross_col, 1.0f);
        }
    }

    // Layer 2: Crisp 1px 3D Floor Footprints (Quest Pro & VUT on floor_y, zero glow)
    auto draw_3d_floor_hull = [&](const std::vector<Vec2f>& hull, bool apply_vut_tf, const ImVec4& col, float line_alpha) {
        if (hull.size() < 3) return;
        ImVec2 pts[128];
        int n = 0;
        for (size_t i = 0; i < hull.size() && n < 128; ++i) {
            Vec3f wp{hull[i].x, floor_y, hull[i].z};
            if (apply_vut_tf) {
                Vec3f tr = eval_vut_3d(wp, fit_u);
                wp.x = tr.x;
                wp.z = tr.z;
            }
            Proj3D pr = project3(wp.x, floor_y, wp.z);
            if (!pr.ok) return;
            pts[n++] = pr.s;
        }
        if (n >= 3) {
            dl->AddConvexPolyFilled(pts, n, col_u32(col, 0.055f));
            dl->AddPolyline(pts, n, col_u32(col, line_alpha), ImDrawFlags_Closed, 1.0f);
        }
    };
    draw_3d_floor_hull(pv.vut_hull_xz, true, pal.cloud_tracker, has_tf ? 0.72f : 0.58f);
    draw_3d_floor_hull(pv.qp_hull_xz, false, pal.cloud_headset, 0.76f);

    // Layer 3: Single Crisp 1px Expanding Lock-In Ring on Floor Plane (0.74 < fit_u < 0.99)
    if (has_tf && fit_u > 0.74f && fit_u < 0.99f) {
        float wf = (fit_u - 0.74f) / 0.25f;
        float ring_r = 0.25f + ease_out_cubic(wf) * (state.view_radius * 1.08f);
        float fade = (1.0f - wf) * (1.0f - wf);
        if (fade > 0.02f) {
            ImVec2 ring_pts[48];
            bool ok_ring = true;
            for (int k = 0; k < 48; ++k) {
                float ang = static_cast<float>(k) * (2.0f * kPi / 48.0f);
                Proj3D pr = project3(state.view_cx + std::cos(ang) * ring_r, floor_y + 0.02f,
                                     state.view_cz + std::sin(ang) * ring_r);
                if (!pr.ok) { ok_ring = false; break; }
                ring_pts[k] = pr.s;
            }
            if (ok_ring) {
                dl->AddPolyline(ring_pts, 48, col_u32(pal.cloud_lock, 0.78f * fade), ImDrawFlags_Closed, 1.0f);
            }
        }
    }

    // Layer 4: Clean 1px Horizontal 3D Scan Plane when busy (continuous linear sweep)
    float scan_y = floor_y - 10.0f;
    if (snap.busy) {
        float y_span = std::max(1.8f, max_y - floor_y);
        float saw = std::fmod(t_now * 0.45f, 2.0f);
        float linear_u = (saw <= 1.0f) ? saw : (2.0f - saw);
        scan_y = floor_y + linear_u * y_span;
        float sr = std::clamp(state.view_radius * 0.95f, 1.4f, 3.6f);
        Proj3D c0 = project3(state.view_cx - sr, scan_y, state.view_cz - sr);
        Proj3D c1 = project3(state.view_cx + sr, scan_y, state.view_cz - sr);
        Proj3D c2 = project3(state.view_cx + sr, scan_y, state.view_cz + sr);
        Proj3D c3 = project3(state.view_cx - sr, scan_y, state.view_cz + sr);
        if (c0.ok && c1.ok && c2.ok && c3.ok) {
            ImVec2 quad[4] = {c0.s, c1.s, c2.s, c3.s};
            dl->AddConvexPolyFilled(quad, 4, col_u32(pal.cloud_headset, 0.045f));
            dl->AddPolyline(quad, 4, col_u32(pal.cloud_headset, 0.62f), ImDrawFlags_Closed, 1.0f);
        }
    }

    // Layer 5: Crisp 1px Convergence Drafting Trails & 1px 3D Bezier Correspondence Arcs (fit_u < 1.0)
    if (has_tf && fit_u > 0.02f && fit_u < 0.99f) {
        const size_t stride = std::max<size_t>(1, vut_pts3.size() / 90);
        for (size_t i = 0; i < vut_pts3.size(); i += stride) {
            const Vec3f& pv3 = vut_pts3[i];
            float dly = point_delay(pv3);
            float loc = std::clamp((fit_u - dly) / (1.0f - dly), 0.0f, 1.0f);
            if (loc <= 0.02f || loc >= 0.97f) continue;
            float loc_prev = std::max(0.0f, loc - 0.09f);
            Vec3f cur_w = eval_vut_3d(pv3, loc);
            Vec3f prev_w = eval_vut_3d(pv3, loc_prev);
            Proj3D p_cur = project3(cur_w.x, cur_w.y, cur_w.z);
            Proj3D p_prv = project3(prev_w.x, prev_w.y, prev_w.z);
            if (p_cur.ok && p_prv.ok) {
                float ta = 0.52f * std::sin(kPi * loc);
                dl->AddLine(p_prv.s, p_cur.s, col_u32(pal.cloud_tracker, ta), 1.0f);
            }
        }

        if (fit_u > 0.10f && !qp_pts3.empty() && !vut_pts3.empty()) {
            const int max_arcs = 20;
            const size_t v_step = std::max<size_t>(1, vut_pts3.size() / static_cast<size_t>(max_arcs));
            float arc_env = std::sin(kPi * std::clamp((fit_u - 0.10f) / 0.88f, 0.0f, 1.0f));
            for (size_t i = 0, drawn = 0; i < vut_pts3.size() && drawn < static_cast<size_t>(max_arcs); i += v_step) {
                const Vec3f& pv3 = vut_pts3[i];
                Vec3f ex_w = eval_vut_3d(pv3, 1.0f);
                float best_d2 = 0.45f * 0.45f;
                int best_q = -1;
                for (size_t qi = 0; qi < qp_pts3.size(); ++qi) {
                    float dx = qp_pts3[qi].x - ex_w.x;
                    float dy = qp_pts3[qi].y - ex_w.y;
                    float dz = qp_pts3[qi].z - ex_w.z;
                    float d2 = dx * dx + dy * dy + dz * dz;
                    if (d2 < best_d2) { best_d2 = d2; best_q = static_cast<int>(qi); }
                }
                if (best_q < 0) continue;
                ++drawn;

                float dly = point_delay(pv3);
                float loc = std::clamp((fit_u - dly) / (1.0f - dly), 0.0f, 1.0f);
                Vec3f a_w = eval_vut_3d(pv3, loc);
                Vec3f b_w = qp_pts3[static_cast<size_t>(best_q)];
                Vec3f mid_w{
                    0.5f * (a_w.x + b_w.x),
                    0.5f * (a_w.y + b_w.y) + 0.28f * (1.0f - loc),
                    0.5f * (a_w.z + b_w.z)
                };

                Proj3D pa = project3(a_w.x, a_w.y, a_w.z);
                Proj3D pm = project3(mid_w.x, mid_w.y, mid_w.z);
                Proj3D pb = project3(b_w.x, b_w.y, b_w.z);
                if (!pa.ok || !pm.ok || !pb.ok) continue;

                // Direct 1px dashed alignment guide line from moving VUT anchor to exact target + 4px '+' target crosshair
                draw_dashed_line_1px(dl, pa.s, pb.s, 4.0f, 3.5f, col_u32(pal.text_muted, 0.48f * arc_env));
                draw_crosshair_plus(dl, pb.s, 4.0f, col_u32(pal.cloud_lock, 0.85f * arc_env));

                ImVec2 curve[9];
                for (int k = 0; k <= 8; ++k) {
                    float u = static_cast<float>(k) / 8.0f;
                    float omt = 1.0f - u;
                    curve[k] = ImVec2(
                        omt * omt * pa.s.x + 2.0f * omt * u * pm.s.x + u * u * pb.s.x,
                        omt * omt * pa.s.y + 2.0f * omt * u * pm.s.y + u * u * pb.s.y
                    );
                }
                dl->AddPolyline(curve, 9, col_u32(pal.cloud_lock, 0.62f * arc_env), 0, 1.0f);

                float spark_u = std::fmod(fit_u * 2.0f + static_cast<float>(drawn) * 0.17f, 1.0f);
                float omt = 1.0f - spark_u;
                ImVec2 sp(
                    omt * omt * pa.s.x + 2.0f * omt * spark_u * pm.s.x + spark_u * spark_u * pb.s.x,
                    omt * omt * pa.s.y + 2.0f * omt * spark_u * pm.s.y + spark_u * spark_u * pb.s.y
                );
                dl->AddCircleFilled(sp, 1.7f, col_u32(pal.cloud_lock, 0.95f * arc_env), 8);
            }
        }
    }

    // Layer 6: True Depth-Sorted Dual-SLAM 3D Point-Cloud Matrices (razor-sharp solid dots, zero bokeh halo)
    struct PointSprite3D {
        ImVec2 s;
        float depth;
        float radius;
        uint8_t kind;  // 0 = Headset, 1 = Tracker
        float alpha;
        float hot;     // 0..1 scan/lock highlight
    };
    std::vector<PointSprite3D> sprites;
    sprites.reserve(qp_pts3.size() + vut_pts3.size());

    const float near_d = std::max(0.8f, cam_dist - state.view_radius * 1.2f);
    const float far_d = cam_dist + state.view_radius * 1.5f;
    const float inv_d_span = 1.0f / std::max(0.5f, far_d - near_d);

    auto push_cloud_point = [&](const Vec3f& wp, uint8_t kind, float extra_hot) {
        Proj3D pr = project3(wp.x, wp.y, wp.z);
        if (!pr.ok) return;
        float depth_norm = std::clamp((pr.depth - near_d) * inv_d_span, 0.0f, 1.0f);
        float atten = 1.0f - 0.56f * depth_norm;
        float r_px = std::clamp(pr.scale * 0.0120f, 1.25f, 2.75f);
        float scan_hit = snap.busy ? std::clamp(1.0f - std::abs(wp.y - scan_y) / 0.20f, 0.0f, 1.0f) : 0.0f;
        float hot_f = std::clamp(std::max(extra_hot, scan_hit), 0.0f, 1.0f);
        sprites.push_back(PointSprite3D{
            pr.s,
            pr.depth,
            r_px + hot_f * 0.55f,
            kind,
            std::clamp(0.38f + 0.54f * atten + 0.08f * hot_f, 0.28f, 0.96f),
            hot_f
        });
    };

    for (const auto& p : qp_pts3) {
        push_cloud_point(p, 0, 0.0f);
    }
    for (const auto& p : vut_pts3) {
        float dly = point_delay(p);
        float loc = has_tf ? std::clamp((fit_u - dly) / (1.0f - dly), 0.0f, 1.0f) : 1.0f;
        Vec3f wp = eval_vut_3d(p, loc);
        float lock_flash = (has_tf && loc > 0.86f && fit_u < 0.99f)
            ? std::sin(kPi * ((loc - 0.86f) / 0.14f)) * 0.65f
            : 0.0f;
        push_cloud_point(wp, 1, lock_flash);
    }

    std::sort(sprites.begin(), sprites.end(), [](const PointSprite3D& a, const PointSprite3D& b) {
        return a.depth > b.depth;
    });

    for (const auto& sp : sprites) {
        ImVec4 base = (sp.kind == 0) ? pal.cloud_headset : pal.cloud_tracker;
        if (sp.hot > 0.05f) {
            base = lerp_col(base, pal.cloud_lock, sp.hot * 0.65f);
        }
        dl->AddCircleFilled(sp.s, sp.radius, col_u32(base, sp.alpha), 6);
    }

    // Layer 7: Crisp Architectural Visual-Lock 3D Landmarks + Floor Plumb Guides & '+' Crosshairs
    if ((snap.stage == AlignmentStage::VisualLock ||
         snap.stage == AlignmentStage::PreviewReady ||
         snap.stage == AlignmentStage::Applied) &&
        (!pv.lock_clusters_3d.empty() || !pv.lock_clusters_xz.empty())) {
        size_t n_cl = !pv.lock_clusters_3d.empty() ? pv.lock_clusters_3d.size() : pv.lock_clusters_xz.size();
        for (size_t idx = 0; idx < n_cl; ++idx) {
            Vec3f cw = !pv.lock_clusters_3d.empty()
                ? pv.lock_clusters_3d[idx]
                : Vec3f{pv.lock_clusters_xz[idx].x, 1.15f, pv.lock_clusters_xz[idx].z};
            Proj3D pr = project3(cw.x, cw.y, cw.z);
            if (!pr.ok) continue;
            // Subtle 1px vertical plumb guide line dropping to floor_y with crisp 4px '+' floor alignment crosshair
            Proj3D pf = project3(cw.x, floor_y, cw.z);
            if (pf.ok) {
                draw_dashed_line_1px(dl, pf.s, pr.s, 3.5f, 3.0f, col_u32(pal.cloud_lock, 0.36f));
                draw_crosshair_plus(dl, pf.s, 3.5f, col_u32(pal.cloud_lock, 0.62f));
            }
            dl->AddCircle(pr.s, 5.5f, col_u32(pal.cloud_lock, 0.72f), 16, 1.0f);
            draw_crosshair_plus(dl, pr.s, 4.0f, col_u32(pal.cloud_lock, 0.80f));
            dl->AddCircleFilled(pr.s, 2.2f, col_u32(pal.cloud_lock, 0.96f), 10);
        }
    }

    // Layer 8: Live 3D HMD Beacon + 3D Camera Frustum Pyramid + Floor Plumb Guide & Crosshair
    if (pv.has_hmd) {
        Vec3f hw = (std::abs(pv.hmd_pos_3d.y) > 1e-4f || std::abs(pv.hmd_pos_3d.x) > 1e-4f || std::abs(pv.hmd_pos_3d.z) > 1e-4f)
            ? pv.hmd_pos_3d
            : Vec3f{pv.hmd_pos_xz.x, 1.55f, pv.hmd_pos_xz.z};
        Proj3D hp = project3(hw.x, hw.y, hw.z);
        Proj3D hf = project3(hw.x, floor_y, hw.z);
        if (hp.ok) {
            if (hf.ok) {
                draw_dashed_line_1px(dl, hf.s, hp.s, 4.0f, 3.0f, col_u32(pal.cloud_headset, 0.45f));
                dl->AddCircle(hf.s, 4.5f, col_u32(pal.cloud_headset, 0.55f), 16, 1.0f);
                draw_crosshair_plus(dl, hf.s, 4.0f, col_u32(pal.cloud_headset, 0.75f));
            }

            // 3D FOV camera frustum pyramid pointing along smooth HMD yaw & pitch
            float hy = state.hmd_yaw_smooth;
            float hpitch = pv.hmd_pitch_rad;
            float ch = std::cos(hy), sh = std::sin(hy);
            float cp = std::cos(hpitch), sp = std::sin(hpitch);
            Vec3f fdir{-sh * cp, sp, -ch * cp};
            Vec3f rdir{ch, 0.0f, -sh};
            Vec3f udir{sh * sp, cp, ch * sp};
            const float flen = 0.72f;
            const float fw = 0.42f;
            const float fh = 0.28f;
            Vec3f fc{hw.x + fdir.x * flen, hw.y + fdir.y * flen, hw.z + fdir.z * flen};
            Vec3f corners[4] = {
                {fc.x - rdir.x * fw + udir.x * fh, fc.y - rdir.y * fw + udir.y * fh, fc.z - rdir.z * fw + udir.z * fh},
                {fc.x + rdir.x * fw + udir.x * fh, fc.y + rdir.y * fw + udir.y * fh, fc.z + rdir.z * fw + udir.z * fh},
                {fc.x + rdir.x * fw - udir.x * fh, fc.y + rdir.y * fw - udir.y * fh, fc.z + rdir.z * fw - udir.z * fh},
                {fc.x - rdir.x * fw - udir.x * fh, fc.y - rdir.y * fw - udir.y * fh, fc.z - rdir.z * fw - udir.z * fh},
            };
            Proj3D pc[4];
            bool all_ok = true;
            for (int k = 0; k < 4; ++k) {
                pc[k] = project3(corners[k].x, corners[k].y, corners[k].z);
                if (!pc[k].ok) all_ok = false;
            }
            if (all_ok) {
                ImVec2 fquad[4] = {pc[0].s, pc[1].s, pc[2].s, pc[3].s};
                dl->AddConvexPolyFilled(fquad, 4, col_u32(pal.cloud_headset, snap.busy ? 0.10f : 0.06f));
                for (int k = 0; k < 4; ++k) {
                    dl->AddLine(hp.s, pc[k].s, col_u32(pal.cloud_headset, 0.58f), 1.0f);
                }
                dl->AddPolyline(fquad, 4, col_u32(pal.cloud_headset, 0.72f), ImDrawFlags_Closed, 1.0f);
            }

            dl->AddCircleFilled(hp.s, 4.4f, col_u32(pal.cloud_hmd, 1.0f), 16);
            dl->AddCircle(hp.s, 6.8f, col_u32(pal.cloud_headset, 0.90f), 18, 1.25f);
        }
    }

    // Layer 9: Live 3D VUT Trackers (pre-align ghost -> crisp 1px flow -> exact 3D Emerald beacon + floor drop-line)
    for (const auto& tr : pv.trackers) {
        if (!tr.valid) continue;
        Vec3f raw_w{static_cast<float>(tr.pos_Vraw.x), static_cast<float>(tr.pos_Vraw.y), static_cast<float>(tr.pos_Vraw.z)};
        Proj3D ghost_pr = project3(raw_w.x, raw_w.y, raw_w.z);
        if (has_tf) {
            Vec3f cur_w = eval_vut_3d(raw_w, fit_u);
            Proj3D cur_pr = project3(cur_w.x, cur_w.y, cur_w.z);
            Proj3D flr_pr = project3(cur_w.x, floor_y, cur_w.z);
            if (!cur_pr.ok) continue;

            if (flr_pr.ok) {
                draw_dashed_line_1px(dl, flr_pr.s, cur_pr.s, 3.5f, 3.0f, col_u32(pal.cloud_lock, 0.48f));
                draw_crosshair_plus(dl, flr_pr.s, 4.0f, col_u32(pal.cloud_lock, 0.78f));

                // Subtle 1px orthogonal floor projection guides from tracker floor pin to principal X & Z datum axes
                Proj3D proj_on_x = project3(cur_w.x, floor_y, datum_z);
                Proj3D proj_on_z = project3(datum_x, floor_y, cur_w.z);
                if (proj_on_x.ok) {
                    draw_dashed_line_1px(dl, flr_pr.s, proj_on_x.s, 3.0f, 3.5f, col_u32(pal.cloud_lock, 0.30f));
                    draw_crosshair_plus(dl, proj_on_x.s, 2.5f, col_u32(pal.axis_x, 0.65f));
                }
                if (proj_on_z.ok) {
                    draw_dashed_line_1px(dl, flr_pr.s, proj_on_z.s, 3.0f, 3.5f, col_u32(pal.cloud_lock, 0.30f));
                    draw_crosshair_plus(dl, proj_on_z.s, 2.5f, col_u32(pal.cloud_headset, 0.65f));
                }
            }
            if ((pv.has_preview_transform || fit_u < 0.99f) && ghost_pr.ok) {
                dl->AddCircle(ghost_pr.s, 4.2f, col_u32(pal.cloud_tracker, 0.72f), 14, 1.15f);
                dl->AddCircleFilled(ghost_pr.s, 1.5f, col_u32(pal.cloud_tracker, 0.65f), 8);
                draw_animated_flow_line(
                    dl, ghost_pr.s, cur_pr.s, t_now, 5.5f, 4.5f,
                    col_u32(pal.cloud_lock, 0.65f),
                    col_u32(pal.cloud_lock, 0.95f)
                );
            }
            dl->AddCircleFilled(cur_pr.s, 4.4f, col_u32(pal.cloud_lock, 1.0f), 16);
            dl->AddCircle(cur_pr.s, 6.8f, col_u32(pal.cloud_lock, 0.75f), 18, 1.15f);
            dl->AddCircleFilled(cur_pr.s, 1.6f, col_u32(pal.bg_card, 1.0f), 8);
        } else if (ghost_pr.ok) {
            Proj3D flr_pr = project3(raw_w.x, floor_y, raw_w.z);
            if (flr_pr.ok) {
                draw_dashed_line_1px(dl, flr_pr.s, ghost_pr.s, 3.5f, 3.0f, col_u32(pal.cloud_tracker, 0.45f));
                draw_crosshair_plus(dl, flr_pr.s, 3.5f, col_u32(pal.cloud_tracker, 0.70f));
            }
            dl->AddCircleFilled(ghost_pr.s, 4.2f, col_u32(pal.cloud_tracker, 0.95f), 14);
            dl->AddCircleFilled(ghost_pr.s, 1.5f, col_u32(pal.bg_card, 1.0f), 8);
        }
    }

    // Empty-state hint when neither room cloud is loaded yet
    if (qp_pts3.empty() && vut_pts3.empty()) {
        ImVec2 ts = ImGui::CalcTextSize(L.canvas_empty_hint);
        dl->AddText(ImVec2(center.x - ts.x * 0.5f, center.y - ts.y * 0.5f),
                    col_u32(pal.text_muted), L.canvas_empty_hint);
    }

    // Top-left crisp flat legend pill
    {
        const char* leg_labels[3] = {L.legend_headset_room, L.legend_tracker_room, L.legend_trackers};
        const ImU32 leg_cols[3] = {
            col_u32(pal.cloud_headset),
            col_u32(pal.cloud_tracker),
            col_u32(pal.cloud_lock),
        };
        float total_leg_w = 16.0f;
        for (int li = 0; li < 3; ++li) {
            total_leg_w += 11.0f + ImGui::CalcTextSize(leg_labels[li]).x + (li < 2 ? 12.0f : 0.0f);
        }
        ImVec2 lp0(p0.x + 10.0f, p0.y + 10.0f);
        ImVec2 lp1(lp0.x + total_leg_w, lp0.y + 24.0f);
        dl->AddRectFilled(lp0, lp1, col_u32(pal.pill_bg), 12.0f);
        dl->AddRect(lp0, lp1, col_u32(pal.border_subtle), 12.0f, 0, 1.0f);

        float lx = lp0.x + 9.0f;
        float ly = lp0.y + 4.0f;
        for (int li = 0; li < 3; ++li) {
            dl->AddCircleFilled(ImVec2(lx + 3.2f, lp0.y + 12.0f), 3.0f, leg_cols[li], 10);
            dl->AddText(ImVec2(lx + 10.0f, ly), col_u32(pal.text_primary), leg_labels[li]);
            lx += 11.0f + ImGui::CalcTextSize(leg_labels[li]).x + 12.0f;
        }
    }

    // Bottom-right live rotating 3D orientation triad gizmo (X / Y / Z)
    {
        ImVec2 g0(p1.x - 30.0f, p1.y - 28.0f);
        const float glen = 15.0f;
        auto draw_axis = [&](const Vec3f& axis, ImU32 col, const char* lbl) {
            float sx = axis.x * cam_right.x + axis.y * cam_right.y + axis.z * cam_right.z;
            float sy = -(axis.x * cam_up.x + axis.y * cam_up.y + axis.z * cam_up.z);
            ImVec2 g1(g0.x + sx * glen, g0.y + sy * glen);
            dl->AddLine(g0, g1, col, 1.35f);
            dl->AddCircleFilled(g1, 1.8f, col, 8);
            dl->AddText(ImVec2(g1.x + (sx >= 0.0f ? 2.5f : -8.5f), g1.y - 6.0f), col, lbl);
        };
        dl->AddCircleFilled(g0, 20.0f, col_u32(pal.pill_bg), 24);
        dl->AddCircle(g0, 20.0f, col_u32(pal.border_subtle), 24, 1.0f);
        draw_axis(Vec3f{1.0f, 0.0f, 0.0f}, col_u32(pal.axis_x), "X");
        draw_axis(Vec3f{0.0f, 1.0f, 0.0f}, col_u32(pal.cloud_lock), "Y");
        draw_axis(Vec3f{0.0f, 0.0f, 1.0f}, col_u32(pal.cloud_headset), "Z");
    }

    // Bottom-left subtle 3D orbit hint + crisp 1.0 m architectural scale tick bar along bottom margin
    {
        const char* orbit_hint = pick_lang(lang,
            "3D Point Cloud  |  Drag to orbit, scroll to zoom",
            "三维点阵  |  拖拽旋转视角，滚轮缩放",
            "3D点群  |  ドラッグで回転・スクロールで拡大",
            "3D 포인트 클라우드  |  드래그로 회전, 스크롤로 확대");
        ImVec2 hint_sz = ImGui::CalcTextSize(orbit_hint);
        dl->AddText(ImVec2(p0.x + 12.0f, p1.y - 21.0f), col_u32(pal.text_muted), orbit_hint);

        // 1.0 m metric architectural scale tick bar placed cleanly to the left of the orientation triad
        float meter_px = std::clamp(focal / std::max(0.5f, cam_dist), 36.0f, 128.0f);
        float sb_x1 = p1.x - 62.0f;
        float sb_x0 = sb_x1 - meter_px;
        if (sb_x0 > p0.x + 12.0f + hint_sz.x + 18.0f) {
            float sb_y = p1.y - 12.0f;
            ImU32 sb_col = col_u32(pal.text_muted, 0.85f);
            dl->AddLine(ImVec2(sb_x0, sb_y), ImVec2(sb_x1, sb_y), sb_col, 1.0f);
            dl->AddLine(ImVec2(sb_x0, sb_y - 4.0f), ImVec2(sb_x0, sb_y + 1.0f), sb_col, 1.0f);
            dl->AddLine(ImVec2(sb_x1, sb_y - 4.0f), ImVec2(sb_x1, sb_y + 1.0f), sb_col, 1.0f);
            // 0.5 m midpoint tick
            float sb_xm = 0.5f * (sb_x0 + sb_x1);
            dl->AddLine(ImVec2(sb_xm, sb_y - 2.5f), ImVec2(sb_xm, sb_y + 1.0f), sb_col, 1.0f);
            const char* sb_lbl = "1.0 m";
            ImVec2 lsz = ImGui::CalcTextSize(sb_lbl);
            dl->AddText(ImVec2(sb_xm - lsz.x * 0.5f, sb_y - lsz.y - 4.0f), sb_col, sb_lbl);
        }
    }

    // Top-right crisp flat micro-pills: Replay Fit & Reset 3D
    {
        float rx = p1.x - 10.0f;
        const float py = p0.y + 10.0f;
        const float ph = 24.0f;

        if (state.cam_user_orbited) {
            const char* rst_lbl = pick_lang(lang, "Reset 3D", "重置视角", "視点リセット", "시점 초기화");
            float rw = ImGui::CalcTextSize(rst_lbl).x + 16.0f;
            rx -= rw;
            ImGui::SetCursorScreenPos(ImVec2(rx, py));
            bool clk = ImGui::InvisibleButton("##reset_3d_cam", ImVec2(rw, ph));
            bool hov = ImGui::IsItemHovered();
            dl->AddRectFilled(ImVec2(rx, py), ImVec2(rx + rw, py + ph),
                              col_u32(hov ? pal.bg_hover : pal.pill_bg), 12.0f);
            dl->AddRect(ImVec2(rx, py), ImVec2(rx + rw, py + ph),
                        col_u32(hov ? pal.border_strong : pal.border_subtle), 12.0f, 0, 1.0f);
            dl->AddText(ImVec2(rx + 8.0f, py + 4.0f),
                        col_u32(hov ? pal.text_primary : pal.text_secondary), rst_lbl);
            if (clk) {
                state.cam_yaw_rad = 0.62f;
                state.cam_pitch_rad = 0.50f;
                state.cam_zoom = 1.0f;
                state.cam_user_orbited = false;
            }
            rx -= 6.0f;
        }

        if (has_tf) {
            const char* rep_lbl = pick_lang(lang, "Replay Fit", "重播拟合", "フィット再生", "정합 재생");
            float rw = ImGui::CalcTextSize(rep_lbl).x + 18.0f;
            rx -= rw;
            ImGui::SetCursorScreenPos(ImVec2(rx, py));
            bool clk = ImGui::InvisibleButton("##replay_3d_fit", ImVec2(rw, ph));
            bool hov = ImGui::IsItemHovered();
            dl->AddRectFilled(ImVec2(rx, py), ImVec2(rx + rw, py + ph),
                              col_u32(hov ? pal.bg_hover : pal.pill_bg), 12.0f);
            dl->AddRect(ImVec2(rx, py), ImVec2(rx + rw, py + ph),
                        col_u32(hov ? pal.border_strong : pal.border_subtle), 12.0f, 0, 1.0f);
            dl->AddText(ImVec2(rx + 9.0f, py + 4.0f), col_u32(pal.text_primary), rep_lbl);
            if (clk) {
                state.snap_anim_t = 0.0f;
            }
        }
    }

    dl->PopClipRect();

    // Bottom 3-metric confidence strip (clean card backing + crisp 1px top divider)
    dl->AddRectFilled(ImVec2(p0.x, p1.y), ImVec2(p1.x, p0.y + canvas_h), col_u32(pal.bg_card));
    dl->AddLine(ImVec2(p0.x, p1.y), ImVec2(p1.x, p1.y), col_u32(pal.border_subtle), 1.0f);
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 14.0f, p1.y + 9.0f));

    bool has_metrics = (snap.has_pending_preview || snap.aligned) && (snap.last_rmse_mm >= 0.0 || snap.overlap_ratio > 0.0);
    if (has_metrics) {
        int ov_pct = static_cast<int>(std::lround(std::clamp(snap.overlap_ratio, 0.0, 1.0) * 100.0));
        ImGui::TextColored(pal.text_muted, "%s", L.metric_overlap_lbl);
        ImGui::SameLine(0.0f, 2.0f);
        ImGui::TextColored(ov_pct >= 50 ? pal.status_ok : pal.status_warn, "%d%%", ov_pct);
    } else {
        ImGui::TextColored(pal.text_muted, "%s", L.metric_overlap_pending);
    }

    ImGui::SameLine(0.0f, 20.0f);
    ImGui::TextColored(pal.text_muted, "%s", L.metric_lock_lbl);
    ImGui::SameLine(0.0f, 2.0f);
    ImGui::TextColored(lock_strength_color(pal, snap.visual_confidence, snap.edge_hit_5px_ratio, has_metrics),
                       "%s", lock_strength_label(L, snap.visual_confidence, snap.edge_hit_5px_ratio, has_metrics));

    ImGui::SameLine(0.0f, 20.0f);
    if (snap.last_rmse_mm >= 0.0) {
        ImGui::TextColored(pal.text_muted, "%s", L.metric_error_lbl);
        ImGui::SameLine(0.0f, 2.0f);
        ImGui::TextColored(snap.last_rmse_mm <= 15.0 ? pal.status_ok : (snap.last_rmse_mm <= 40.0 ? pal.status_warn : pal.status_err),
                           "%.1f mm", snap.last_rmse_mm);
    } else {
        ImGui::TextColored(pal.text_muted, "%s", L.metric_error_pending);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

} // namespace

void apply_trackersync_theme(bool is_light) {
    apply_palette_to_style(make_palette(is_light ? 1.0f : 0.0f));
}

void render_trackersync_ui(
    ICoreService& core,
    UiViewState& state,
    float width,
    float height,
    const WindowHostCallbacks* host
) {
    UiSnapshot snap = core.get_snapshot();
    SpatialMapPreview preview = core.get_spatial_preview();
    AppSettings cfg = core.settings();

    const UiLang lang = resolve_ui_lang(cfg.language);
    const UiStrings& L = get_ui_strings(lang);
    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
    const float t_now = static_cast<float>(ImGui::GetTime());
    const bool is_desktop = (host != nullptr && host->is_desktop);

    // Smooth dual-theme interpolation (Daylight White <-> Night Black, ~200 ms exponential crossfade)
    const bool is_light = (cfg.theme == "light");
    const float target_light = is_light ? 1.0f : 0.0f;
    if (!state.theme_init) {
        state.theme_light_t = target_light;
        state.theme_init = true;
    } else {
        float theme_k = 1.0f - std::exp(-dt * 12.0f);
        state.theme_light_t += (target_light - state.theme_light_t) * theme_k;
        if (std::abs(target_light - state.theme_light_t) < 0.002f) {
            state.theme_light_t = target_light;
        }
    }
    const int theme_idx = is_light ? 1 : 0;
    if (state.last_applied_theme != theme_idx) {
        apply_trackersync_theme(is_light);
        state.last_applied_theme = theme_idx;
    }
    const UiPalette pal = make_palette(state.theme_light_t);
    if (std::abs(target_light - state.theme_light_t) >= 0.002f) {
        apply_palette_to_style(pal);
    }

    if (!state.initialized || snap.quest_host_rev != state.last_host_rev) {
        std::snprintf(state.host_input, sizeof(state.host_input), "%s", snap.quest_host.c_str());
        state.last_host_rev = snap.quest_host_rev;
        state.initialized = true;
    }

    // Guide directly to Devices & Maps when prerequisites are missing, otherwise open SLAM Align
    bool ready_to_align = snap.quest_connected && snap.quest_calib_ready && snap.vut_map_ready;
    if (!state.user_picked_view) {
        state.active_view = (ready_to_align || snap.aligned || snap.has_pending_preview) ? 0 : 1;
    }

    // Smoothly animate top-bar sliding tab indicator pill (k=16) + clean view fade-in
    if (!state.tab_pill_init) {
        state.tab_pill_t = static_cast<float>(state.active_view);
        state.prev_active_view = state.active_view;
        state.view_fade_t = 1.0f;
        state.tab_pill_init = true;
    } else {
        if (state.active_view != state.prev_active_view) {
            state.prev_active_view = state.active_view;
            state.view_fade_t = 0.0f;
        }
        float target_tab = static_cast<float>(state.active_view);
        float tab_k = 1.0f - std::exp(-dt * 16.0f);
        state.tab_pill_t += (target_tab - state.tab_pill_t) * tab_k;
        if (state.view_fade_t < 1.0f) {
            state.view_fade_t = std::min(1.0f, state.view_fade_t + dt * 6.2f);
        }
    }

    // Smoothly animate 4-step pipeline progress bar
    {
        float target_prog = 0.0f;
        if (snap.has_pending_preview || snap.stage == AlignmentStage::PreviewReady || snap.stage == AlignmentStage::Applied) {
            target_prog = 1.0f;
        } else if (snap.stage_step > 0) {
            target_prog = std::clamp(static_cast<float>(snap.stage_step) / 4.0f, 0.0f, 1.0f);
            if (snap.busy && snap.stage_step <= 4) {
                target_prog = std::max(0.10f, (static_cast<float>(snap.stage_step) - 0.35f) / 4.0f);
            }
        }
        float prog_k = 1.0f - std::exp(-dt * 9.0f);
        state.pipeline_progress += (target_prog - state.pipeline_progress) * prog_k;
    }

    // Build stable diagnostics modal ID (zero allocation)
    char diag_modal_title[96];
    std::snprintf(diag_modal_title, sizeof(diag_modal_title), "%s##modal_diag", L.hdr_advanced);

    constexpr float kTitlebarH = 46.0f;
    constexpr float kFooterH = 34.0f;
    const bool compact_bar = (width < 980.0f);

    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    ImGui::Begin("##TrackerSyncRoot", nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImDrawList* root_dl = ImGui::GetWindowDrawList();

    // Flat 46px frameless top titlebar surface band + 1px hairline separator (zero gradient)
    root_dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(width, kTitlebarH), col_u32(pal.bg_card));
    root_dl->AddLine(ImVec2(0.0f, kTitlebarH), ImVec2(width, kTitlebarH), col_u32(pal.border_subtle), 1.0f);

    // ---- Custom Frameless Top Titlebar (46px, all items aligned on y=9..37 -> exact cy=23px) ----
    ImGui::SetCursorPos(ImVec2(compact_bar ? 12.0f : 16.0f, 9.0f));
    {
        ImVec2 ep = ImGui::GetCursorScreenPos();
        draw_trackersync_emblem(root_dl, pal, ImVec2(ep.x + 10.0f, ep.y + 14.0f), 9.5f);
        ImGui::Dummy(ImVec2(22.0f, 28.0f));
        ImGui::SameLine(0.0f, 8.0f);
        ImVec2 tp = ImGui::GetCursorScreenPos();
        ImGui::SetWindowFontScale(1.12f);
        ImVec2 bsz = ImGui::CalcTextSize("TrackerSync");
        ImGui::SetCursorScreenPos(ImVec2(tp.x, tp.y + (28.0f - bsz.y) * 0.5f));
        ImGui::TextColored(pal.text_primary, "TrackerSync");
        ImGui::SetWindowFontScale(1.0f);
        ImGui::SetCursorScreenPos(ImVec2(tp.x + bsz.x, tp.y));
        ImGui::Dummy(ImVec2(0.0f, 28.0f));
    }

    // Center-left: 2-view segmented pill switch with crisp flat sliding card pill
    ImGui::SameLine(0.0f, compact_bar ? 8.0f : 16.0f);
    {
        const char* view_labels[2] = {L.tab_slam_align, L.tab_devices_maps};
        float tab_w = std::clamp(
            std::max(ImGui::CalcTextSize(view_labels[0]).x, ImGui::CalcTextSize(view_labels[1]).x) + (compact_bar ? 16.0f : 24.0f),
            compact_bar ? 82.0f : 96.0f,
            compact_bar ? 104.0f : 120.0f
        );
        const float track_h = 28.0f;
        const float pad = 2.0f;
        const float track_w = tab_w * 2.0f + pad * 2.0f;

        ImVec2 cur_p = ImGui::GetCursorScreenPos();
        ImVec2 tp0(cur_p.x, cur_p.y);
        ImVec2 tp1(tp0.x + track_w, tp0.y + track_h);

        root_dl->AddRectFilled(tp0, tp1, col_u32(pal.bg_subtle), 7.0f);
        root_dl->AddRect(tp0, tp1, col_u32(pal.border_subtle), 7.0f, 0, 1.0f);

        float pill_x0 = tp0.x + pad + state.tab_pill_t * tab_w;
        ImVec2 sp0(pill_x0, tp0.y + pad);
        ImVec2 sp1(pill_x0 + tab_w, tp1.y - pad);
        root_dl->AddRectFilled(sp0, sp1, col_u32(pal.bg_card), 5.0f);
        root_dl->AddRect(sp0, sp1, col_u32(pal.border_strong), 5.0f, 0, 1.0f);

        for (int i = 0; i < 2; ++i) {
            ImVec2 bp0(tp0.x + pad + static_cast<float>(i) * tab_w, tp0.y + pad);
            ImGui::SetCursorScreenPos(bp0);
            char id_buf[24];
            std::snprintf(id_buf, sizeof(id_buf), "##view_tab_%d", i);
            if (ImGui::InvisibleButton(id_buf, ImVec2(tab_w, track_h - pad * 2.0f))) {
                state.active_view = i;
                state.user_picked_view = true;
            }
            bool hovered = ImGui::IsItemHovered();
            float proximity = 1.0f - std::clamp(std::abs(state.tab_pill_t - static_cast<float>(i)), 0.0f, 1.0f);
            ImVec4 tcol = lerp_col(hovered ? pal.text_primary : pal.text_secondary, pal.text_primary, proximity);
            ImVec2 tsz = ImGui::CalcTextSize(view_labels[i]);
            root_dl->AddText(
                ImVec2(bp0.x + (tab_w - tsz.x) * 0.5f, bp0.y + (track_h - pad * 2.0f - tsz.y) * 0.5f),
                col_u32(tcol),
                view_labels[i]
            );
        }
        ImGui::SetCursorScreenPos(ImVec2(tp1.x, cur_p.y));
        ImGui::Dummy(ImVec2(0.0f, 28.0f));
    }

    // Guide button
    ImGui::SameLine(0.0f, compact_bar ? 6.0f : 8.0f);
    {
        float guide_w = std::clamp(ImGui::CalcTextSize(L.btn_guide).x + 18.0f, 56.0f, 84.0f);
        ImVec2 gp = ImGui::GetCursorScreenPos();
        if (draw_secondary_button(pal, "##guide_btn", L.btn_guide, ImVec2(guide_w, 28.0f), true)) {
            state.req_open_guide = true;
        }
        ImGui::SetCursorScreenPos(ImVec2(gp.x + guide_w, gp.y));
        ImGui::Dummy(ImVec2(0.0f, 28.0f));
    }

    // Compact language dropdown button
    ImGui::SameLine(0.0f, 4.0f);
    {
        const char* cur_lbl = ui_lang_short_label(lang);
        float lang_w = std::clamp(ImGui::CalcTextSize(cur_lbl).x + 24.0f, 50.0f, 74.0f);
        ImVec2 lp = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##lang_btn", ImVec2(lang_w, 28.0f))) {
            ImGui::OpenPopup("##lang_popup");
        }
        bool hovered = ImGui::IsItemHovered();
        bool active = ImGui::IsItemActive();
        if (hovered) {
            ImGui::SetTooltip("%s", L.tooltip_lang);
        }
        ImVec2 r0(lp.x, lp.y);
        ImVec2 r1(lp.x + lang_w, lp.y + 28.0f);
        root_dl->AddRectFilled(r0, r1, col_u32(active ? pal.bg_active : (hovered ? pal.bg_hover : pal.bg_subtle)), 6.0f);
        root_dl->AddRect(r0, r1, col_u32(hovered ? pal.border_strong : pal.border_subtle), 6.0f, 0, 1.0f);
        ImVec2 lsz = ImGui::CalcTextSize(cur_lbl);
        root_dl->AddText(
            ImVec2(r0.x + (lang_w - 10.0f - lsz.x) * 0.5f, r0.y + (28.0f - lsz.y) * 0.5f),
            col_u32(hovered ? pal.text_primary : pal.text_secondary), cur_lbl
        );
        float cx = r0.x + lang_w - 10.5f;
        float cy = r0.y + 13.5f;
        root_dl->AddLine(ImVec2(cx - 2.8f, cy - 1.4f), ImVec2(cx, cy + 1.8f), col_u32(pal.text_muted), 1.25f);
        root_dl->AddLine(ImVec2(cx, cy + 1.8f), ImVec2(cx + 2.8f, cy - 1.4f), col_u32(pal.text_muted), 1.25f);

        ImGui::SetCursorScreenPos(ImVec2(lp.x + lang_w, lp.y));
        ImGui::Dummy(ImVec2(0.0f, 28.0f));

        ImGui::PushStyleColor(ImGuiCol_PopupBg, pal.bg_card);
        ImGui::PushStyleColor(ImGuiCol_Border, pal.border_strong);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
        if (ImGui::BeginPopup("##lang_popup")) {
            struct LangOpt { UiLang id; const char* code; const char* name; };
            static const LangOpt kOpts[4] = {
                {UiLang::En, "en", "English (EN)"},
                {UiLang::Zh, "zh", "简体中文"},
                {UiLang::Ja, "ja", "日本語"},
                {UiLang::Ko, "ko", "한국어"},
            };
            for (const auto& opt : kOpts) {
                bool sel = (lang == opt.id);
                if (ImGui::Selectable(opt.name, sel, 0, ImVec2(124.0f, 24.0f))) {
                    cfg.language = opt.code;
                    core.update_settings(cfg);
                }
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
    }

    // Minimal vector Sun / Moon theme toggle button right beside language dropdown
    ImGui::SameLine(0.0f, 4.0f);
    if (draw_theme_toggle_button(pal, is_light, lang)) {
        cfg.theme = is_light ? "dark" : "light";
        core.update_settings(cfg);
    }

    // Right: Distinct non-clickable flat Status Pills + optional Desktop Window Controls
    {
        char trk_lbl[64];
        std::snprintf(trk_lbl, sizeof(trk_lbl), L.status_trackers_fmt, snap.vut_count);

        float pill_gap = compact_bar ? 4.0f : 8.0f;
        float pills_w = measure_status_pill_width("SteamVR", compact_bar)
                      + pill_gap + measure_status_pill_width("Quest Pro", compact_bar)
                      + pill_gap + measure_status_pill_width(trk_lbl, compact_bar);
        float win_ctrls_w = is_desktop ? (28.0f * 3.0f + 4.0f * 2.0f + 12.0f) : 0.0f;
        float right_total_w = pills_w + win_ctrls_w;

        float min_x = ImGui::GetCursorPosX() + 8.0f;
        float target_x = std::max(min_x, width - (compact_bar ? 12.0f : 16.0f) - right_total_w);
        ImGui::SameLine(target_x);

        draw_status_pill(pal, "SteamVR", snap.steamvr_ok, false, compact_bar);
        ImGui::SameLine(0.0f, pill_gap);
        draw_status_pill(pal, "Quest Pro", snap.quest_connected, true, compact_bar);
        ImGui::SameLine(0.0f, pill_gap);
        draw_status_pill(pal, trk_lbl, snap.vut_connected, false, compact_bar);

        if (is_desktop) {
            ImGui::SameLine(0.0f, 12.0f);
            if (draw_win_ctrl_button(pal, "##win_min", WinCtrlKind::Minimize, false) && host->on_minimize) {
                host->on_minimize();
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (draw_win_ctrl_button(pal, "##win_max", WinCtrlKind::Maximize, host->is_maximized) && host->on_toggle_maximize) {
                host->on_toggle_maximize();
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (draw_win_ctrl_button(pal, "##win_cls", WinCtrlKind::Close, false) && host->on_close) {
                host->on_close();
            }
        }
    }

    // Move cursor cleanly below the 46px titlebar band (12px symmetric top/bottom workspace gutter)
    ImGui::SetCursorPos(ImVec2(16.0f, kTitlebarH + 12.0f));

    // ---- Conditional Blocker Banner ----
    if (snap.spacecal_gui_running) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.err_banner_bg);
        ImGui::PushStyleColor(ImGuiCol_Border, pal.err_banner_border);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
        ImGui::BeginChild("##gui_warn", ImVec2(width - 32.0f, 32.0f), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::TextColored(pal.err_banner_text, "%s", L.warn_spacecal_gui);
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        ImGui::Spacing();
    } else if (snap.steamvr_ok && !snap.spacecal_ok) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.warn_banner_bg);
        ImGui::PushStyleColor(ImGuiCol_Border, pal.warn_banner_border);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 4.0f));
        ImGui::BeginChild("##drv_warn", ImVec2(width - 32.0f, 34.0f), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        const char* drv_msg = pick_lang(lang,
            "No alignment driver active in SteamVR. Install built-in driver (or enable SpaceCalibrator) and restart SteamVR.",
            "SteamVR 中未启用对齐驱动：请点击右侧注册内置驱动（或在 SteamVR 附加组件中启用 SpaceCalibrator）后重启 SteamVR。",
            "SteamVR に整列ドライバが読み込まれていません。内蔵ドライバを登録（または SpaceCalibrator を有効化）し、SteamVR を再起動してください。",
            "SteamVR에 정렬 드라이버가 비활성 상태입니다. 내장 드라이버를 등록(또는 SpaceCalibrator 활성화)한 뒤 SteamVR을 재시작하세요.");
        const char* drv_btn = pick_lang(lang, "Install Driver", "注册内置驱动", "ドライバ登録", "드라이버 등록");
        float btn_w = std::clamp(ImGui::CalcTextSize(drv_btn).x + 20.0f, 96.0f, 150.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.warn_banner_text, "%s", drv_msg);
        ImGui::SameLine(ImGui::GetContentRegionMax().x - btn_w);
        ImGui::BeginDisabled(snap.busy);
        if (draw_secondary_button(pal, "##install_drv_btn", drv_btn, ImVec2(btn_w, 24.0f), true)) {
            core.install_native_driver_async();
        }
        ImGui::EndDisabled();
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        ImGui::Spacing();
    } else if (snap.map_changed_warning) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.warn_banner_bg);
        ImGui::PushStyleColor(ImGuiCol_Border, pal.warn_banner_border);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
        ImGui::BeginChild("##map_warn", ImVec2(width - 32.0f, 32.0f), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::TextColored(pal.warn_banner_text, "%s", L.warn_map_changed);
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        ImGui::Spacing();
    }

    // Main content area height (exact symmetric 12px top/bottom gutter leaving 34px footer -> ZERO outer scrollbar)
    float avail_w = width - 32.0f;
    float cur_top_y = ImGui::GetCursorPosY();
    float avail_h = std::max(240.0f, (height - kFooterH - 12.0f) - cur_top_y);

    const float view_alpha = smoothstep01(std::clamp(state.view_fade_t, 0.18f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, view_alpha);
    ImGui::BeginDisabled(snap.busy);

    if (state.active_view == 0) {
        // ---- View 1: SLAM Alignment (58% 3D Canvas | 12px gutter | 42% Action Panel; identical top/bottom edges) ----
        float left_w = std::floor((avail_w - 12.0f) * 0.58f);
        float right_w = avail_w - 12.0f - left_w;

        draw_spatial_canvas(pal, preview, snap, L, lang, state, left_w, avail_h);

        ImGui::SameLine(0.0f, 12.0f);

        ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.bg_card);
        ImGui::PushStyleColor(ImGuiCol_Border, pal.border_subtle);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));
        ImGui::BeginChild("##action_panel", ImVec2(right_w, avail_h), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        // Status headline
        if (snap.busy) {
            ImGui::SetWindowFontScale(1.12f);
            ImGui::TextColored(pal.text_primary, "%s", L.headline_busy);
            ImGui::SetWindowFontScale(1.0f);
            ImGui::TextColored(pal.text_secondary, "%s", snap.busy_text.c_str());
        } else if (snap.has_pending_preview) {
            ImGui::SetWindowFontScale(1.12f);
            ImGui::TextColored(pal.status_ok, "%s", L.headline_preview);
            ImGui::SetWindowFontScale(1.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, pal.text_secondary);
            ImGui::TextWrapped("%s", L.desc_preview);
            ImGui::PopStyleColor();
        } else if (snap.aligned) {
            ImGui::SetWindowFontScale(1.12f);
            ImGui::TextColored(pal.status_ok, "%s", L.headline_aligned);
            ImGui::SetWindowFontScale(1.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, pal.text_secondary);
            ImGui::TextWrapped("%s", L.desc_aligned);
            ImGui::PopStyleColor();
        } else {
            ImGui::SetWindowFontScale(1.12f);
            ImGui::TextColored(pal.text_primary, "%s", L.headline_ready);
            ImGui::SetWindowFontScale(1.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, pal.text_secondary);
            ImGui::TextWrapped("%s", L.desc_ready);
            ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // 4-step pipeline progress indicator + flat solid progress bar
        if (snap.busy || snap.has_pending_preview || snap.stage == AlignmentStage::Error) {
            bool had_err = (snap.stage == AlignmentStage::Error);
            draw_pipeline_progress_bar(pal, state.pipeline_progress, snap.busy, had_err, t_now);
            ImGui::Spacing();
            stage_row(pal, 1, L.stage_1, snap.stage_step, snap.busy, had_err, t_now);
            stage_row(pal, 2, L.stage_2, snap.stage_step, snap.busy, had_err, t_now);
            stage_row(pal, 3, L.stage_3, snap.stage_step, snap.busy, had_err, t_now);
            stage_row(pal, 4, L.stage_4, snap.stage_step, snap.busy, had_err, t_now);
            ImGui::Spacing();
        }

        // Primary CTA + flat secondary + quiet ghost danger hierarchy
        float btn_full_w = ImGui::GetContentRegionAvail().x;
        if (snap.has_pending_preview) {
            ImGui::BeginDisabled(snap.spacecal_gui_running);
            if (draw_primary_button(pal, "##cta_apply", cfg.dry_run ? L.btn_validate_preview : L.btn_apply_align,
                                    ImVec2(btn_full_w, 40.0f), PrimaryTone::Apply)) {
                core.apply_preview_alignment_async();
            }
            ImGui::EndDisabled();

            float half_b = (btn_full_w - 8.0f) * 0.5f;
            if (draw_secondary_button(pal, "##cta_rerun_pv", L.btn_rerun_slam_align, ImVec2(half_b, 34.0f))) {
                core.start_spatial_align_async(cfg.auto_frames, false);
            }
            ImGui::SameLine(0.0f, 8.0f);
            if (draw_ghost_danger_button(pal, "##cta_discard", L.btn_discard_preview, ImVec2(half_b, 34.0f))) {
                core.discard_preview_alignment();
            }
        } else if (snap.aligned && snap.has_perm_room_anchor) {
            ImGui::BeginDisabled(snap.spacecal_gui_running);
            if (draw_primary_button(pal, "##cta_head_sync", L.btn_head_pose_sync,
                                    ImVec2(btn_full_w, 40.0f), PrimaryTone::Monochrome)) {
                core.recenter_sync_async();
            }
            ImGui::EndDisabled();

            ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
            ImGui::SetWindowFontScale(0.90f);
            ImGui::TextWrapped("%s", L.hint_head_pose_sync);
            ImGui::SetWindowFontScale(1.0f);
            ImGui::PopStyleColor();
            ImGui::Spacing();

            float half_b = (btn_full_w - 8.0f) * 0.5f;
            if (draw_secondary_button(pal, "##cta_rerun_al", L.btn_rerun_slam_align, ImVec2(half_b, 34.0f))) {
                core.start_spatial_align_async(cfg.auto_frames, false);
            }
            ImGui::SameLine(0.0f, 8.0f);
            if (draw_secondary_button(pal, "##cta_drift", L.btn_drift_check, ImVec2(half_b, 34.0f))) {
                core.drift_check_async();
            }
        } else {
            if (draw_primary_button(pal, "##cta_slam_align", L.btn_slam_room_align,
                                    ImVec2(btn_full_w, 40.0f), PrimaryTone::Monochrome)) {
                if (!snap.quest_calib_ready || !snap.vut_map_ready) {
                    state.req_open_prereq_dialog = true;
                } else {
                    core.start_spatial_align_async(cfg.auto_frames, false);
                }
            }

            ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
            ImGui::SetWindowFontScale(0.90f);
            ImGui::TextWrapped("%s", L.hint_slam_room_align);
            ImGui::SetWindowFontScale(1.0f);
            ImGui::PopStyleColor();
        }

        if (snap.last_drift_mm >= 0.0) {
            ImGui::Spacing();
            ImGui::TextColored(snap.drift_needs_recalib ? pal.status_warn : pal.status_ok,
                L.drift_fmt, snap.last_drift_mm, snap.drift_needs_recalib ? L.drift_recalib : L.drift_healthy);
        }

        if (!snap.busy && !snap.status_message.empty()) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, snap.status_is_error ? pal.status_err : pal.text_secondary);
            ImGui::TextWrapped("%s", snap.status_message.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Compact runtime options: Auto Head-Pose Sync + Ghost Undo Align
        bool ar = cfg.auto_recenter;
        if (ImGui::Checkbox(L.chk_auto_recenter, &ar)) {
            cfg.auto_recenter = ar;
            core.update_settings(cfg);
        }
        if (snap.aligned) {
            float undo_w = std::clamp(ImGui::CalcTextSize(L.btn_rollback).x + 18.0f, 82.0f, 132.0f);
            float chk_end_x = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
            float max_x = ImGui::GetContentRegionMax().x;
            if (chk_end_x + undo_w + 8.0f <= max_x) {
                ImGui::SameLine(max_x - undo_w);
            }
            if (draw_ghost_danger_button(pal, "##btn_undo_align", L.btn_rollback, ImVec2(undo_w, 26.0f))) {
                core.rollback_async();
            }
        }

        ImGui::Spacing();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.text_muted, "%s", L.lbl_capture_mode);
        ImGui::SameLine(0.0f, 8.0f);
        int mode = cfg.capture_mode;
        if (ImGui::RadioButton(L.radio_auto, &mode, 0)) {
            cfg.capture_mode = 0;
            core.update_settings(cfg);
        }
        ImGui::SameLine(0.0f, 8.0f);
        if (ImGui::RadioButton(L.radio_manual, &mode, 1)) {
            cfg.capture_mode = 1;
            core.update_settings(cfg);
        }

        if (cfg.capture_mode == 0) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(pal.text_muted, "%s", L.lbl_look_frames);
            ImGui::SameLine(0.0f, 8.0f);
            int f_opts[3] = {3, 5, 7};
            for (int f : f_opts) {
                char flbl[24];
                std::snprintf(flbl, sizeof(flbl), L.btn_frame_fmt, f);
                bool sel = (cfg.auto_frames == f);
                ImGui::PushStyleColor(ImGuiCol_Button, sel ? pal.cta_bg : pal.bg_subtle);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, sel ? pal.cta_bg_hover : pal.bg_hover);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, sel ? pal.cta_bg : pal.bg_active);
                ImGui::PushStyleColor(ImGuiCol_Text, sel ? pal.cta_text : pal.text_secondary);
                ImGui::PushStyleColor(ImGuiCol_Border, sel ? pal.cta_bg : pal.border_subtle);
                if (ImGui::Button(flbl, ImVec2(52.0f, 28.0f))) {
                    cfg.auto_frames = f;
                    core.update_settings(cfg);
                }
                ImGui::PopStyleColor(5);
                ImGui::SameLine(0.0f, 8.0f);
            }
            ImGui::NewLine();
        } else {
            float m_w = (btn_full_w - 16.0f) / 3.0f;
            if (draw_secondary_button(pal, "##m_cap", L.btn_capture_one, ImVec2(m_w, 32.0f))) core.capture_manual_frame_async();
            ImGui::SameLine(0.0f, 8.0f);
            if (draw_secondary_button(pal, "##m_slv", L.btn_solve_preview, ImVec2(m_w, 32.0f))) core.solve_manual_frames_async(false);
            ImGui::SameLine(0.0f, 8.0f);
            if (draw_ghost_danger_button(pal, "##m_clr", L.btn_clear_frames, ImVec2(m_w, 32.0f))) core.clear_manual_frames();
            ImGui::TextColored(pal.text_muted, L.lbl_captured_fmt, snap.manual_frame_count);
        }

        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
    } else {
        // ---- View 2: Devices & Maps (50% Quest Pro | 12px gutter | 50% VUT & Trackers) ----
        float half_w = std::floor((avail_w - 12.0f) * 0.5f);
        float right_half_w = avail_w - 12.0f - half_w;

        // Left Card: Quest Pro
        ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.bg_card);
        ImGui::PushStyleColor(ImGuiCol_Border, pal.border_subtle);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));
        ImGui::BeginChild("##qp_card", ImVec2(half_w, avail_h), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        {
            ImVec2 hp = ImGui::GetCursorScreenPos();
            float lh = ImGui::GetTextLineHeight();
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(hp.x + 4.0f, hp.y + lh * 0.5f), 3.2f, col_u32(pal.cloud_headset), 10);
            ImGui::Dummy(ImVec2(12.0f, lh));
            ImGui::SameLine(0.0f, 4.0f);
            ImGui::TextColored(pal.text_primary, "Meta Quest Pro");
        }
        ImGui::Separator();
        ImGui::Spacing();
        check_row(pal, L.chk_qp_connected, snap.quest_connected, snap.quest_host.empty() ? nullptr : snap.quest_host.c_str());
        check_row(pal, L.chk_qp_calib, snap.quest_calib_ready);
        char qmap_det[64] = {};
        if (snap.quest_map_files > 0) std::snprintf(qmap_det, sizeof(qmap_det), L.qp_submaps_fmt, snap.quest_map_files);
        check_row(pal, L.chk_qp_map, snap.quest_map_ready, qmap_det);
        ImGui::Spacing();
        ImGui::TextColored(pal.text_muted, "%s", L.lbl_qp_ip);
        float qp_avail_w = ImGui::GetContentRegionAvail().x;
        float scan_btn_w = std::clamp(ImGui::CalcTextSize(L.btn_discover).x + 24.0f, 88.0f, 118.0f);
        ImGui::SetNextItemWidth(std::max(120.0f, qp_avail_w - scan_btn_w - 8.0f));
        ImGui::InputTextWithHint("##qp_host", L.hint_qp_ip, state.host_input, sizeof(state.host_input));
        ImGui::SameLine(0.0f, 8.0f);
        if (draw_secondary_button(pal, "##btn_qp_scan", L.btn_discover, ImVec2(scan_btn_w, ImGui::GetFrameHeight()))) {
            core.scan_quest_devices_async();
        }
        if (!snap.discovered_quests.empty()) {
            ImGui::TextColored(pal.text_muted, "%s", L.lbl_discovered);
            for (size_t di = 0; di < snap.discovered_quests.size(); ++di) {
                const auto& dq = snap.discovered_quests[di];
                char dlbl[96];
                std::snprintf(dlbl, sizeof(dlbl), "%s:%d##dq%zu", dq.ip.c_str(), dq.tcp_port, di);
                if (ImGui::SmallButton(dlbl)) {
                    std::snprintf(state.host_input, sizeof(state.host_input), "%s", dq.ip.c_str());
                }
                if (di + 1 < snap.discovered_quests.size()) ImGui::SameLine();
            }
        }
        ImGui::Spacing();
        float qp_btn_w = (qp_avail_w - 8.0f) * 0.5f;
        if (draw_primary_button(pal, "##btn_qp_connect", L.btn_connect_sync, ImVec2(qp_btn_w, 36.0f), PrimaryTone::Monochrome)) {
            core.discover_and_connect_quest_async(state.host_input);
        }
        ImGui::SameLine(0.0f, 8.0f);
        if (draw_secondary_button(pal, "##btn_qp_adb", L.btn_adb_setup, ImVec2(qp_btn_w, 36.0f))) {
            state.req_open_adb_dialog = true;
            core.refresh_adb_async();
        }
        if (!snap.quest_calib_ready || !snap.quest_map_ready) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
            ImGui::TextWrapped("%s", L.hint_qp_first_run);
            ImGui::PopStyleColor();
        }
        if (!snap.busy && !snap.status_message.empty()) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, snap.status_is_error ? pal.status_err : pal.text_secondary);
            ImGui::TextWrapped("%s", snap.status_message.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);

        ImGui::SameLine(0.0f, 12.0f);

        // Right Card: VUT & Trackers
        ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.bg_card);
        ImGui::PushStyleColor(ImGuiCol_Border, pal.border_subtle);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));
        ImGui::BeginChild("##vut_card", ImVec2(right_half_w, avail_h), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        {
            ImVec2 vp = ImGui::GetCursorScreenPos();
            float lh = ImGui::GetTextLineHeight();
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(vp.x + 4.0f, vp.y + lh * 0.5f), 3.2f, col_u32(pal.cloud_tracker), 10);
            ImGui::Dummy(ImVec2(12.0f, lh));
            ImGui::SameLine(0.0f, 4.0f);
            ImGui::TextColored(pal.text_primary, "VIVE Ultimate Tracker");
        }
        ImGui::Separator();
        ImGui::Spacing();
        char vcnt[64];
        std::snprintf(vcnt, sizeof(vcnt), L.chk_vut_connected_fmt, snap.vut_count);
        check_row(pal, vcnt, snap.vut_connected);
        check_row(pal, L.chk_vut_calib, snap.vut_calib_ready);
        check_row(pal, L.chk_vut_map, snap.vut_map_ready);
        if (!snap.vut_map_ready) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
            ImGui::TextWrapped("%s", L.hint_vut_first_run);
            ImGui::PopStyleColor();
        }
        ImGui::Spacing();
        float vut_avail_w = ImGui::GetContentRegionAvail().x;
        float v_b1 = std::floor((vut_avail_w - 16.0f) * 0.40f);
        float v_b2 = std::floor((vut_avail_w - 16.0f) * 0.24f);
        float v_b3 = vut_avail_w - 16.0f - v_b1 - v_b2;
        bool pull_clicked = snap.vut_map_ready
            ? draw_secondary_button(pal, "##btn_vut_pull", L.btn_pull_vut_map, ImVec2(v_b1, 34.0f))
            : draw_primary_button(pal, "##btn_vut_pull", L.btn_pull_vut_map, ImVec2(v_b1, 34.0f), PrimaryTone::Monochrome);
        if (pull_clicked) {
            state.req_open_vut_dialog = true;
        }
        ImGui::SameLine(0.0f, 8.0f);
        if (draw_secondary_button(pal, "##btn_vut_rescan", L.btn_rescan, ImVec2(v_b2, 34.0f))) {
            core.rescan_vut_async();
        }
        ImGui::SameLine(0.0f, 8.0f);
        if (draw_secondary_button(pal, "##btn_go_align", L.btn_go_slam_align, ImVec2(v_b3, 34.0f))) {
            state.active_view = 0;
            state.user_picked_view = true;
        }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::TextColored(pal.text_muted, "%s", L.lbl_online_devices);
        float tbl_h = std::max(80.0f, ImGui::GetContentRegionAvail().y);
        if (ImGui::BeginTable("##devs", 4,
                              ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                              ImVec2(0.0f, tbl_h))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn(L.col_device, ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(L.col_serial, ImGuiTableColumnFlags_WidthFixed, 126.0f);
            ImGui::TableSetupColumn(L.col_battery, ImGuiTableColumnFlags_WidthFixed, 56.0f);
            ImGui::TableSetupColumn(L.col_status, ImGuiTableColumnFlags_WidthFixed, 56.0f);
            ImGui::TableHeadersRow();
            for (const auto& d : snap.devices) {
                if (d.role_hint == "other") continue;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const char* rname = (d.role_hint == "hmd") ? L.role_hmd :
                                    (d.role_hint == "vut_tracker") ? L.role_vut :
                                    (d.role_hint == "controller_left") ? L.role_left_ctrl :
                                    (d.role_hint == "controller_right") ? L.role_right_ctrl : L.role_tracker;
                ImGui::TextColored(pal.text_primary, "%s", rname);
                ImGui::TableNextColumn();
                ImGui::TextColored(pal.text_secondary, "%s", d.serial_number.c_str());
                ImGui::TableNextColumn();
                if (d.battery_percent >= 0.0f) ImGui::TextColored(pal.text_primary, "%.0f%%", d.battery_percent);
                else ImGui::TextColored(pal.text_muted, "-");
                ImGui::TableNextColumn();
                ImGui::TextColored(d.pose_valid ? pal.status_ok : pal.status_err, "%s", d.pose_valid ? L.pose_ok : L.pose_lost);
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
    }

    ImGui::EndDisabled();
    ImGui::PopStyleVar(); // view_alpha

    // ---- Flush 34px Unified Footer Telemetry Strip ----
    {
        float footer_y = height - kFooterH;
        root_dl->AddRectFilled(ImVec2(0.0f, footer_y), ImVec2(width, height), col_u32(pal.bg_card));
        root_dl->AddLine(ImVec2(0.0f, footer_y), ImVec2(width, footer_y), col_u32(pal.border_subtle), 1.0f);

        ImGui::SetCursorPos(ImVec2(16.0f, footer_y + 5.0f));
        float diag_w = std::clamp(ImGui::CalcTextSize(L.hdr_advanced).x + 22.0f, 118.0f, 210.0f);
        if (draw_secondary_button(pal, "##footer_diag_btn", L.hdr_advanced, ImVec2(diag_w, 24.0f), true)) {
            state.req_open_diagnostics = true;
        }

        // Right-aligned live transform telemetry readout
        if (snap.has_pending_preview || snap.aligned) {
            char telem[160];
            if (snap.has_pending_preview) {
                std::snprintf(telem, sizeof(telem), L.fmt_preview_tf,
                              snap.preview_yaw_deg, snap.preview_translation_m.x,
                              snap.preview_translation_m.y, snap.preview_translation_m.z);
            } else {
                std::snprintf(telem, sizeof(telem), L.fmt_active_tf,
                              snap.yaw_deg, snap.translation_m.x,
                              snap.translation_m.y, snap.translation_m.z);
            }
            ImVec2 tsz = ImGui::CalcTextSize(telem);
            float tx = width - 16.0f - tsz.x;
            if (tx > 16.0f + diag_w + 16.0f) {
                root_dl->AddText(
                    ImVec2(tx, footer_y + (kFooterH - tsz.y) * 0.5f),
                    col_u32(snap.has_pending_preview ? pal.status_ok : pal.text_muted),
                    telem
                );
            }
        }
    }

    // Crisp 1px outer frame hairline around the frameless instrument window
    root_dl->AddRect(ImVec2(0.5f, 0.5f), ImVec2(width - 0.5f, height - 0.5f), col_u32(pal.border_subtle), 0.0f, 0, 1.0f);

    // ---- Guided & Diagnostics Modal Dialogs (with smooth fade-in alpha) ----
    if (state.req_open_guide) {
        ImGui::OpenPopup(L.modal_guide_title);
        state.req_open_guide = false;
        state.modal_alpha = 0.0f;
    }
    if (state.req_open_adb_dialog) {
        ImGui::OpenPopup(L.modal_adb_title);
        state.req_open_adb_dialog = false;
        state.modal_alpha = 0.0f;
    }
    if (state.req_open_vut_dialog) {
        ImGui::OpenPopup(L.modal_vut_title);
        state.req_open_vut_dialog = false;
        state.modal_alpha = 0.0f;
    }
    if (state.req_open_prereq_dialog) {
        ImGui::OpenPopup(L.modal_prereq_title);
        state.req_open_prereq_dialog = false;
        state.modal_alpha = 0.0f;
    }
    if (state.req_open_diagnostics) {
        ImGui::OpenPopup(diag_modal_title);
        state.req_open_diagnostics = false;
        state.modal_alpha = 0.0f;
    }

    bool any_modal_open =
        ImGui::IsPopupOpen(L.modal_guide_title) ||
        ImGui::IsPopupOpen(L.modal_adb_title) ||
        ImGui::IsPopupOpen(L.modal_vut_title) ||
        ImGui::IsPopupOpen(L.modal_prereq_title) ||
        ImGui::IsPopupOpen(diag_modal_title);

    // Frameless desktop titlebar drag & double-click maximize (only on empty titlebar band when no modal is open)
    if (is_desktop && !any_modal_open && !ImGui::IsPopupOpen("##lang_popup")) {
        ImVec2 mp = ImGui::GetMousePos();
        if (mp.y >= 0.0f && mp.y < kTitlebarH && mp.x >= 0.0f && mp.x < width &&
            !ImGui::IsAnyItemHovered() && !ImGui::IsAnyItemActive()) {
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && host->on_toggle_maximize) {
                host->on_toggle_maximize();
            } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && host->on_begin_drag) {
                host->on_begin_drag();
            }
        }
    }

    if (any_modal_open) {
        if (!state.any_modal_was_open) {
            state.modal_alpha = 0.0f;
        }
        state.modal_alpha = std::min(1.0f, state.modal_alpha + dt * 6.5f);
    } else {
        state.modal_alpha = 0.0f;
    }
    state.any_modal_was_open = any_modal_open;
    const float modal_fade = any_modal_open ? smoothstep01(std::clamp(state.modal_alpha, 0.08f, 1.0f)) : 1.0f;

    ImGui::PushStyleColor(ImGuiCol_PopupBg, pal.bg_card);
    ImGui::PushStyleColor(ImGuiCol_TitleBg, pal.bg_subtle);
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive, pal.bg_subtle);
    ImGui::PushStyleColor(ImGuiCol_Border, pal.border_strong);
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(pal.modal_dim.x, pal.modal_dim.y, pal.modal_dim.z, pal.modal_dim.w * modal_fade));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, modal_fade);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 16.0f));

    // Modal 1: First-Run Setup Guide
    ImGui::SetNextWindowPos(ImVec2(width * 0.5f, height * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(650.0f, width - 40.0f), 0.0f), ImGuiCond_Always);
    if (ImGui::BeginPopupModal(L.modal_guide_title, nullptr,
                               ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        if (state.req_close_modals) { ImGui::CloseCurrentPopup(); state.req_close_modals = false; }
        ImGui::PushStyleColor(ImGuiCol_Text, pal.text_secondary);
        ImGui::TextWrapped("%s", L.guide_intro);
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        bool step1_ok = snap.quest_calib_ready && snap.quest_map_ready;
        check_row(pal, L.guide_step1_title, step1_ok);
        ImGui::Indent(24.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
        ImGui::TextWrapped("%s", L.guide_step1_desc);
        ImGui::PopStyleColor();
        float g1a_w = std::max(168.0f, ImGui::CalcTextSize(L.guide_btn_adb).x + 24.0f);
        float g1b_w = std::max(146.0f, ImGui::CalcTextSize(L.guide_btn_discover).x + 24.0f);
        if (draw_secondary_button(pal, "##g1a", L.guide_btn_adb, ImVec2(g1a_w, 30.0f))) {
            ImGui::CloseCurrentPopup();
            state.req_open_adb_dialog = true;
            core.refresh_adb_async();
        }
        ImGui::SameLine();
        if (draw_secondary_button(pal, "##g1b", L.guide_btn_discover, ImVec2(g1b_w, 30.0f))) {
            core.scan_quest_devices_async();
        }
        ImGui::Unindent(24.0f);

        ImGui::Spacing();
        check_row(pal, L.guide_step2_title, snap.vut_map_ready);
        ImGui::Indent(24.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
        ImGui::TextWrapped("%s", L.guide_step2_desc);
        ImGui::PopStyleColor();
        float g2_w = std::max(168.0f, ImGui::CalcTextSize(L.guide_btn_vut).x + 24.0f);
        if (draw_secondary_button(pal, "##g2", L.guide_btn_vut, ImVec2(g2_w, 30.0f))) {
            ImGui::CloseCurrentPopup();
            state.req_open_vut_dialog = true;
        }
        ImGui::Unindent(24.0f);

        ImGui::Spacing();
        check_row(pal, L.guide_step3_title, snap.aligned);
        ImGui::Indent(24.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
        ImGui::TextWrapped("%s", L.guide_step3_desc);
        ImGui::PopStyleColor();
        float g3_w = std::max(146.0f, ImGui::CalcTextSize(L.guide_btn_go_align).x + 24.0f);
        if (draw_primary_button(pal, "##g3", L.guide_btn_go_align, ImVec2(g3_w, 30.0f), PrimaryTone::Monochrome)) {
            state.active_view = 0;
            state.user_picked_view = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::Unindent(24.0f);

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x - 96.0f);
        if (draw_secondary_button(pal, "##g_close", L.btn_close, ImVec2(96.0f, 32.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // Modal 2: Quest Pro ADB Install & Data Extraction Dialog
    ImGui::SetNextWindowPos(ImVec2(width * 0.5f, height * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(690.0f, width - 36.0f), 0.0f), ImGuiCond_Always);
    if (ImGui::BeginPopupModal(L.modal_adb_title, nullptr,
                               ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        if (state.req_close_modals) { ImGui::CloseCurrentPopup(); state.req_close_modals = false; }
        ImGui::PushStyleColor(ImGuiCol_Text, pal.text_secondary);
        ImGui::TextWrapped("%s", L.adb_step1);
        ImGui::TextWrapped("%s", L.adb_step2);
        ImGui::TextWrapped("%s", L.adb_step3);
        ImGui::PopStyleColor();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(snap.adb_ready ? pal.status_ok : pal.status_err, "%s", snap.adb_ready ? L.adb_ready_ok : L.adb_missing);
        ImGui::SameLine(0.0f, 16.0f);
        if (!snap.adb_devices.empty()) {
            ImGui::TextColored(pal.status_ok, L.adb_connected_fmt, snap.adb_devices[0].c_str());
        } else if (!snap.adb_unauthorized.empty()) {
            ImGui::TextColored(pal.status_warn, L.adb_unauth_fmt, snap.adb_unauthorized[0].c_str());
        } else {
            ImGui::TextColored(pal.text_muted, "%s", L.adb_none);
        }
        float ref_w = std::max(96.0f, ImGui::CalcTextSize(L.btn_refresh_adb).x + 20.0f);
        ImGui::SameLine(ImGui::GetContentRegionMax().x - ref_w);
        ImGui::BeginDisabled(snap.busy);
        if (draw_secondary_button(pal, "##adb_ref", L.btn_refresh_adb, ImVec2(ref_w, 28.0f))) {
            core.refresh_adb_async();
        }

        ImGui::Spacing();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        ImGui::InputTextWithHint("##adb_addr", L.hint_adb_addr,
                                 state.adb_addr_input, sizeof(state.adb_addr_input));

        ImGui::Spacing();
        float bw = (ImGui::GetContentRegionAvail().x - 10.0f) * 0.5f;
        if (draw_primary_button(pal, "##adb_pull", L.btn_adb_pull_all, ImVec2(bw, 36.0f), PrimaryTone::Monochrome)) {
            core.pull_quest_adb_async(state.adb_addr_input);
        }
        ImGui::SameLine(0.0f, 10.0f);
        if (draw_secondary_button(pal, "##adb_apk", L.btn_adb_install_apk, ImVec2(bw, 36.0f))) {
            core.install_quest_apk_async(state.adb_addr_input);
        }
        ImGui::EndDisabled();

        if (snap.busy) {
            ImGui::Spacing();
            ImGui::TextColored(pal.text_primary, "%s", snap.busy_text.c_str());
        } else if (!snap.status_message.empty()) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, snap.status_is_error ? pal.status_err : pal.status_ok);
            ImGui::TextWrapped("%s", snap.status_message.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.text_muted, "%s", L.lbl_adb_manual_cmds);
        std::string serial_hint = !snap.adb_devices.empty() ? snap.adb_devices[0] : std::string(state.adb_addr_input);
        std::string adb_cmds = build_localized_quest_adb_commands(lang, serial_hint);
        float cp_w = std::max(118.0f, ImGui::CalcTextSize(L.btn_copy_adb_cmds).x + 20.0f);
        ImGui::SameLine(ImGui::GetContentRegionMax().x - cp_w);
        if (draw_secondary_button(pal, "##cp_adb", L.btn_copy_adb_cmds, ImVec2(cp_w, 26.0f))) {
            ImGui::SetClipboardText(adb_cmds.c_str());
            state.copied_toast_until = ImGui::GetTime() + 2.5;
        }
        static char adb_cmd_buf[2048];
        std::snprintf(adb_cmd_buf, sizeof(adb_cmd_buf), "%s", adb_cmds.c_str());
        ImGui::InputTextMultiline("##adb_cmds_box", adb_cmd_buf, sizeof(adb_cmd_buf),
                                  ImVec2(ImGui::GetContentRegionAvail().x, 144.0f),
                                  ImGuiInputTextFlags_ReadOnly);

        ImGui::Spacing();
        if (ImGui::GetTime() < state.copied_toast_until) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(pal.status_ok, "%s", L.toast_copied);
            ImGui::SameLine();
        }
        ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x - 96.0f);
        if (draw_secondary_button(pal, "##adb_close", L.btn_close, ImVec2(96.0f, 32.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // Modal 3: VUT Tracker Room Map Extraction Guided Dialog
    ImGui::SetNextWindowPos(ImVec2(width * 0.5f, height * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(650.0f, width - 40.0f), 0.0f), ImGuiCond_Always);
    if (ImGui::BeginPopupModal(L.modal_vut_title, nullptr,
                               ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        if (state.req_close_modals) { ImGui::CloseCurrentPopup(); state.req_close_modals = false; }
        ImGui::PushStyleColor(ImGuiCol_Text, pal.text_secondary);
        ImGui::TextWrapped("%s", L.vut_step1);
        ImGui::TextWrapped("%s", L.vut_step2);
        ImGui::TextWrapped("%s", L.vut_step3);
        ImGui::PopStyleColor();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        check_row(pal, L.chk_vut_tool, snap.vut_retriever_ready);
        check_row(pal, L.chk_vut_local_map, snap.vut_map_ready);
        ImGui::Spacing();

        ImGui::BeginDisabled(snap.busy);
        float go_w = std::max(142.0f, ImGui::CalcTextSize(L.btn_vut_start_pull).x + 28.0f);
        float rs_w = std::max(126.0f, ImGui::CalcTextSize(L.btn_vut_rescan_dir).x + 24.0f);
        if (draw_primary_button(pal, "##vut_go", L.btn_vut_start_pull, ImVec2(go_w, 36.0f), PrimaryTone::Monochrome)) {
            core.pull_vut_map_async();
        }
        ImGui::SameLine();
        if (draw_secondary_button(pal, "##vut_scan", L.btn_vut_rescan_dir, ImVec2(rs_w, 36.0f))) {
            core.rescan_vut_async();
        }
        ImGui::EndDisabled();

        if (snap.busy) {
            ImGui::Spacing();
            ImGui::TextColored(pal.text_primary, "%s", snap.busy_text.c_str());
        } else if (!snap.status_message.empty()) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, snap.status_is_error ? pal.status_err : pal.status_ok);
            ImGui::TextWrapped("%s", snap.status_message.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.text_muted, "%s", L.lbl_vut_manual_cmds);
        std::string vut_cmds = build_localized_vut_commands(lang, snap.vut_retriever_path);
        float cp_w = std::max(110.0f, ImGui::CalcTextSize(L.btn_copy_cmds).x + 20.0f);
        ImGui::SameLine(ImGui::GetContentRegionMax().x - cp_w);
        if (draw_secondary_button(pal, "##cp_vut", L.btn_copy_cmds, ImVec2(cp_w, 26.0f))) {
            ImGui::SetClipboardText(vut_cmds.c_str());
            state.copied_toast_until = ImGui::GetTime() + 2.5;
        }
        static char vut_cmd_buf[1536];
        std::snprintf(vut_cmd_buf, sizeof(vut_cmd_buf), "%s", vut_cmds.c_str());
        ImGui::InputTextMultiline("##vut_cmds_box", vut_cmd_buf, sizeof(vut_cmd_buf),
                                  ImVec2(ImGui::GetContentRegionAvail().x, 112.0f),
                                  ImGuiInputTextFlags_ReadOnly);

        ImGui::Spacing();
        if (ImGui::GetTime() < state.copied_toast_until) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(pal.status_ok, "%s", L.toast_copied);
            ImGui::SameLine();
        }
        ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x - 96.0f);
        if (draw_secondary_button(pal, "##vut_close", L.btn_close, ImVec2(96.0f, 32.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // Modal 4: Prerequisite Missing Prompt before SLAM Room Align
    ImGui::SetNextWindowPos(ImVec2(width * 0.5f, height * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(520.0f, width - 40.0f), 0.0f), ImGuiCond_Always);
    if (ImGui::BeginPopupModal(L.modal_prereq_title, nullptr,
                               ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        if (state.req_close_modals) { ImGui::CloseCurrentPopup(); state.req_close_modals = false; }
        ImGui::TextWrapped("%s", L.prereq_intro);
        ImGui::Spacing();
        check_row(pal, L.prereq_qp, snap.quest_calib_ready);
        check_row(pal, L.prereq_vut, snap.vut_map_ready);
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        if (!snap.quest_calib_ready) {
            float b_w = std::max(134.0f, ImGui::CalcTextSize(L.prereq_btn_adb).x + 22.0f);
            if (draw_secondary_button(pal, "##pr_adb", L.prereq_btn_adb, ImVec2(b_w, 32.0f))) {
                ImGui::CloseCurrentPopup();
                state.active_view = 1;
                state.user_picked_view = true;
                state.req_open_adb_dialog = true;
                core.refresh_adb_async();
            }
            ImGui::SameLine();
        }
        if (!snap.vut_map_ready) {
            float b_w = std::max(134.0f, ImGui::CalcTextSize(L.prereq_btn_vut).x + 22.0f);
            if (draw_secondary_button(pal, "##pr_vut", L.prereq_btn_vut, ImVec2(b_w, 32.0f))) {
                ImGui::CloseCurrentPopup();
                state.active_view = 1;
                state.user_picked_view = true;
                state.req_open_vut_dialog = true;
            }
            ImGui::SameLine();
        }
        ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x - 86.0f);
        if (draw_secondary_button(pal, "##pr_close", L.btn_close, ImVec2(86.0f, 32.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // Modal 5: Unified Diagnostics & Advanced Modal
    ImGui::SetNextWindowPos(ImVec2(width * 0.5f, height * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(660.0f, width - 40.0f), 0.0f), ImGuiCond_Always);
    if (ImGui::BeginPopupModal(diag_modal_title, nullptr,
                               ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        if (state.req_close_modals) { ImGui::CloseCurrentPopup(); state.req_close_modals = false; }
        bool dry = cfg.dry_run;
        if (ImGui::Checkbox(L.chk_dry_run, &dry)) {
            cfg.dry_run = dry;
            core.update_settings(cfg);
        }
        ImGui::Spacing();
        ImGui::TextColored(pal.text_muted, L.fmt_active_tf,
            snap.yaw_deg, snap.translation_m.x, snap.translation_m.y, snap.translation_m.z);
        if (snap.has_pending_preview) {
            ImGui::TextColored(pal.status_ok, L.fmt_preview_tf,
                snap.preview_yaw_deg, snap.preview_translation_m.x, snap.preview_translation_m.y, snap.preview_translation_m.z);
        }
        if (!snap.vut_fingerprint.empty() || !snap.qp_fingerprint.empty()) {
            ImGui::TextColored(pal.text_muted, L.fmt_fingerprint,
                snap.vut_fingerprint.empty() ? "-" : snap.vut_fingerprint.c_str(),
                snap.qp_fingerprint.empty() ? "-" : snap.qp_fingerprint.c_str());
        }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.bg_canvas);
        ImGui::PushStyleColor(ImGuiCol_Border, pal.border_subtle);
        ImGui::BeginChild("##logs", ImVec2(0.0f, 190.0f), ImGuiChildFlags_Borders);
        for (const auto& line : snap.logs) {
            ImGui::TextUnformatted(line.c_str());
        }
        ImGui::EndChild();
        ImGui::PopStyleColor(2);
        ImGui::Spacing();
        ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x - 96.0f);
        if (draw_secondary_button(pal, "##diag_close", L.btn_close, ImVec2(96.0f, 32.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    ImGui::PopStyleVar(4);
    ImGui::PopStyleColor(5);

    ImGui::End();
}

} // namespace ts
