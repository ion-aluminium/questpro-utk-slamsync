#pragma once
// Core <-> UI decoupling contract for TrackerSync (schema_version = 2).
// Shared by native Dear ImGui Desktop, SteamVR Dashboard Overlay, and future local IPC/WebView shells.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/math_types.hpp"
#include "vr/openvr_bridge.hpp"
#include "vr/qp_lan_client.hpp"

namespace ts {

struct AppSettings {
    std::string quest_host;
    std::string quest_adb_addr;
    int quest_tcp_port = 19528;
    int quest_udp_port = 19529;
    bool auto_recenter = true;
    int capture_mode = 0; // 0 = auto, 1 = manual
    int auto_frames = 5;
    bool dry_run = false;
    std::string language = "auto"; // "auto" | "en" | "zh" | "ja" | "ko"
    std::string theme = "dark";    // "dark" (Night Black) | "light" (Daylight White)
};

enum class AlignmentStage : int {
    Idle = 0,
    LoadingMaps = 1,
    CoarseAlign = 2,
    VisualLock = 3,
    SafetyCheck = 4,
    PreviewReady = 5,
    Applied = 6,
    Error = 7,
};

inline const char* alignment_stage_key(AlignmentStage st) {
    switch (st) {
        case AlignmentStage::Idle:         return "idle";
        case AlignmentStage::LoadingMaps:  return "loading_maps";
        case AlignmentStage::CoarseAlign:  return "coarse_align";
        case AlignmentStage::VisualLock:   return "visual_lock";
        case AlignmentStage::SafetyCheck:  return "safety_check";
        case AlignmentStage::PreviewReady: return "preview_ready";
        case AlignmentStage::Applied:      return "applied";
        case AlignmentStage::Error:        return "error";
    }
    return "idle";
}

struct Vec2f {
    float x = 0.0f;
    float z = 0.0f;
};

struct Vec3f {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct TrackerCanvasMarker {
    uint32_t open_vr_id = 0;
    std::string serial;
    Vec3 pos_Vraw{};
    bool valid = false;
};

// Spatial visualization cache (3D metric point clouds + floor-plane hulls) with monotonic revision.
// UI reads this without re-projecting raw point clouds when revision is unchanged.
struct SpatialMapPreview {
    uint64_t revision = 0;

    // VUT room 3D point cloud & floor footprint in Vraw frame (transformed by active/preview T_Q_Vraw at draw time)
    std::vector<Vec2f> vut_points_xz;
    std::vector<Vec3f> vut_points_3d;
    std::vector<Vec2f> vut_hull_xz;
    int vut_total_points = 0;

    // Quest Pro room 3D point cloud & floor footprint in Qraw (or gravity-leveled local frame before first align)
    std::vector<Vec2f> qp_points_xz;
    std::vector<Vec3f> qp_points_3d;
    std::vector<Vec2f> qp_hull_xz;
    int qp_total_points = 0;
    bool qp_in_qraw = false;

    // Visual-lock matched structural cluster centers in Qraw (2D + full 3D)
    std::vector<Vec2f> lock_clusters_xz;
    std::vector<Vec3f> lock_clusters_3d;

    // Live HMD pose in Qraw (2D + full 3D)
    bool has_hmd = false;
    Vec2f hmd_pos_xz{};
    Vec3f hmd_pos_3d{};
    float hmd_yaw_rad = 0.0f;
    float hmd_pitch_rad = 0.0f;

    // Live VUT trackers in Vraw (used to draw pre-align ghost -> post-align solid dot)
    std::vector<TrackerCanvasMarker> trackers;

    // Transforms for smooth canvas interpolation
    bool has_applied_transform = false;
    RigidTransform applied_T_Q_Vraw;
    bool has_preview_transform = false;
    RigidTransform preview_T_Q_Vraw;

    // Summary metrics for the 3-metric confidence strip
    double overlap_ratio = 0.0;      // [0, 1]
    double visual_confidence = 0.0;  // [0, 1]
    double edge_hit_5px_ratio = 0.0; // [0, 1]
    double median_error_mm = -1.0;
    int matched_landmarks = 0;

    // Map fingerprints (size/count hashes) for change detection
    std::string vut_fingerprint;
    std::string qp_fingerprint;
};

struct UiSnapshot {
    int schema_version = 2;

    bool steamvr_ok = false;
    bool spacecal_ok = false;
    bool spacecal_gui_running = false;
    bool quest_connected = false;
    bool quest_calib_ready = false;
    bool quest_map_ready = false;
    int quest_map_files = 0;
    std::string quest_host;
    int quest_tcp_port = 19528;
    uint64_t quest_host_rev = 0; // Incremented on auto-discovery so UI input box auto-fills cleanly
    std::string quest_transport;
    std::vector<DiscoveredQuestDaemon> discovered_quests;

    bool vut_connected = false;
    int vut_count = 0;
    bool vut_calib_ready = false;
    bool vut_map_ready = false;
    bool vut_retriever_ready = false;
    std::string vut_retriever_path;
    bool adb_ready = false;
    std::vector<std::string> adb_devices;
    std::vector<std::string> adb_unauthorized;
    std::vector<VrDeviceInfo> devices;

    AlignmentStage stage = AlignmentStage::Idle;
    int stage_step = 0; // 0..4 for progress indicator

    bool aligned = false;
    bool has_pending_preview = false;
    bool has_perm_room_anchor = false;
    bool map_changed_warning = false;

    double yaw_deg = 0.0;
    Vec3 translation_m{};
    double preview_yaw_deg = 0.0;
    Vec3 preview_translation_m{};
    double overlap_ratio = 0.0;
    double visual_confidence = 0.0;
    double edge_hit_5px_ratio = 0.0;
    int matched_landmarks = 0;

    double last_rmse_mm = -1.0;
    double last_drift_mm = -1.0;
    int last_drift_matched = 0;
    bool drift_needs_recalib = false;

    std::string vut_fingerprint;
    std::string qp_fingerprint;

    int manual_frame_count = 0;
    std::vector<std::pair<int, int>> manual_frame_features; // (index, room_3d_points)

    bool busy = false;
    std::string busy_text;
    std::string status_message;
    bool status_is_error = false;
    std::vector<std::string> logs;

    // Versioned JSON export (ready for local 127.0.0.1 WS/HTTP API or external UI shells).
    nlohmann::json to_json() const {
        return {
            {"schema_version", schema_version},
            {"stage", alignment_stage_key(stage)},
            {"stage_step", stage_step},
            {"steamvr_ok", steamvr_ok},
            {"spacecal_ok", spacecal_ok},
            {"spacecal_gui_running", spacecal_gui_running},
            {"quest_connected", quest_connected},
            {"quest_calib_ready", quest_calib_ready},
            {"quest_map_ready", quest_map_ready},
            {"quest_map_files", quest_map_files},
            {"quest_transport", quest_transport},
            {"vut_connected", vut_connected},
            {"vut_count", vut_count},
            {"vut_calib_ready", vut_calib_ready},
            {"vut_map_ready", vut_map_ready},
            {"aligned", aligned},
            {"has_pending_preview", has_pending_preview},
            {"has_perm_room_anchor", has_perm_room_anchor},
            {"map_changed_warning", map_changed_warning},
            {"yaw_deg", yaw_deg},
            {"translation_m", {translation_m.x, translation_m.y, translation_m.z}},
            {"preview_yaw_deg", preview_yaw_deg},
            {"preview_translation_m", {preview_translation_m.x, preview_translation_m.y, preview_translation_m.z}},
            {"overlap_ratio", overlap_ratio},
            {"visual_confidence", visual_confidence},
            {"edge_hit_5px_ratio", edge_hit_5px_ratio},
            {"matched_landmarks", matched_landmarks},
            {"last_rmse_mm", last_rmse_mm},
            {"last_drift_mm", last_drift_mm},
            {"drift_needs_recalib", drift_needs_recalib},
            {"vut_fingerprint", vut_fingerprint},
            {"qp_fingerprint", qp_fingerprint},
            {"manual_frame_count", manual_frame_count},
            {"busy", busy},
            {"busy_text", busy_text},
            {"status_message", status_message},
            {"status_is_error", status_is_error},
        };
    }
};

// Decoupled service interface consumed by Desktop UI, SteamVR Overlay, and future local IPC adapters.
class ICoreService {
public:
    virtual ~ICoreService() = default;

    virtual AppSettings settings() const = 0;
    virtual void update_settings(const AppSettings& s) = 0;

    virtual UiSnapshot get_snapshot() = 0;
    virtual SpatialMapPreview get_spatial_preview() = 0;

    virtual void scan_quest_devices_async() = 0;
    virtual void discover_and_connect_quest_async(const std::string& host_override = "") = 0;
    virtual void refresh_adb_async() = 0;
    virtual void pull_quest_adb_async(const std::string& adb_addr_override = "") = 0;
    virtual void install_quest_apk_async(const std::string& adb_addr_override = "") = 0;
    virtual void pull_vut_map_async() = 0;
    virtual void rescan_vut_async() = 0;

    // Two-step spatial alignment: solve into preview -> explicit user apply (or discard).
    virtual void start_spatial_align_async(int num_frames, bool auto_apply = false) = 0;
    virtual void apply_preview_alignment_async() = 0;
    virtual void discard_preview_alignment() = 0;

    // Manual frame capture fallback & solve.
    virtual void capture_manual_frame_async() = 0;
    virtual void clear_manual_frames() = 0;
    virtual void solve_manual_frames_async(bool auto_apply = false) = 0;

    // Runtime sync, verification, and atomic rollback.
    virtual void recenter_sync_async() = 0;
    virtual void drift_check_async() = 0;
    virtual void rollback_async() = 0;
    virtual void install_native_driver_async() = 0;
};

} // namespace ts
