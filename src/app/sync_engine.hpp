#pragma once
// Low-load thread-safe spatial alignment engine implementing ICoreService.
// Alignment method: Headset Camera Images + Dual-SLAM (Quest Pro mapdb <-> VUT map_*.db).
// Supports:
// - Guided Quest Pro connect (UDP subnet discovery + IP + ADB fallback + APK install + mapdb sync)
// - Versioned 2D floor-plane SpatialMapPreview cache for Desktop & SteamVR Overlay
// - Two-step spatial alignment (4-stage solve -> PreviewReady -> guarded Apply) + manual fallback
// - Fast recenter sync, 1-frame visual/geometric drift check, background auto-recenter, rollback.

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app/core_service.hpp"
#include "core/math_types.hpp"
#include "vision/qp_camera.hpp"
#include "vision/slam_align.hpp"
#include "vr/openvr_bridge.hpp"
#include "vr/qp_lan_client.hpp"
#include "vr/spacecal_ipc.hpp"

namespace ts {

struct CapturedFrameRecord {
    int index = 0;
    HeadsetImageFrame image_frame;
    QuestHeadPose head_pose;
    double capture_ms = 0.0;
};

struct PendingAlignment {
    bool valid = false;
    RigidTransform T_Q_Vraw;
    double median_error_mm = -1.0;
    double overlap_ratio = 0.0;
    double visual_confidence = 0.0;
    double edge_hit_5px_ratio = 0.0;
    int matched_landmarks = 0;
    bool has_anchor_pose = false;
    RigidTransform anchor_raw_hmd;
    QuestHeadPose anchor_head_pose;
};

class SyncEngine final : public ICoreService {
public:
    explicit SyncEngine(std::string repo_root);
    ~SyncEngine() override;

    SyncEngine(const SyncEngine&) = delete;
    SyncEngine& operator=(const SyncEngine&) = delete;

    void start_background();
    void stop_background();

    AppSettings settings() const override;
    void update_settings(const AppSettings& s) override;

    // Attach shared OpenVRBridge from UI host (no duplicate VR_Init).
    void set_shared_vr(OpenVRBridge* vr);

    // Read-only snapshots for UI (cached mtimes/checks -> near-0% idle CPU).
    UiSnapshot get_snapshot() override;
    SpatialMapPreview get_spatial_preview() override;

    // Synchronous read-only CLI status print.
    std::string format_cli_status();

    // Async user actions (serialized internally, never freeze UI).
    void scan_quest_devices_async() override;
    void discover_and_connect_quest_async(const std::string& host_override = "") override;
    void refresh_adb_async() override;
    void pull_quest_adb_async(const std::string& adb_addr_override = "") override;
    void install_quest_apk_async(const std::string& adb_addr_override = "") override;
    void pull_vut_map_async() override;
    void rescan_vut_async() override;

    void start_spatial_align_async(int num_frames, bool auto_apply = false) override;
    void apply_preview_alignment_async() override;
    void discard_preview_alignment() override;

    void capture_manual_frame_async() override;
    void clear_manual_frames() override;
    void solve_manual_frames_async(bool auto_apply = false) override;

    void recenter_sync_async() override;
    void drift_check_async() override;
    void rollback_async() override;
    void install_native_driver_async() override;

    // Compatibility alias for direct one-step auto align
    void start_auto_calibrate_async(int num_frames) { start_spatial_align_async(num_frames, false); }

private:
    std::string path_perm_calib() const { return repo_root_ + "/captures/permanent_room_calib.json"; }
    std::string path_backup() const { return repo_root_ + "/captures/spacecal_backup.json"; }
    std::string path_qp_calib() const { return repo_root_ + "/captures/quest_pro/online_calibration.json"; }
    std::string path_qp_mapdb() const { return repo_root_ + "/captures/quest_pro/mapdb"; }
    std::string path_local_cfg() const { return repo_root_ + "/config/local.json"; }

    void load_settings();
    void save_settings();
    void load_permanent_calib();
    void refresh_asset_flags(bool force);
    void rebuild_cached_map_previews_unlocked();
    void set_stage(AlignmentStage stage, int step, const std::string& busy_label = "");
    void push_log(const std::string& line);
    void set_status(const std::string& msg, bool is_error = false);
    bool begin_action(const std::string& label);
    void end_action();
    void launch_action(const std::string& label, std::function<void()> fn);
    void wait_for_head_stability(int max_wait_ms = 1200);

    bool capture_one_frame_sync(CapturedFrameRecord& out, std::string& err_out);
    bool solve_frames_to_preview_sync(const std::vector<CapturedFrameRecord>& frames, std::string& msg_out);
    bool apply_pending_alignment_sync(std::string& msg_out);
    bool recenter_sync_internal(std::string& msg_out);
    void watcher_loop();

    std::string repo_root_;
    mutable std::mutex mtx_;
    std::atomic<bool> action_busy_{false};
    AppSettings settings_;
    OpenVRBridge* shared_vr_ = nullptr;

    std::atomic<bool> stop_{false};
    std::thread watcher_;
    std::thread action_thread_;

    AlignmentStage stage_ = AlignmentStage::Idle;
    int stage_step_ = 0;

    bool busy_ = false;
    std::string busy_text_;
    std::string status_message_;
    bool status_is_error_ = false;
    std::deque<std::string> logs_;

    // Cached device & asset state
    bool quest_connected_ = false;
    std::string quest_transport_;
    uint64_t quest_host_rev_ = 1;
    std::vector<DiscoveredQuestDaemon> discovered_quests_;
    bool quest_calib_ready_ = false;
    bool quest_map_ready_ = false;
    int quest_map_files_ = 0;
    bool adb_ready_ = false;
    std::vector<std::string> adb_devices_;
    std::vector<std::string> adb_unauthorized_;
    VutAssetStatus vut_assets_;
    std::string vut_fingerprint_;
    std::string qp_fingerprint_;
    std::string saved_vut_fingerprint_;
    bool map_changed_warning_ = false;

    std::atomic<int64_t> last_asset_check_ms_{0};
    std::atomic<int64_t> last_vut_scan_ms_{0};
    int64_t last_vr_poll_ms_ = 0;
    int64_t last_pipe_poll_ms_ = 0;
    int64_t last_recenter_attempt_ms_ = 0;
    bool steamvr_ok_ = false;
    bool spacecal_ok_ = false;
    bool spacecal_gui_running_ = false;
    std::vector<VrDeviceInfo> cached_devices_;
    std::map<uint32_t, ShmemDevicePose> cached_shmem_;

    // Cached maps & 3D spatial visualization cache
    VutSlamMap cached_vut_map_;
    std::string cached_vut_map_path_;
    QuestProSlamMap cached_qp_map_;
    bool has_cached_qp_map_ = false;
    bool attempted_qp_to_vut_ = false;
    bool has_cached_qp_to_vut_ = false;
    RigidTransform cached_T_Vraw_QPmapdb_;
    SpatialMapPreview spatial_preview_;

    // Calibration state
    bool has_perm_calib_ = false;
    bool has_last_calib_ = false;
    RigidTransform perm_T_qpMap_vutMap_;
    RigidTransform last_T_Q_Vraw_;
    PendingAlignment pending_;

    double last_rmse_mm_ = -1.0;
    double last_overlap_ratio_ = 0.0;
    double last_visual_confidence_ = 0.0;
    double last_edge_hit_5px_ratio_ = 0.0;
    int last_matched_landmarks_ = 0;

    double last_drift_mm_ = -1.0;
    int last_drift_matched_ = 0;
    bool drift_needs_recalib_ = false;

    // Auto-recenter baseline
    bool has_synced_ref_ = false;
    RigidTransform last_synced_T_Qraw_qpMap_;
    int pending_jump_ticks_ = 0;

    // Cached Quest Pro calibration JSON
    std::map<std::string, QuestProCameraCalib> qp_cams_;
    std::vector<CapturedFrameRecord> manual_frames_;
};

} // namespace ts
