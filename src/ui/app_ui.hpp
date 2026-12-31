#pragma once
// Dear ImGui interface shared by both Desktop window and SteamVR Overlay.
// Strictly decoupled from SyncEngine via ICoreService.

#include <cstdint>
#include <functional>

#include "app/core_service.hpp"

namespace ts {

// Optional desktop frameless window callbacks (inactive when rendering inside SteamVR Overlay)
struct WindowHostCallbacks {
    bool is_desktop = false;
    bool is_maximized = false;
    std::function<void()> on_minimize;
    std::function<void()> on_toggle_maximize;
    std::function<void()> on_close;
    std::function<void()> on_begin_drag;
};

struct UiViewState {
    int active_view = 0; // 0 = Spatial Alignment, 1 = Devices & Maps
    bool user_picked_view = false;
    char host_input[128] = {};
    uint64_t last_host_rev = 0;
    bool initialized = false;

    // Smooth damped 3D point-cloud viewport & artistic-to-exact fitting animation state
    bool cam_initialized = false;
    float view_cx = 0.0f;
    float view_cy = 1.0f;
    float view_cz = 0.0f;
    float view_radius = 2.6f;
    float view_scale = 70.0f; // legacy px per meter (kept for compatibility)
    float cam_yaw_rad = 0.62f;
    float cam_pitch_rad = 0.50f;
    float cam_zoom = 1.0f;
    bool cam_user_orbited = false;
    uint64_t last_preview_rev = 0;
    float snap_anim_t = 0.0f; // starts at 0.0 for smooth launch convergence into exact fitted pose
    bool intro_fit_started = false;
    float align_color_blend = 0.0f;
    float hmd_yaw_smooth = 0.0f;
    bool hmd_yaw_init = false;

    // Top-bar sliding tab indicator, view cross-fade, theme crossfade, and pipeline progress motion state
    bool tab_pill_init = false;
    float tab_pill_t = 0.0f;
    int prev_active_view = 0;
    float view_fade_t = 1.0f;
    float pipeline_progress = 0.0f;
    bool theme_init = false;
    float theme_light_t = 0.0f; // 0.0 = Night Black, 1.0 = Daylight White
    int last_applied_theme = -1;

    // Guided modal dialog state (including unified Diagnostics modal so root window never scrolls)
    bool req_open_guide = false;
    bool req_open_adb_dialog = false;
    bool req_open_vut_dialog = false;
    bool req_open_prereq_dialog = false;
    bool req_open_diagnostics = false;
    bool req_close_modals = false;
    float modal_alpha = 0.0f;
    bool any_modal_was_open = false;
    char adb_addr_input[128] = {};
    double copied_toast_until = 0.0;
};

void apply_trackersync_theme(bool is_light = false);
void render_trackersync_ui(
    ICoreService& core,
    UiViewState& state,
    float width,
    float height,
    const WindowHostCallbacks* host = nullptr
);

} // namespace ts
