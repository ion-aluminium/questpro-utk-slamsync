#include "app/sync_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "vr/spacecal_ipc.hpp"

namespace ts {
namespace {

int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string short_time() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm lt{};
    localtime_s(&lt, &tt);
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H:%M:%S", &lt);
    return buf;
}

std::string strip_port(const std::string& addr) {
    auto pos = addr.find(':');
    return (pos == std::string::npos) ? addr : addr.substr(0, pos);
}

std::string trim_ws(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) b++;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) e--;
    return s.substr(b, e - b);
}

void parse_host_and_port(const std::string& input, std::string& host_out, int& port_inout) {
    std::string t = trim_ws(input);
    auto pos = t.rfind(':');
    if (pos != std::string::npos && pos > 0 && pos + 1 < t.size()) {
        host_out = t.substr(0, pos);
        try {
            int p = std::stoi(t.substr(pos + 1));
            if (p > 0 && p <= 65535) port_inout = p;
        } catch (...) {
        }
    } else {
        host_out = t;
    }
}

const VrDeviceInfo* find_hmd_device(const std::vector<VrDeviceInfo>& devs) {
    for (const auto& d : devs) {
        if (d.open_vr_id == 0 || d.role_hint == "hmd") return &d;
    }
    return nullptr;
}

std::vector<Vec2f> to_vec2f_xz(const std::vector<Vec3>& pts) {
    std::vector<Vec2f> out;
    out.reserve(pts.size());
    for (const auto& p : pts) {
        out.push_back(Vec2f{static_cast<float>(p.x), static_cast<float>(p.z)});
    }
    return out;
}

std::vector<Vec3f> to_vec3f(const std::vector<Vec3>& pts) {
    std::vector<Vec3f> out;
    out.reserve(pts.size());
    for (const auto& p : pts) {
        out.push_back(Vec3f{static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)});
    }
    return out;
}

std::string compute_file_fingerprint(const std::string& path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (path.empty() || !fs::is_regular_file(path, ec)) return "";
    auto sz = fs::file_size(path, ec);
    auto mt = fs::last_write_time(path, ec).time_since_epoch().count();
    std::string fname = fs::path(path).filename().string();
    uint64_t h = 14695981039346656037ull;
    auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ull; };
    for (unsigned char c : fname) mix(c);
    mix(static_cast<uint64_t>(sz));
    mix(static_cast<uint64_t>(mt));
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%s#%08llx", fname.c_str(), static_cast<unsigned long long>(h & 0xffffffffull));
    return buf;
}

std::string compute_mapdb_fingerprint(const std::string& dir, int& relevant_count_out) {
    namespace fs = std::filesystem;
    relevant_count_out = 0;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return "";
    uint64_t total_bytes = 0;
    uint64_t h = 14695981039346656037ull;
    auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ull; };
    std::vector<std::pair<std::string, uint64_t>> entries;
    for (const auto& ent : fs::directory_iterator(dir, ec)) {
        if (!ent.is_regular_file(ec)) continue;
        std::string name = ent.path().filename().string();
        if (name.rfind("nd_", 0) != 0) continue;
        bool rel = (name.size() >= 11 && name.compare(name.size() - 11, 11, "_16.mapdata") == 0) ||
                   (name.size() >= 10 && name.compare(name.size() - 10, 10, "_3.mapdata") == 0) ||
                   (name.size() >= 10 && name.compare(name.size() - 10, 10, "_1.mapdata") == 0);
        if (!rel) continue;
        uint64_t sz = static_cast<uint64_t>(ent.file_size(ec));
        entries.emplace_back(name, sz);
        total_bytes += sz;
        relevant_count_out++;
    }
    if (entries.empty()) return "";
    std::sort(entries.begin(), entries.end());
    for (const auto& [name, sz] : entries) {
        for (unsigned char c : name) mix(c);
        mix(sz);
    }
    char buf[48];
    std::snprintf(buf, sizeof(buf), "mapdb:%d#%08llx", relevant_count_out, static_cast<unsigned long long>(h & 0xffffffffull));
    (void)total_bytes;
    return buf;
}

} // namespace

SyncEngine::SyncEngine(std::string repo_root) : repo_root_(std::move(repo_root)) {
    load_settings();
    load_permanent_calib();
    refresh_asset_flags(true);
    push_log("Ready.");
}

SyncEngine::~SyncEngine() {
    stop_background();
}

void SyncEngine::load_settings() {
    namespace fs = std::filesystem;
    if (fs::exists(path_local_cfg())) {
        try {
            std::ifstream ifs(path_local_cfg());
            nlohmann::json j;
            ifs >> j;
            settings_.quest_host = j.value("quest_host", settings_.quest_host);
            settings_.quest_adb_addr = j.value("quest_adb_addr", settings_.quest_adb_addr);
            settings_.quest_tcp_port = j.value("quest_tcp_port", settings_.quest_tcp_port);
            settings_.quest_udp_port = j.value("quest_udp_port", settings_.quest_udp_port);
            settings_.auto_recenter = j.value("auto_recenter", settings_.auto_recenter);
            settings_.capture_mode = j.value("capture_mode", settings_.capture_mode);
            settings_.auto_frames = std::clamp(j.value("auto_frames", settings_.auto_frames), 3, 9);
            settings_.dry_run = j.value("dry_run", settings_.dry_run);
            settings_.language = j.value("language", settings_.language);
            std::string th = j.value("theme", settings_.theme);
            settings_.theme = (th == "light") ? "light" : "dark";
        } catch (...) {
        }
    }
    if (settings_.quest_host.empty() && fs::exists(repo_root_ + "/config/local.yaml")) {
        std::ifstream ifs(repo_root_ + "/config/local.yaml");
        std::string line;
        while (std::getline(ifs, line)) {
            if (line.find("quest_pro_adb_addr") != std::string::npos) {
                auto q1 = line.find('"');
                auto q2 = line.rfind('"');
                if (q1 != std::string::npos && q2 > q1 + 1) {
                    settings_.quest_adb_addr = line.substr(q1 + 1, q2 - q1 - 1);
                    settings_.quest_host = strip_port(settings_.quest_adb_addr);
                }
            }
        }
    }
}

void SyncEngine::save_settings() {
    namespace fs = std::filesystem;
    fs::path p(path_local_cfg());
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    nlohmann::json j = {
        {"quest_host", settings_.quest_host},
        {"quest_adb_addr", settings_.quest_adb_addr},
        {"quest_tcp_port", settings_.quest_tcp_port},
        {"quest_udp_port", settings_.quest_udp_port},
        {"auto_recenter", settings_.auto_recenter},
        {"capture_mode", settings_.capture_mode},
        {"auto_frames", settings_.auto_frames},
        {"dry_run", settings_.dry_run},
        {"language", settings_.language},
        {"theme", settings_.theme},
    };
    std::ofstream ofs(path_local_cfg(), std::ios::trunc);
    if (ofs) ofs << j.dump(2);
}

void SyncEngine::load_permanent_calib() {
    namespace fs = std::filesystem;
    if (fs::exists(path_perm_calib())) {
        try {
            std::ifstream ifs(path_perm_calib());
            nlohmann::json j;
            ifs >> j;
            if (j.contains("T_qpMap_vutMap") && j["T_qpMap_vutMap"].is_object()) {
                perm_T_qpMap_vutMap_ = RigidTransform::from_json(j["T_qpMap_vutMap"]);
                has_perm_calib_ = true;
            }
            if (j.contains("T_Q_Vraw") && j["T_Q_Vraw"].is_object()) {
                last_T_Q_Vraw_ = RigidTransform::from_json(j["T_Q_Vraw"]);
                has_last_calib_ = true;
                stage_ = AlignmentStage::Applied;
            }
            if (j.contains("refine") && j["refine"].is_object()) {
                last_rmse_mm_ = j["refine"].value("rmse_mm", last_rmse_mm_);
                last_overlap_ratio_ = j["refine"].value("overlap_ratio", last_overlap_ratio_);
                last_visual_confidence_ = j["refine"].value("visual_confidence", last_visual_confidence_);
                last_edge_hit_5px_ratio_ = j["refine"].value("edge_hit_5px_ratio", last_edge_hit_5px_ratio_);
                last_matched_landmarks_ = j["refine"].value("n_inliers", last_matched_landmarks_);
            }
            saved_vut_fingerprint_ = j.value("vut_fingerprint", std::string{});
            if (j.contains("raw_hmd") && j.contains("quest_pro_adb") && j["quest_pro_adb"].value("valid", false)) {
                RigidTransform raw_hmd = RigidTransform::from_json(j["raw_hmd"]);
                auto qp = j["quest_pro_adb"];
                Vec3 p{qp["position_m"].at(0).get<double>(), qp["position_m"].at(1).get<double>(), qp["position_m"].at(2).get<double>()};
                Quat q = Quat::canonicalize(qp["rotation_xyzw"].at(0).get<double>(), qp["rotation_xyzw"].at(1).get<double>(),
                                            qp["rotation_xyzw"].at(2).get<double>(), qp["rotation_xyzw"].at(3).get<double>());
                RigidTransform T_qp_h{"QP_NATIVE", "H", p, q};
                last_synced_T_Qraw_qpMap_ = RigidTransform::from_hmd_pair_4dof(raw_hmd, T_qp_h);
                has_synced_ref_ = true;
            }
        } catch (...) {
        }
    }
    if (!has_last_calib_ && fs::exists(path_backup())) {
        try {
            std::ifstream ifs(path_backup());
            nlohmann::json bj;
            ifs >> bj;
            if (bj.value("applied_enabled", false) && bj.contains("applied_T_Q_Vraw") && bj["applied_T_Q_Vraw"].is_object()) {
                last_T_Q_Vraw_ = RigidTransform::from_json(bj["applied_T_Q_Vraw"]);
                has_last_calib_ = true;
                stage_ = AlignmentStage::Applied;
            }
        } catch (...) {
        }
    }
}

void SyncEngine::rebuild_cached_map_previews_unlocked() {
    if (!cached_vut_map_.points.empty()) {
        std::vector<Vec3> vpts;
        vpts.reserve(cached_vut_map_.points.size());
        for (const auto& mp : cached_vut_map_.points) vpts.push_back(mp.pos_V);
        auto v_ds = downsample_room_points_xz(vpts, 420);
        spatial_preview_.vut_points_xz = to_vec2f_xz(v_ds);
        spatial_preview_.vut_points_3d = to_vec3f(v_ds);
        spatial_preview_.vut_hull_xz = to_vec2f_xz(compute_convex_hull_xz(vpts));
        spatial_preview_.vut_total_points = static_cast<int>(vpts.size());
    }
    if (has_cached_qp_map_ && !cached_qp_map_.points_leveled.empty() && !spatial_preview_.qp_in_qraw) {
        // When both maps and a saved room calibration exist on startup, compute exact 4DoF QP_MAPDB -> Vraw
        // registration once so the two 3D point clouds render in the exact same Qraw coordinate frame.
        if (!attempted_qp_to_vut_ && !cached_vut_map_.points.empty() && has_last_calib_) {
            attempted_qp_to_vut_ = true;
            SlamAlignOptions reg_opts;
            reg_opts.yaw_step_deg = 4.0;
            SlamAlignResult rr = align_room_clouds_4dof(cached_qp_map_.points_leveled, cached_vut_map_, nullptr, reg_opts);
            if (rr.success && rr.overlap_ratio >= 0.25) {
                cached_T_Vraw_QPmapdb_ = rr.T_Q_Vraw.inverse();
                has_cached_qp_to_vut_ = true;
            }
        }
        std::vector<Vec3> qp_disp = cached_qp_map_.points_leveled;
        if (has_cached_qp_to_vut_ && has_last_calib_) {
            RigidTransform T_Q_QPmapdb = last_T_Q_Vraw_.compose(cached_T_Vraw_QPmapdb_);
            for (auto& p : qp_disp) p = T_Q_QPmapdb.apply(p);
            spatial_preview_.qp_in_qraw = true;
            if (spatial_preview_.lock_clusters_3d.empty() && !cached_vut_map_.points.empty()) {
                auto lc = extract_visual_lock_clusters(qp_disp, cached_vut_map_, last_T_Q_Vraw_, 6);
                spatial_preview_.lock_clusters_xz = to_vec2f_xz(lc);
                spatial_preview_.lock_clusters_3d = to_vec3f(lc);
            }
        }
        auto q_ds = downsample_room_points_xz(qp_disp, 420);
        spatial_preview_.qp_points_xz = to_vec2f_xz(q_ds);
        spatial_preview_.qp_points_3d = to_vec3f(q_ds);
        spatial_preview_.qp_hull_xz = to_vec2f_xz(compute_convex_hull_xz(qp_disp));
        spatial_preview_.qp_total_points = static_cast<int>(qp_disp.size());
    }
    spatial_preview_.has_applied_transform = has_last_calib_;
    spatial_preview_.applied_T_Q_Vraw = last_T_Q_Vraw_;
    spatial_preview_.has_preview_transform = pending_.valid;
    if (pending_.valid) {
        spatial_preview_.preview_T_Q_Vraw = pending_.T_Q_Vraw;
        spatial_preview_.overlap_ratio = pending_.overlap_ratio;
        spatial_preview_.visual_confidence = pending_.visual_confidence;
        spatial_preview_.edge_hit_5px_ratio = pending_.edge_hit_5px_ratio;
        spatial_preview_.median_error_mm = pending_.median_error_mm;
        spatial_preview_.matched_landmarks = pending_.matched_landmarks;
    } else if (has_last_calib_) {
        spatial_preview_.overlap_ratio = last_overlap_ratio_;
        spatial_preview_.visual_confidence = last_visual_confidence_;
        spatial_preview_.edge_hit_5px_ratio = last_edge_hit_5px_ratio_;
        spatial_preview_.median_error_mm = last_rmse_mm_;
        spatial_preview_.matched_landmarks = last_matched_landmarks_;
    }
    spatial_preview_.vut_fingerprint = vut_fingerprint_;
    spatial_preview_.qp_fingerprint = qp_fingerprint_;
    spatial_preview_.revision++;
}

void SyncEngine::refresh_asset_flags(bool force) {
    int64_t now = steady_ms();
    int64_t prev_asset = last_asset_check_ms_.load();
    if (!force && prev_asset > 0 && (now - prev_asset) < 5000) return;
    last_asset_check_ms_.store(now);

    namespace fs = std::filesystem;
    bool need_cam_load = force;
    std::string prev_vut_fp, prev_qp_fp;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        if (qp_cams_.empty()) need_cam_load = true;
        prev_vut_fp = vut_fingerprint_;
        prev_qp_fp = qp_fingerprint_;
    }

    bool qcal_ok = false;
    std::map<std::string, QuestProCameraCalib> loaded_cams;
    bool did_load_cams = false;
    std::string qp_path = path_qp_calib();
    if (fs::is_regular_file(qp_path)) {
        if (need_cam_load) {
            try {
                loaded_cams = load_quest_pro_calibrations(qp_path);
                qcal_ok = (loaded_cams.count("0") > 0 && loaded_cams.count("1") > 0);
                did_load_cams = true;
            } catch (...) {
                qcal_ok = false;
            }
        } else {
            std::lock_guard<std::mutex> lock(mtx_);
            qcal_ok = (qp_cams_.count("0") > 0 && qp_cams_.count("1") > 0);
        }
    }

    int64_t prev_vut = last_vut_scan_ms_.load();
    bool do_vut_scan = force || prev_vut == 0 || (now - prev_vut) >= 60000;
    VutAssetStatus vut;
    if (do_vut_scan) {
        vut = discover_vut_assets(repo_root_);
        last_vut_scan_ms_.store(now);
    } else {
        std::lock_guard<std::mutex> lock(mtx_);
        vut = vut_assets_;
    }

    // Check map fingerprints & lazily reload cached maps only on change
    std::string new_vut_fp = vut.map_found ? compute_file_fingerprint(vut.map_path) : "";
    bool reload_vut = vut.map_found && !new_vut_fp.empty() && (new_vut_fp != prev_vut_fp);
    VutSlamMap new_vut_map;
    bool vut_map_loaded = false;
    if (reload_vut) {
        std::string err;
        vut_map_loaded = load_vut_slam_map(vut.map_path, new_vut_map, err);
    }

    int local_qp_files = 0;
    std::string new_qp_fp = compute_mapdb_fingerprint(path_qp_mapdb(), local_qp_files);
    bool reload_qp = !new_qp_fp.empty() && (new_qp_fp != prev_qp_fp);
    QuestProSlamMap new_qp_map;
    bool qp_map_loaded = false;
    if (reload_qp) {
        std::string err;
        qp_map_loaded = load_quest_pro_mapdb(path_qp_mapdb(), new_qp_map, err);
    }

    std::string adb_exe = find_adb_executable();

    std::lock_guard<std::mutex> lock(mtx_);
    adb_ready_ = !adb_exe.empty();
    if (did_load_cams) qp_cams_ = std::move(loaded_cams);
    quest_calib_ready_ = qcal_ok;
    if (do_vut_scan) vut_assets_ = std::move(vut);
    if (local_qp_files > 0) {
        quest_map_ready_ = true;
        if (quest_map_files_ < local_qp_files) quest_map_files_ = local_qp_files;
    }

    bool preview_dirty = false;
    if (vut_map_loaded) {
        cached_vut_map_ = std::move(new_vut_map);
        cached_vut_map_path_ = vut_assets_.map_path;
        vut_fingerprint_ = new_vut_fp;
        preview_dirty = true;
    } else if (!vut_assets_.map_found && !vut_fingerprint_.empty()) {
        vut_fingerprint_.clear();
        cached_vut_map_ = {};
        preview_dirty = true;
    }
    if (qp_map_loaded) {
        cached_qp_map_ = std::move(new_qp_map);
        has_cached_qp_map_ = true;
        qp_fingerprint_ = new_qp_fp;
        preview_dirty = true;
    }

    map_changed_warning_ = (!saved_vut_fingerprint_.empty() && !vut_fingerprint_.empty() &&
                            saved_vut_fingerprint_ != vut_fingerprint_);

    if (preview_dirty || spatial_preview_.revision == 0) {
        rebuild_cached_map_previews_unlocked();
    }
}

void SyncEngine::set_stage(AlignmentStage stage, int step, const std::string& busy_label) {
    std::lock_guard<std::mutex> lock(mtx_);
    stage_ = stage;
    stage_step_ = step;
    if (!busy_label.empty()) busy_text_ = busy_label;
}

void SyncEngine::push_log(const std::string& line) {
    std::lock_guard<std::mutex> lock(mtx_);
    logs_.push_front("[" + short_time() + "] " + line);
    while (logs_.size() > 40) logs_.pop_back();
}

void SyncEngine::set_status(const std::string& msg, bool is_error) {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        status_message_ = msg;
        status_is_error_ = is_error;
    }
    push_log(msg);
}

bool SyncEngine::begin_action(const std::string& label) {
    if (action_busy_.exchange(true, std::memory_order_acq_rel)) return false;
    std::lock_guard<std::mutex> lock(mtx_);
    busy_ = true;
    busy_text_ = label;
    return true;
}

void SyncEngine::end_action() {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        busy_ = false;
        busy_text_.clear();
    }
    action_busy_.store(false, std::memory_order_release);
}

void SyncEngine::launch_action(const std::string& label, std::function<void()> fn) {
    if (!begin_action(label)) return;
    if (action_thread_.joinable()) {
        action_thread_.join();
    }
    action_thread_ = std::thread([this, task = std::move(fn)]() {
        task();
        end_action();
    });
}

void SyncEngine::wait_for_head_stability(int max_wait_ms) {
    int waited = 0;
    bool have_prev = false;
    RigidTransform prev;
    while (waited < max_wait_ms && !stop_.load()) {
        OpenVRBridge* vr = nullptr;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            vr = shared_vr_;
        }
        std::vector<VrDeviceInfo> devs;
        std::string err;
        bool ok = false;
        if (vr && vr->is_initialized()) {
            ok = vr->poll_devices(devs, err);
        } else {
            OpenVRBridge tmp;
            if (tmp.init(false, err)) ok = tmp.poll_devices(devs, err);
        }
        if (ok) {
            if (const VrDeviceInfo* hmd = find_hmd_device(devs); hmd && hmd->pose_valid) {
                if (have_prev) {
                    auto st = check_head_stability(prev, hmd->raw_pose, 0.12);
                    bool vut_stable = true;
                    std::map<uint32_t, ShmemDevicePose> shm;
                    std::string serr;
                    if (spacecal_read_shmem_poses(shm, serr)) {
                        for (const auto& d : devs) {
                            if (d.role_hint != "vut_tracker" || !d.connected) continue;
                            auto it = shm.find(d.open_vr_id);
                            if (it != shm.end() && it->second.valid) {
                                if (it->second.linear_speed_mps > 0.12 || it->second.angular_speed_dps > 30.0) {
                                    vut_stable = false;
                                    break;
                                }
                            }
                        }
                    }
                    if (st.is_stable && vut_stable) return;
                }
                prev = hmd->raw_pose;
                have_prev = true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        waited += 120;
    }
}

AppSettings SyncEngine::settings() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return settings_;
}

void SyncEngine::update_settings(const AppSettings& s) {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        bool lang_changed = (settings_.language != s.language);
        settings_ = s;
        settings_.auto_frames = std::clamp(settings_.auto_frames, 3, 9);
        if (lang_changed && !busy_) {
            status_message_.clear();
            status_is_error_ = false;
        }
    }
    save_settings();
}

void SyncEngine::set_shared_vr(OpenVRBridge* vr) {
    std::lock_guard<std::mutex> lock(mtx_);
    shared_vr_ = vr;
}

void SyncEngine::start_background() {
    if (watcher_.joinable()) return;
    stop_.store(false);
    watcher_ = std::thread(&SyncEngine::watcher_loop, this);
}

void SyncEngine::stop_background() {
    stop_.store(true);
    if (watcher_.joinable()) watcher_.join();
    if (action_thread_.joinable()) action_thread_.join();
}

void SyncEngine::watcher_loop() {
    RigidTransform pending_T_now;
    bool has_pending_jump = false;
    int64_t last_quest_poll_ms = 0;

    while (!stop_.load()) {
        // Responsive 150 ms background tick for live UI poses & rapid controller-recenter detection (<0.1% idle CPU)
        for (int i = 0; i < 3 && !stop_.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        if (stop_.load()) break;

        int64_t now = steady_ms();

        // 1. Background asset check (every 5s internally; NEVER runs on UI thread)
        refresh_asset_flags(false);

        // 2. Background SteamVR device + shmem pose + driver pipe status poll (NEVER runs on UI thread)
        OpenVRBridge* vr = nullptr;
        bool do_pipe = false;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            vr = shared_vr_;
            if (now - last_pipe_poll_ms_ >= 1800) {
                do_pipe = true;
                last_pipe_poll_ms_ = now;
            }
        }

        std::vector<VrDeviceInfo> devs_live;
        bool vr_ok = false;
        std::string verr;
        if (vr && vr->is_initialized()) {
            vr_ok = vr->poll_devices(devs_live, verr);
        }

        std::map<uint32_t, ShmemDevicePose> shm_live;
        if (vr_ok) {
            std::string serr;
            spacecal_read_shmem_poses(shm_live, serr);
        }

        bool pipe_ok = false;
        bool gui_running = false;
        if (do_pipe) {
            uint32_t ver = 0;
            std::string perr;
            pipe_ok = spacecal_handshake(ver, perr);
            gui_running = (active_driver_backend() != DriverBackend::NativeTrackerSync) && is_spacecal_gui_running();
        }

        {
            std::lock_guard<std::mutex> lock(mtx_);
            steamvr_ok_ = vr_ok;
            if (vr_ok) {
                cached_devices_ = devs_live;
                cached_shmem_ = std::move(shm_live);
            } else {
                cached_devices_.clear();
                cached_shmem_.clear();
            }
            if (do_pipe) {
                spacecal_ok_ = pipe_ok;
                spacecal_gui_running_ = gui_running;
            }
        }

        // 3. Quest Pro LAN headpose & controller-recenter watcher (every 350 ms)
        if (now - last_quest_poll_ms < 350) continue;
        last_quest_poll_ms = now;

        AppSettings s = settings();
        bool perm_ready = false;
        bool drv_ok = false;
        bool gui_blocking = false;
        int64_t last_rec_ms = 0;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            perm_ready = has_perm_calib_;
            drv_ok = spacecal_ok_;
            gui_blocking = spacecal_gui_running_;
            last_rec_ms = last_recenter_attempt_ms_;
        }
        if (s.quest_host.empty()) continue;
        if (action_busy_.exchange(true, std::memory_order_acq_rel)) continue;
        struct ActionGuard {
            std::atomic<bool>& flag;
            ~ActionGuard() { flag.store(false, std::memory_order_release); }
        } action_guard{action_busy_};

        std::vector<VrDeviceInfo> devs_pre = devs_live;
        bool pre_ok = vr_ok;
        QuestHeadPose hp = qp_lan_headpose(s.quest_host, s.quest_tcp_port, 900);
        bool do_recenter = false;
        if (hp.valid) {
            {
                std::lock_guard<std::mutex> lock(mtx_);
                quest_connected_ = true;
                quest_transport_ = "LAN";
            }
            std::vector<VrDeviceInfo> devs_post;
            std::string verr_post;
            bool cooldown_ok = (now - last_rec_ms) >= 2500;
            if (s.auto_recenter && perm_ready && drv_ok && !gui_blocking && cooldown_ok &&
                vr && vr->is_initialized() && vr->poll_devices(devs_post, verr_post)) {
                const VrDeviceInfo* hmd_post = find_hmd_device(devs_post);
                const VrDeviceInfo* hmd_pre = pre_ok ? find_hmd_device(devs_pre) : nullptr;
                bool head_still = true;
                RigidTransform hmd_ref;
                if (hmd_post && hmd_post->pose_valid) {
                    hmd_ref = hmd_post->raw_pose;
                    if (hmd_pre && hmd_pre->pose_valid) {
                        double rot_span = rotation_angle_deg(hmd_pre->raw_pose.R(), hmd_post->raw_pose.R());
                        double pos_span = (hmd_pre->raw_pose.t - hmd_post->raw_pose.t).norm();
                        head_still = (rot_span <= 3.0 && pos_span <= 0.035);
                        if (head_still) {
                            hmd_ref = RigidTransform{"RAW", "H", (hmd_pre->raw_pose.t + hmd_post->raw_pose.t) * 0.5,
                                                     Quat::midpoint(hmd_pre->raw_pose.q, hmd_post->raw_pose.q)};
                        }
                    }
                }
                if (hmd_post && hmd_post->pose_valid && head_still) {
                    double tilt = 0.0;
                    RigidTransform T_now = RigidTransform::from_hmd_pair_4dof(hmd_ref, hp.T_qp_h, &tilt);
                    if (tilt <= 4.5) {
                        std::lock_guard<std::mutex> lock(mtx_);
                        if (!has_synced_ref_) {
                            last_synced_T_Qraw_qpMap_ = T_now;
                            has_synced_ref_ = true;
                            pending_jump_ticks_ = 0;
                            has_pending_jump = false;
                        } else {
                            double rot_d = rotation_angle_deg(last_synced_T_Qraw_qpMap_.R(), T_now.R());
                            double pos_d = (last_synced_T_Qraw_qpMap_.t - T_now.t).norm();
                            if (rot_d > 1.5 || pos_d > 0.025) {
                                if (!has_pending_jump) {
                                    pending_T_now = T_now;
                                    has_pending_jump = true;
                                    pending_jump_ticks_ = 1;
                                } else {
                                    double settle_rot = rotation_angle_deg(pending_T_now.R(), T_now.R());
                                    double settle_pos = (pending_T_now.t - T_now.t).norm();
                                    if (settle_rot <= 1.5 && settle_pos <= 0.025) {
                                        // Post-recenter playspace has settled cleanly -> sync immediately!
                                        pending_jump_ticks_ = 0;
                                        has_pending_jump = false;
                                        do_recenter = true;
                                    } else {
                                        // Still mid-transition; track newest sample
                                        pending_T_now = T_now;
                                    }
                                }
                            } else {
                                pending_jump_ticks_ = 0;
                                has_pending_jump = false;
                            }
                        }
                    }
                }
            }
        }
        if (do_recenter) {
            {
                std::lock_guard<std::mutex> lock(mtx_);
                last_recenter_attempt_ms_ = steady_ms();
            }
            std::string msg;
            bool ok = recenter_sync_internal(msg);
            set_status(msg, !ok);
        }
    }
}

UiSnapshot SyncEngine::get_snapshot() {
    // Pure in-memory non-blocking snapshot (<0.05 ms) so the DX11 UI thread can NEVER hang.
    UiSnapshot snap;
    std::lock_guard<std::mutex> lock(mtx_);
    snap.schema_version = 2;
    snap.steamvr_ok = steamvr_ok_;
    snap.spacecal_ok = spacecal_ok_;
    snap.spacecal_gui_running = spacecal_gui_running_;
    snap.quest_connected = quest_connected_;
    snap.quest_calib_ready = quest_calib_ready_;
    snap.quest_map_ready = quest_map_ready_;
    snap.quest_map_files = quest_map_files_;
    snap.quest_host = settings_.quest_host;
    snap.quest_tcp_port = settings_.quest_tcp_port;
    snap.quest_host_rev = quest_host_rev_;
    snap.quest_transport = quest_transport_;
    snap.discovered_quests = discovered_quests_;

    int vuts = 0;
    for (const auto& d : cached_devices_) {
        if (d.role_hint == "vut_tracker" && d.connected) vuts++;
    }
    snap.vut_count = vuts;
    snap.vut_connected = (vuts > 0);
    snap.vut_calib_ready = vut_assets_.calib_found;
    snap.vut_map_ready = vut_assets_.map_found;
    snap.vut_retriever_ready = vut_assets_.retriever_found;
    snap.vut_retriever_path = vut_assets_.retriever_path;
    snap.adb_ready = adb_ready_;
    snap.adb_devices = adb_devices_;
    snap.adb_unauthorized = adb_unauthorized_;
    snap.devices = cached_devices_;

    snap.stage = stage_;
    snap.stage_step = stage_step_;

    snap.aligned = has_last_calib_;
    snap.has_pending_preview = pending_.valid;
    snap.has_perm_room_anchor = has_perm_calib_;
    snap.map_changed_warning = map_changed_warning_;

    snap.yaw_deg = snap.aligned ? last_T_Q_Vraw_.yaw_deg() : 0.0;
    snap.translation_m = snap.aligned ? last_T_Q_Vraw_.t : Vec3{};
    if (pending_.valid) {
        snap.preview_yaw_deg = pending_.T_Q_Vraw.yaw_deg();
        snap.preview_translation_m = pending_.T_Q_Vraw.t;
        snap.overlap_ratio = pending_.overlap_ratio;
        snap.visual_confidence = pending_.visual_confidence;
        snap.edge_hit_5px_ratio = pending_.edge_hit_5px_ratio;
        snap.matched_landmarks = pending_.matched_landmarks;
        snap.last_rmse_mm = pending_.median_error_mm;
    } else {
        snap.overlap_ratio = last_overlap_ratio_;
        snap.visual_confidence = last_visual_confidence_;
        snap.edge_hit_5px_ratio = last_edge_hit_5px_ratio_;
        snap.matched_landmarks = last_matched_landmarks_;
        snap.last_rmse_mm = last_rmse_mm_;
    }

    snap.last_drift_mm = last_drift_mm_;
    snap.last_drift_matched = last_drift_matched_;
    snap.drift_needs_recalib = drift_needs_recalib_;

    snap.vut_fingerprint = vut_fingerprint_;
    snap.qp_fingerprint = qp_fingerprint_;

    snap.manual_frame_count = static_cast<int>(manual_frames_.size());
    for (const auto& f : manual_frames_) {
        snap.manual_frame_features.emplace_back(f.index, static_cast<int>(f.image_frame.stereo_room_pts_Q.size()));
    }

    snap.busy = busy_;
    snap.busy_text = busy_text_;
    snap.status_message = status_message_;
    snap.status_is_error = status_is_error_;
    snap.logs.assign(logs_.begin(), logs_.end());
    return snap;
}

SpatialMapPreview SyncEngine::get_spatial_preview() {
    // Pure in-memory non-blocking copy using background-cached devices & shmem poses.
    SpatialMapPreview out;
    std::vector<VrDeviceInfo> devs;
    std::map<uint32_t, ShmemDevicePose> shm;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        out = spatial_preview_;
        devs = cached_devices_;
        shm = cached_shmem_;
    }

    // Attach live HMD pose (3D + yaw/pitch) and VUT tracker positions in Vraw
    if (const VrDeviceInfo* hmd = find_hmd_device(devs); hmd && hmd->pose_valid) {
        out.has_hmd = true;
        out.hmd_pos_xz = Vec2f{static_cast<float>(hmd->raw_pose.t.x), static_cast<float>(hmd->raw_pose.t.z)};
        out.hmd_pos_3d = Vec3f{
            static_cast<float>(hmd->raw_pose.t.x),
            static_cast<float>(hmd->raw_pose.t.y),
            static_cast<float>(hmd->raw_pose.t.z)
        };
        out.hmd_yaw_rad = static_cast<float>(hmd->raw_pose.yaw_rad());
        Vec3 fwd = hmd->raw_pose.R() * Vec3{0.0, 0.0, -1.0};
        out.hmd_pitch_rad = static_cast<float>(std::asin(std::clamp(fwd.y, -1.0, 1.0)));
    }

    bool shm_ok = !shm.empty();
    out.trackers.clear();
    for (const auto& d : devs) {
        if (d.role_hint != "vut_tracker" || !d.connected) continue;
        TrackerCanvasMarker m;
        m.open_vr_id = d.open_vr_id;
        m.serial = d.serial_number;
        if (shm_ok && shm.count(d.open_vr_id) && shm[d.open_vr_id].valid) {
            m.pos_Vraw = shm[d.open_vr_id].T_world_head.t;
            m.valid = true;
        } else if (d.pose_valid) {
            // If shmem unavailable and already aligned, back-project into Vraw for consistent canvas display
            m.pos_Vraw = out.has_applied_transform ? out.applied_T_Q_Vraw.inverse().apply(d.raw_pose.t) : d.raw_pose.t;
            m.valid = true;
        }
        out.trackers.push_back(std::move(m));
    }
    return out;
}

std::string SyncEngine::format_cli_status() {
    std::ostringstream out;
    OpenVRBridge vr;
    std::string err;
    std::vector<VrDeviceInfo> devs;
    if (vr.init(false, err) && vr.poll_devices(devs, err)) {
        out << "SteamVR: ONLINE (" << devs.size() << " devices)\n";
        std::map<uint32_t, ShmemDevicePose> shm;
        std::string serr;
        bool shm_ok = spacecal_read_shmem_poses(shm, serr);
        for (const auto& d : devs) {
            out << "  [" << d.open_vr_id << "] " << d.role_hint << " sn=" << d.serial_number
                << " valid=" << (d.pose_valid ? "true" : "false");
            if (d.battery_percent >= 0) out << " bat=" << static_cast<int>(std::lround(d.battery_percent)) << "%";
            if (shm_ok && shm.count(d.open_vr_id) && d.pose_valid) {
                double diff_mm = (shm[d.open_vr_id].T_world_head.t - d.raw_pose.t).norm() * 1000.0;
                out << " shm_diff_mm=" << diff_mm;
            }
            out << "\n";
        }
    } else {
        out << "SteamVR: OFFLINE (" << err << ")\n";
    }

    uint32_t pver = 0;
    if (spacecal_handshake(pver, err)) {
        out << "Driver IPC: OK (" << driver_backend_label(active_driver_backend()) << ", version=" << pver << ")\n";
    } else {
        out << "Driver IPC: FAIL (" << err << ")\n";
    }
    out << "SpaceCalibrator Desktop GUI running: " << (is_spacecal_gui_running(true) ? "YES" : "no") << "\n";
    refresh_asset_flags(true);
    out << "Quest calib ready: " << (quest_calib_ready_ ? "true" : "false")
        << ", mapdb ready: " << (quest_map_ready_ ? "true" : "false")
        << ", adb ready: " << (adb_ready_ ? "true" : "false") << "\n";
    out << "VUT calib ready: " << (vut_assets_.calib_found ? "true" : "false")
        << ", map ready: " << (vut_assets_.map_found ? "true" : "false")
        << ", retriever ready: " << (vut_assets_.retriever_found ? "true" : "false") << "\n";
    return out.str();
}

void SyncEngine::scan_quest_devices_async() {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Searching for headset on LAN...",
        "正在自动搜索局域网头显...",
        "LAN 上のヘッドセットを検索中...",
        "LAN에서 헤드셋 검색 중..."), [this, lang]() {
        AppSettings s = settings();
        auto hits = discover_quest_pro_daemons(s.quest_udp_port, 900);
        if (hits.empty()) {
            if (!s.quest_host.empty()) {
                auto h = qp_lan_health(s.quest_host, s.quest_tcp_port, 900);
                if (h.ok) {
                    hits.push_back({s.quest_host, s.quest_tcp_port, h.mode, "Quest Pro"});
                }
            }
        }
        if (hits.empty()) {
            {
                std::lock_guard<std::mutex> lock(mtx_);
                discovered_quests_.clear();
            }
            set_status(pick_lang(lang,
                "No headset found on LAN. Ensure headset & PC share the same Wi-Fi and open the headset app, or enter the IP manually.",
                "未在局域网自动发现头显。请确认头显与电脑在同一局域网并打开头显端 App，或直接手动输入头显 IP。",
                "LAN 上にヘッドセットが見つかりません。同一ネットワーク確認とヘッドセットアプリ起動、または IP 手動入力をお試しください。",
                "LAN에서 헤드셋을 찾지 못했습니다. 같은 Wi-Fi 연결 및 헤드셋 앱 실행을 확인하거나 IP를 직접 입력하세요."), true);
            return;
        }

        s.quest_host = hits[0].ip;
        s.quest_tcp_port = hits[0].tcp_port;
        update_settings(s);
        {
            std::lock_guard<std::mutex> lock(mtx_);
            discovered_quests_ = hits;
            quest_host_rev_++;
        }
        set_status(fmt_lang(lang,
            "Found %zu headset(s), auto-filled %s. Click Connect & Sync.",
            "已发现 %zu 台头显，已自动填入 %s。点击“连接并同步数据”即可连接。",
            "%zu 台のヘッドセットを検出し、%s を自動入力しました。「接続して同期」を押してください。",
            "헤드셋 %zu대 발견, %s 자동 입력됨. 연결 및 동기화를 누르세요.",
            hits.size(), hits[0].ip.c_str()));
    });
}

void SyncEngine::discover_and_connect_quest_async(const std::string& host_override) {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Connecting to headset & syncing room map...",
        "正在连接头显并同步房间地图...",
        "ヘッドセット接続とルームマップ同期中...",
        "헤드셋 연결 및 공간 맵 동기화 중..."), [this, host_override, lang]() {
        AppSettings s = settings();
        std::string manual_raw = trim_ws(host_override);
        std::string host;
        int tcp_port = s.quest_tcp_port;
        if (!manual_raw.empty()) {
            parse_host_and_port(manual_raw, host, tcp_port);
        } else {
            host = s.quest_host;
        }

        bool online = false;
        std::string used_transport;

        if (!host.empty()) {
            auto h = qp_lan_health(host, tcp_port, 900);
            if (h.ok) {
                online = true;
                used_transport = "LAN";
            }
        }
        if (!online) {
            auto hits = discover_quest_pro_daemons(s.quest_udp_port, 900);
            if (!hits.empty()) {
                host = hits[0].ip;
                tcp_port = hits[0].tcp_port;
                online = true;
                used_transport = "LAN";
                std::lock_guard<std::mutex> lock(mtx_);
                discovered_quests_ = hits;
            }
        }
        std::string adb_serial;
        if (!online) {
            if (!manual_raw.empty() && manual_raw.find(':') != std::string::npos) {
                std::string amsg;
                if (adb_connect(manual_raw, amsg)) adb_serial = manual_raw;
            }
            if (adb_serial.empty()) {
                auto devs = adb_list_devices();
                if (!devs.empty()) adb_serial = devs[0];
            }
            if (!adb_serial.empty()) {
                used_transport = "ADB";
                online = true;
                if (host.empty()) host = strip_port(adb_serial);
            }
        }

        if (!online) {
            set_status(pick_lang(lang,
                "Headset not found. Confirm same Wi-Fi and headset app running, or enter the IP manually.",
                "未发现头显。请确认头显与电脑处于同一局域网并打开头显端 App，或手动输入头显 IP 后重试。",
                "ヘッドセットが見つかりません。同一 Wi-Fi とヘッドセットアプリを確認するか、IP を手動入力してください。",
                "헤드셋을 찾지 못했습니다. 같은 Wi-Fi 및 헤드셋 앱 실행 여부를 확인하거나 IP를 직접 입력하세요."), true);
            return;
        }

        s.quest_host = host;
        s.quest_tcp_port = tcp_port;
        if (!adb_serial.empty()) s.quest_adb_addr = adb_serial;
        update_settings(s);
        {
            std::lock_guard<std::mutex> lock(mtx_);
            quest_host_rev_++;
        }

        std::string err;
        bool cal_ok = false;
        int map_dl = 0, map_rel = 0;
        if (used_transport == "LAN") {
            cal_ok = qp_lan_download_calibration(host, s.quest_tcp_port, path_qp_calib(), err);
            std::string merr;
            if (!qp_lan_sync_mapdb_files(host, s.quest_tcp_port, path_qp_mapdb(), map_dl, map_rel, merr)) {
                int64_t bytes = 0;
                qp_lan_sync_mapdb_summary(host, s.quest_tcp_port, map_rel, bytes, merr);
            }
        } else {
            cal_ok = adb_pull_online_calibration(adb_serial, path_qp_calib(), err, lang);
            std::string merr;
            if (adb_pull_mapdb_files(adb_serial, path_qp_mapdb(), map_dl, merr, lang)) {
                map_rel = map_dl;
            }
        }
        {
            std::lock_guard<std::mutex> lock(mtx_);
            quest_connected_ = true;
            quest_transport_ = used_transport;
            if (map_rel > 0) {
                quest_map_ready_ = true;
                quest_map_files_ = map_rel;
            }
        }
        refresh_asset_flags(true);

        if (cal_ok) {
            if (map_rel > 0) {
                set_status(fmt_lang(lang,
                    "Headset connected (%s: %s), calibration ready, room map synced (%d/%d).",
                    "头显已连接（%s: %s），相机标定已获取，房间地图已就绪（同步 %d/%d）。",
                    "ヘッドセット接続済み（%s: %s）、キャリブレーション取得・マップ同期完了（%d/%d）。",
                    "헤드셋 연결됨(%s: %s), 캘리브레이션 및 공간 맵 동기화 완료(%d/%d).",
                    used_transport.c_str(), host.c_str(), map_dl, map_rel));
            } else {
                set_status(fmt_lang(lang,
                    "Headset connected (%s: %s), camera calibration ready.",
                    "头显已连接（%s: %s），相机标定已获取。",
                    "ヘッドセット接続済み（%s: %s）、カメラキャリブレーション取得完了。",
                    "헤드셋 연결됨(%s: %s), 카메라 캘리브레이션 준비 완료.",
                    used_transport.c_str(), host.c_str()));
            }
        } else {
            set_status(fmt_lang(lang,
                "Headset connected (%s: %s), but calibration read failed: %s",
                "头显已连接（%s: %s），但标定读取失败：%s",
                "ヘッドセット接続済み（%s: %s）ですがキャリブレーション取得失敗: %s",
                "헤드셋 연결됨(%s: %s), 캘리브레이션 읽기 실패: %s",
                used_transport.c_str(), host.c_str(), err.c_str()), true);
        }
    });
}

void SyncEngine::refresh_adb_async() {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Checking ADB and connected headset...",
        "正在检测 ADB 与已连接头显...",
        "ADB と接続ヘッドセットを確認中...",
        "ADB 및 연결된 헤드셋 확인 중..."), [this, lang]() {
        AdbProbeStatus st = adb_probe_status();
        {
            std::lock_guard<std::mutex> lock(mtx_);
            adb_ready_ = st.adb_found;
            adb_devices_ = st.devices;
            adb_unauthorized_ = st.unauthorized;
        }
        if (!st.adb_found) {
            set_status(pick_lang(lang,
                "adb.exe not found. Install Android Platform Tools or place adb.exe next to TrackerSync.exe.",
                "未检测到 adb.exe。请安装 Android Platform Tools 或将 adb.exe 放到本程序目录。",
                "adb.exe が見つかりません。Android Platform Tools を導入するか、本アプリと同フォルダに配置してください。",
                "adb.exe를 찾을 수 없습니다. Android Platform Tools를 설치하거나 앱 폴더에 넣으세요."), true);
            return;
        }
        if (!st.devices.empty()) {
            set_status(fmt_lang(lang,
                "ADB headset detected (%s). Ready to install app or pull calibration & map.",
                "已检测到 ADB 头显：%s，可直接一键安装 App 或提取标定与地图。",
                "ADB ヘッドセット検出済み（%s）。アプリ導入やデータ取得が可能です。",
                "ADB 헤드셋 감지됨(%s). 앱 설치 및 캘리브레이션/맵 추출이 가능합니다.",
                st.devices[0].c_str()));
            return;
        }
        if (!st.unauthorized.empty()) {
            set_status(fmt_lang(lang,
                "Headset (%s) USB debugging unauthorized. Put on headset and tap Always Allow.",
                "检测到头显（%s）未授权 USB 调试，请戴上头显勾选“始终允许”并点击确定。",
                "ヘッドセット（%s）の USB デバッグが未許可です。ヘッドセット内で「常に許可」を押してください。",
                "헤드셋(%s) USB 디버깅 미승인. 헤드셋을 쓰고 '항상 허용'을 선택하세요.",
                st.unauthorized[0].c_str()), true);
            return;
        }
        set_status(pick_lang(lang,
            "ADB ready, but no headset connected. Connect Quest Pro via USB-C or enter wireless ADB address.",
            "ADB 工具已就绪，但未检测到已连接头显。请用 USB-C 线直连 Quest Pro 或填入无线 ADB 地址。",
            "ADB は準備完了ですがヘッドセット未接続です。USB-C 直結かワイヤレス ADB アドレスを入力してください。",
            "ADB는 준비되었으나 연결된 헤드셋이 없습니다. USB-C로 연결하거나 무선 ADB 주소를 입력하세요."), true);
    });
}

void SyncEngine::pull_quest_adb_async(const std::string& adb_addr_override) {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Pulling headset calibration & room map via ADB...",
        "正在通过 ADB 提取头显标定与房间地图...",
        "ADB 経由でキャリブレーションとマップを取得中...",
        "ADB로 헤드셋 캘리브레이션 및 공간 맵 추출 중..."), [this, adb_addr_override, lang]() {
        std::string msg;
        bool ok = adb_pull_quest_assets(repo_root_, adb_addr_override, msg, lang);
        AdbProbeStatus st = adb_probe_status();
        {
            std::lock_guard<std::mutex> lock(mtx_);
            adb_ready_ = st.adb_found;
            adb_devices_ = st.devices;
            adb_unauthorized_ = st.unauthorized;
            if (ok) {
                quest_connected_ = true;
                quest_transport_ = "ADB";
            }
        }
        refresh_asset_flags(true);
        set_status(msg, !ok);
    });
}

void SyncEngine::install_quest_apk_async(const std::string& adb_addr_override) {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Installing headset app via ADB...",
        "正在通过 ADB 安装头显端 App...",
        "ADB 経由でヘッドセットアプリをインストール中...",
        "ADB로 헤드셋 앱 설치 중..."), [this, adb_addr_override, lang]() {
        namespace fs = std::filesystem;
        std::vector<fs::path> apk_cands = {
            fs::path(repo_root_) / "trackersync-qp-agent.apk",
            fs::path(repo_root_) / ".." / "trackersync-quest-agent" / "dist" / "trackersync-qp-agent.apk",
        };
        std::string apk_path;
        for (const auto& c : apk_cands) {
            if (fs::is_regular_file(c)) { apk_path = c.string(); break; }
        }
        if (apk_path.empty()) {
            set_status(pick_lang(lang,
                "trackersync-qp-agent.apk not found. Download it from GitHub Release and place it next to TrackerSync.exe.",
                "未找到 trackersync-qp-agent.apk，请从 GitHub Release 下载并放到本程序同目录后重试。",
                "trackersync-qp-agent.apk が見つかりません。GitHub Release から取得し本アプリと同フォルダに置いてください。",
                "trackersync-qp-agent.apk를 찾을 수 없습니다. GitHub Release에서 받아 앱 폴더에 복사하세요."), true);
            return;
        }
        AdbProbeStatus st = adb_probe_status();
        {
            std::lock_guard<std::mutex> lock(mtx_);
            adb_ready_ = st.adb_found;
            adb_devices_ = st.devices;
            adb_unauthorized_ = st.unauthorized;
        }
        if (!st.adb_found) {
            set_status(pick_lang(lang,
                "adb.exe not found. Install Android Platform Tools or place adb.exe next to TrackerSync.exe.",
                "未检测到 adb.exe。请安装 Android Platform Tools 或将 adb.exe 放到本程序同目录。",
                "adb.exe が見つかりません。Android Platform Tools を導入するか、本アプリと同フォルダに配置してください。",
                "adb.exe를 찾을 수 없습니다. Android Platform Tools를 설치하거나 앱 폴더에 복사하세요."), true);
            return;
        }
        std::string serial = trim_ws(adb_addr_override);
        if (!serial.empty() && serial.find(':') != std::string::npos) {
            std::string cmsg;
            adb_connect(serial, cmsg);
            st = adb_probe_status();
        }
        if (serial.empty()) {
            if (!st.devices.empty()) serial = st.devices[0];
            else if (!st.unauthorized.empty()) {
                set_status(fmt_lang(lang,
                    "Headset (%s) USB debugging unauthorized. Put on headset and tap Always Allow.",
                    "检测到头显（%s）未授权 USB 调试，请戴上头显点“始终允许”后重试。",
                    "ヘッドセット（%s）の USB デバッグが未許可です。ヘッドセット内で「常に許可」を押してください。",
                    "헤드셋(%s) USB 디버깅 미승인. 헤드셋에서 '항상 허용'을 누르고 다시 시도하세요.",
                    st.unauthorized[0].c_str()), true);
                return;
            }
        }
        if (serial.empty()) {
            set_status(pick_lang(lang,
                "No ADB device detected. Connect headset via USB-C (Developer Mode on) or enter wireless ADB address.",
                "未检测到 ADB 设备。请用 USB-C 线连接头显（开启开发者模式）或输入无线 ADB 地址。",
                "ADB デバイスがありません。USB-C 接続（開発者モード有効）またはワイヤレス ADB アドレスを入力してください。",
                "ADB 기기가 감지되지 않았습니다. USB-C로 연결하거나 무선 ADB 주소를 입력하세요."), true);
            return;
        }
        std::string msg;
        if (adb_install_apk(serial, apk_path, msg, lang)) {
            set_status(pick_lang(lang,
                "Headset app installed and launched. Approve Magisk Root once inside the headset, then click Discover.",
                "头显端 App 已安装并启动。请戴上头显在 Magisk 弹窗点允许一次，再回到此处点击自动发现。",
                "ヘッドセットアプリを導入・起動しました。ヘッドセット内で Magisk を一度許可してから「自動検出」を押してください。",
                "헤드셋 앱 설치 및 실행 완료. 헤드셋에서 Magisk Root를 한 번 허용한 뒤 자동 탐색을 누르세요."));
        } else {
            set_status(fmt_lang(lang,
                "APK install failed: %s",
                "APK 安装失败：%s",
                "APK インストール失敗: %s",
                "APK 설치 실패: %s", msg.c_str()), true);
        }
    });
}

void SyncEngine::pull_vut_map_async() {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Extracting room map from tracker via VIVE Hub...",
        "正在通过 VIVE Hub 工具从追踪器提取房间地图...",
        "VIVE Hub ツールでトラッカーからルームマップを取得中...",
        "VIVE Hub 도구로 트래커에서 공간 맵 추출 중..."), [this, lang]() {
        std::string map_db, msg;
        bool ok = pull_vut_map_via_vive_hub(repo_root_, map_db, msg, lang);
        refresh_asset_flags(true);
        set_status(msg, !ok);
    });
}

void SyncEngine::rescan_vut_async() {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Rescanning trackers and room maps...",
        "正在重新扫描追踪器与房间地图...",
        "トラッカーとルームマップを再スキャン中...",
        "트래커 및 공간 맵 다시 스캔 중..."), [this, lang]() {
        refresh_asset_flags(true);
        std::lock_guard<std::mutex> lock(mtx_);
        last_vr_poll_ms_ = 0;
        status_message_ = fmt_lang(lang,
            "Scan complete: calibration %s, room map %s.",
            "扫描完成：追踪器标定%s，房间地图%s。",
            "スキャン完了: キャリブレーション %s、ルームマップ %s。",
            "스캔 완료: 캘리브레이션 %s, 공간 맵 %s.",
            vut_assets_.calib_found ? pick_lang(lang, "ready", "已就绪", "準備完了", "준비됨")
                                    : pick_lang(lang, "missing", "缺失", "未検出", "없음"),
            vut_assets_.map_found ? pick_lang(lang, "ready", "已就绪", "準備完了", "준비됨")
                                  : pick_lang(lang, "not found", "未找到", "未検出", "없음"));
        status_is_error_ = false;
    });
}

bool SyncEngine::capture_one_frame_sync(CapturedFrameRecord& out, std::string& err_out) {
    AppSettings s = settings();
    UiLang lang = resolve_ui_lang(s.language);
    if (s.quest_host.empty()) {
        err_out = pick_lang(lang,
            "Please connect the headset on Devices & Maps first.",
            "请先在“设备与地图”页面连接头显。",
            "先に「デバイスとマップ」でヘッドセットを接続してください。",
            "먼저 '기기 및 맵'에서 헤드셋을 연결하세요.");
        return false;
    }

    QuestProCameraCalib cam0, cam1;
    bool have_cams = false;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        if (qp_cams_.count("0") > 0 && qp_cams_.count("1") > 0) {
            cam0 = qp_cams_.at("0");
            cam1 = qp_cams_.at("1");
            have_cams = true;
        }
    }
    if (!have_cams) {
        refresh_asset_flags(true);
        std::lock_guard<std::mutex> lock(mtx_);
        if (qp_cams_.count("0") > 0 && qp_cams_.count("1") > 0) {
            cam0 = qp_cams_.at("0");
            cam1 = qp_cams_.at("1");
            have_cams = true;
        }
    }
    if (!have_cams) {
        err_out = pick_lang(lang,
            "Headset camera calibration not ready. Click Connect & Sync first.",
            "尚未获取头显相机标定数据，请先点击“连接并同步数据”。",
            "カメラキャリブレーションが未取得です。「接続して同期」を実行してください。",
            "카메라 캘리브레이션이 없습니다. 먼저 연결 및 동기화를 실행하세요.");
        return false;
    }

    auto poll_vr_live = [&](std::vector<VrDeviceInfo>& devs_out) -> bool {
        OpenVRBridge* vr = nullptr;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            vr = shared_vr_;
        }
        std::string verr;
        if (vr && vr->is_initialized()) {
            if (vr->poll_devices(devs_out, verr)) return true;
        }
        OpenVRBridge tmp;
        return tmp.init(false, verr) && tmp.poll_devices(devs_out, verr);
    };

    std::vector<VrDeviceInfo> devs_pre;
    RigidTransform raw_hmd_pre;
    bool got_hmd_pre = false;
    if (poll_vr_live(devs_pre)) {
        if (const VrDeviceInfo* hmd = find_hmd_device(devs_pre); hmd && hmd->pose_valid) {
            raw_hmd_pre = hmd->raw_pose;
            got_hmd_pre = true;
        }
    }

    auto bundle = qp_lan_capture(s.quest_host, s.quest_tcp_port, 5000);
    if (!bundle.ok) {
        err_out = fmt_lang(lang,
            "Failed to capture headset image: %s",
            "采集头显图像失败：%s",
            "ヘッドセット画像取得失敗: %s",
            "헤드셋 이미지 캡처 실패: %s", bundle.error.c_str());
        return false;
    }

    std::vector<VrDeviceInfo> devs;
    poll_vr_live(devs);

    RigidTransform raw_hmd;
    bool got_hmd = false;
    if (const VrDeviceInfo* hmd = find_hmd_device(devs); hmd && hmd->pose_valid) {
        raw_hmd = hmd->raw_pose;
        got_hmd = true;
        if (got_hmd_pre) {
            double rot_span = rotation_angle_deg(raw_hmd_pre.R(), raw_hmd.R());
            double pos_span = (raw_hmd_pre.t - raw_hmd.t).norm();
            if (rot_span <= 4.0 && pos_span <= 0.03) {
                raw_hmd = RigidTransform{"RAW", "H", (raw_hmd_pre.t + raw_hmd.t) * 0.5,
                                         Quat::midpoint(raw_hmd_pre.q, raw_hmd.q)};
            }
        }
    }
    if (!got_hmd) {
        err_out = pick_lang(lang,
            "SteamVR headset pose is invalid. Ensure the headset is awake.",
            "SteamVR 头显位姿无效，请确认头显已唤醒。",
            "SteamVR のヘッドセット姿勢が無効です。ヘッドセットが起動しているか確認してください。",
            "SteamVR 헤드셋 포즈가 유효하지 않습니다. 헤드셋이 깨어 있는지 확인하세요.");
        return false;
    }

    auto room_pts_hmd = extract_headset_stereo_room_points(
        bundle.cam0.data(), bundle.cam1.data(), bundle.width, bundle.height, cam0, cam1
    );

    out = {};
    out.head_pose = bundle.head_pose;
    out.capture_ms = bundle.capture_ms;
    out.image_frame.raw_hmd = raw_hmd;
    out.image_frame.width = bundle.width;
    out.image_frame.height = bundle.height;
    out.image_frame.cam0 = std::move(bundle.cam0);
    out.image_frame.cam1 = std::move(bundle.cam1);
    out.image_frame.stereo_room_pts_Q.reserve(room_pts_hmd.size());
    for (const auto& pt : room_pts_hmd) {
        out.image_frame.stereo_room_pts_Q.push_back(raw_hmd.apply(pt));
    }

    // Capture pre-SpaceCal VUT tracker positions in Vraw (strictly via shmem when aligned; never mix post-SpaceCal poses!)
    bool currently_aligned = false;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        currently_aligned = has_last_calib_;
    }
    std::map<uint32_t, ShmemDevicePose> shm;
    std::string serr;
    bool shm_ok = spacecal_read_shmem_poses(shm, serr);
    for (const auto& d : devs) {
        if (d.role_hint != "vut_tracker" || !d.connected) continue;
        if (shm_ok && shm.count(d.open_vr_id) && shm[d.open_vr_id].valid) {
            out.image_frame.tracker_positions_Vraw.push_back(shm[d.open_vr_id].T_world_head.t);
        } else if (!currently_aligned && d.pose_valid) {
            out.image_frame.tracker_positions_Vraw.push_back(d.raw_pose.t);
        }
    }
    return true;
}

bool SyncEngine::solve_frames_to_preview_sync(const std::vector<CapturedFrameRecord>& frames, std::string& msg_out) {
    UiLang lang = resolve_ui_lang(settings().language);
    if (frames.empty()) {
        set_stage(AlignmentStage::Error, 0);
        msg_out = pick_lang(lang,
            "No captured frames available.",
            "没有可用的采集帧。",
            "利用可能なキャプチャフレームがありません。",
            "사용 가능한 캡처 프레임이 없습니다.");
        return false;
    }

    set_stage(AlignmentStage::LoadingMaps, 1, pick_lang(lang,
        "1/4 Loading both room maps...",
        "1/4 正在读取双方房间地图...",
        "1/4 両ルームマップを読み込み中...",
        "1/4 양쪽 공간 맵 불러오는 중..."));

    bool has_perm_snap = false;
    RigidTransform perm_snap;
    std::map<std::string, QuestProCameraCalib> cams_snap;
    VutAssetStatus vut_snap;
    QuestProSlamMap qp_map_snap;
    bool have_qp_map = false;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        has_perm_snap = has_perm_calib_;
        perm_snap = perm_T_qpMap_vutMap_;
        cams_snap = qp_cams_;
        vut_snap = vut_assets_;
        if (has_cached_qp_map_) {
            qp_map_snap = cached_qp_map_;
            have_qp_map = true;
        }
    }

    if (!vut_snap.map_found || vut_snap.map_path.empty()) {
        refresh_asset_flags(true);
        std::lock_guard<std::mutex> lock(mtx_);
        vut_snap = vut_assets_;
        if (has_cached_qp_map_) {
            qp_map_snap = cached_qp_map_;
            have_qp_map = true;
        }
    }
    if (!vut_snap.map_found || vut_snap.map_path.empty()) {
        set_stage(AlignmentStage::Error, 1);
        msg_out = pick_lang(lang,
            "Tracker room map not found. Pull the VUT map on Devices & Maps first.",
            "未找到追踪器房间地图，请先在“设备与地图”提取追踪器地图。",
            "トラッカーのルームマップがありません。「デバイスとマップ」で取得してください。",
            "트래커 공간 맵을 찾을 수 없습니다. '기기 및 맵'에서 먼저 추출하세요.");
        return false;
    }
    if (cams_snap.count("0") == 0 || cams_snap.count("1") == 0) {
        set_stage(AlignmentStage::Error, 1);
        msg_out = pick_lang(lang,
            "Headset camera calibration not ready. Connect headset on Devices & Maps first.",
            "尚未获取头显相机标定数据，请先在“设备与地图”中连接头显。",
            "カメラキャリブレーションが未取得です。「デバイスとマップ」で接続してください。",
            "카메라 캘리브레이션이 없습니다. '기기 및 맵'에서 헤드셋을 연결하세요.");
        return false;
    }

    VutSlamMap vut_map;
    std::string merr;
    if (!load_vut_slam_map(vut_snap.map_path, vut_map, merr)) {
        set_stage(AlignmentStage::Error, 1);
        msg_out = fmt_lang(lang,
            "Failed to read tracker room map: %s",
            "读取追踪器房间地图失败：%s",
            "トラッカーマップ読み込み失敗: %s",
            "트래커 공간 맵 읽기 실패: %s", merr.c_str());
        return false;
    }

    const CapturedFrameRecord* best_anchor = nullptr;
    double best_anchor_tilt = 1e9;
    RigidTransform first_qp_ref;
    bool have_qp_ref = false;
    std::vector<Vec3> pooled_room_pts_Q;
    std::vector<HeadsetImageFrame> img_frames;
    img_frames.reserve(frames.size());

    for (const auto& f : frames) {
        pooled_room_pts_Q.insert(
            pooled_room_pts_Q.end(),
            f.image_frame.stereo_room_pts_Q.begin(),
            f.image_frame.stereo_room_pts_Q.end()
        );
        img_frames.push_back(f.image_frame);
        if (!f.head_pose.valid) continue;
        double tilt = 0.0;
        RigidTransform T_Qraw_QP = RigidTransform::from_hmd_pair_4dof(f.image_frame.raw_hmd, f.head_pose.T_qp_h, &tilt);
        if (!have_qp_ref) {
            first_qp_ref = T_Qraw_QP;
            have_qp_ref = true;
        } else {
            double rd = rotation_angle_deg(first_qp_ref.R(), T_Qraw_QP.R());
            double pd = (first_qp_ref.t - T_Qraw_QP.t).norm();
            if (rd > 5.0 || pd > 0.08) {
                set_stage(AlignmentStage::Error, 1);
                msg_out = pick_lang(lang,
                    "Headset recentered during capture. Please run SLAM Room Align again.",
                    "采集过程中检测到头显发生重定位，请重新 SLAM 对齐。",
                    "キャプチャ中にヘッドセットの再定位を検出しました。もう一度 SLAM 整列を実行してください。",
                    "캡처 중 헤드셋 재위치가 감지되었습니다. SLAM 공간 정렬을 다시 실행하세요.");
                return false;
            }
        }
        if (tilt < best_anchor_tilt) {
            best_anchor_tilt = tilt;
            best_anchor = &f;
        }
    }
    const CapturedFrameRecord& anchor_f = best_anchor ? *best_anchor : frames.back();

    RigidTransform T_prior;
    bool have_prior = false;
    if (has_perm_snap && anchor_f.head_pose.valid) {
        double anchor_tilt = 0.0;
        RigidTransform T_Qraw_QP = RigidTransform::from_hmd_pair_4dof(anchor_f.image_frame.raw_hmd, anchor_f.head_pose.T_qp_h, &anchor_tilt);
        if (anchor_tilt <= 5.0) {
            T_prior = T_Qraw_QP.compose(perm_snap);
            have_prior = true;
        }
    }

    set_stage(AlignmentStage::CoarseAlign, 2, pick_lang(lang,
        "2/4 Matching room structure...",
        "2/4 正在粗配准双方房间结构...",
        "2/4 ルーム構造を粗整列中...",
        "2/4 공간 구조 1차 정합 중..."));
    SlamAlignOptions aopts;
    std::vector<Vec3> qp_in_Q;
    auto best = fuse_dual_slam_with_headset_frames(
        img_frames,
        cams_snap.at("0"),
        cams_snap.at("1"),
        vut_map,
        have_qp_map ? &qp_map_snap : nullptr,
        have_prior ? &T_prior : nullptr,
        aopts,
        &qp_in_Q
    );

    set_stage(AlignmentStage::VisualLock, 3, pick_lang(lang,
        "3/4 Running visual lock & overlap check...",
        "3/4 正在进行画面精准锁定与重合校验...",
        "3/4 ビジュアルロックと一致度検証中...",
        "3/4 비주얼 락 및 일치도 검증 중..."));
    if (!best.success || best.median_p2plane_m > 0.08) {
        set_stage(AlignmentStage::Error, 3);
        if (best.reason == "violates_body_proximity") {
            msg_out = pick_lang(lang,
                "Rejected off-body match (trackers too far from headset). Wear trackers normally and look around the room.",
                "对齐方案未通过人体位置校验（追踪器偏离头显过远），请佩戴好追踪器并环视房间墙面重试。",
                "トラッカー位置がヘッドセットから離れすぎています。装着状態を確認し周囲を見渡して再試行してください。",
                "신체 근접 검증 실패(트래커가 헤드셋에서 너무 멉니다). 트래커를 착용하고 방을 둘러본 뒤 다시 시도하세요.");
        } else if (best.reason == "no_vut_landmarks_in_camera_fov") {
            msg_out = pick_lang(lang,
                "No tracker room landmarks matched in camera view. Look toward walls or furniture and retry.",
                "当前视野未匹配到追踪器房间地标，请面向有明显家具或墙角的方向环视重试。",
                "カメラ視野内でトラッカーマップ特徴と一致しませんでした。壁や家具の方を見て再試行してください。",
                "카메라 시야에서 트래커 공간 랜드마크가 일치하지 않았습니다. 벽이나 가구 쪽을 보고 다시 시도하세요.");
        } else {
            msg_out = fmt_lang(lang,
                "Insufficient room match (%zu pts, median %.0f mm). Look around walls/furniture and retry.",
                "房间空间匹配度不足（特征点=%zu，中位偏差=%.0f mm），请环视墙面或家具丰富区域重试。",
                "ルーム一致度が不足しています（特徴点=%zu、中央誤差=%.0f mm）。壁や家具を見渡して再試行してください。",
                "공간 정합도 부족(특징점=%zu, 중앙 오차=%.0f mm). 벽이나 가구 쪽을 둘러본 뒤 다시 시도하세요.",
                pooled_room_pts_Q.size(), std::round(best.median_p2plane_m * 1000.0));
        }
        return false;
    }

    set_stage(AlignmentStage::SafetyCheck, 4, pick_lang(lang,
        "4/4 Checking safety guardrails...",
        "4/4 正在执行安全边界校验...",
        "4/4 安全境界チェック中...",
        "4/4 안전 경계 검사 중..."));
    auto check = validate_transform(best.T_Q_Vraw);
    if (!check.ok) {
        set_stage(AlignmentStage::Error, 4);
        std::string rtxt;
        for (size_t i = 0; i < check.reasons.size(); ++i) {
            if (i > 0) rtxt += "; ";
            rtxt += check.reasons[i];
        }
        msg_out = fmt_lang(lang,
            "Alignment failed safety check: %s",
            "对齐结果未通过安全边界校验：%s",
            "安全チェック不合格: %s",
            "안전 경계 검사 실패: %s", rtxt.c_str());
        return false;
    }

    // Build visual-lock hit clusters and merged room silhouette in Qraw for the 2D Spatial Canvas
    std::vector<Vec3> display_qp_Q = qp_in_Q.empty() ? pooled_room_pts_Q : qp_in_Q;
    if (!qp_in_Q.empty()) {
        display_qp_Q.insert(display_qp_Q.end(), pooled_room_pts_Q.begin(), pooled_room_pts_Q.end());
    }
    auto lock_clusters = extract_visual_lock_clusters(display_qp_Q, vut_map, best.T_Q_Vraw, 6);

    PendingAlignment pa;
    pa.valid = true;
    pa.T_Q_Vraw = best.T_Q_Vraw;
    pa.median_error_mm = best.median_p2plane_m * 1000.0;
    pa.overlap_ratio = best.overlap_ratio;
    pa.visual_confidence = best.visual_confidence;
    pa.edge_hit_5px_ratio = best.edge_hit_5px_ratio;
    pa.matched_landmarks = best.matched_landmarks;
    pa.has_anchor_pose = anchor_f.head_pose.valid;
    pa.anchor_raw_hmd = anchor_f.image_frame.raw_hmd;
    pa.anchor_head_pose = anchor_f.head_pose;

    {
        std::lock_guard<std::mutex> lock(mtx_);
        cached_vut_map_ = std::move(vut_map);
        pending_ = pa;
        auto q_ds = downsample_room_points_xz(display_qp_Q, 420);
        spatial_preview_.qp_points_xz = to_vec2f_xz(q_ds);
        spatial_preview_.qp_points_3d = to_vec3f(q_ds);
        spatial_preview_.qp_hull_xz = to_vec2f_xz(compute_convex_hull_xz(display_qp_Q));
        spatial_preview_.qp_total_points = static_cast<int>(display_qp_Q.size());
        spatial_preview_.qp_in_qraw = true;
        spatial_preview_.lock_clusters_xz = to_vec2f_xz(lock_clusters);
        spatial_preview_.lock_clusters_3d = to_vec3f(lock_clusters);
        rebuild_cached_map_previews_unlocked();
        stage_ = AlignmentStage::PreviewReady;
        stage_step_ = 4;
    }

    msg_out = fmt_lang(lang,
        "SLAM preview ready: %d%% overlap, ~%.1f mm error. Review top-down map and click Apply.",
        "SLAM 对齐方案已生成：重合度 %d%%，偏差约 %.1f mm，请查看俯视图并点击“应用对齐”。",
        "SLAM 整列プレビュー準備完了: 一致率 %d%%、誤差約 %.1f mm。「適用」をクリックしてください。",
        "SLAM 정렬 미리보기 준비됨: 일치도 %d%%, 오차 약 %.1f mm. 평면도 확인 후 적용을 누르세요.",
        static_cast<int>(std::lround(pa.overlap_ratio * 100.0)),
        std::round(pa.median_error_mm * 10.0) / 10.0);
    return true;
}

bool SyncEngine::apply_pending_alignment_sync(std::string& msg_out) {
    UiLang lang = resolve_ui_lang(settings().language);
    PendingAlignment pa;
    std::string cur_vut_fp;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        pa = pending_;
        cur_vut_fp = vut_fingerprint_;
    }
    if (!pa.valid) {
        msg_out = pick_lang(lang,
            "No alignment preview pending. Run SLAM Room Align first.",
            "当前没有待应用的对齐预览，请先点击“SLAM 房间对齐”。",
            "適用待ちのプレビューがありません。先に SLAM ルーム整列を実行してください。",
            "적용할 정렬 미리보기가 없습니다. 먼저 SLAM 공간 정렬을 실행하세요.");
        return false;
    }

    // Collect fresh live VUT device IDs & apply via SpaceCalibrator IPC (with GUI/guardrails/atomic backup)
    std::vector<uint32_t> vut_ids;
    {
        OpenVRBridge* vr = nullptr;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            vr = shared_vr_;
        }
        std::vector<VrDeviceInfo> devs;
        std::string verr;
        bool vr_ok = (vr && vr->is_initialized() && vr->poll_devices(devs, verr));
        if (!vr_ok) {
            OpenVRBridge tmp;
            vr_ok = tmp.init(false, verr) && tmp.poll_devices(devs, verr);
        }
        if (vr_ok) {
            for (const auto& d : devs) {
                if (d.role_hint == "vut_tracker" && d.connected) vut_ids.push_back(d.open_vr_id);
            }
        } else {
            std::lock_guard<std::mutex> lock(mtx_);
            for (const auto& d : cached_devices_) {
                if (d.role_hint == "vut_tracker" && d.connected) vut_ids.push_back(d.open_vr_id);
            }
        }
    }

    AppSettings s = settings();
    std::string amsg;
    if (!spacecal_apply_transforms(vut_ids, pa.T_Q_Vraw, path_backup(), s.dry_run, amsg)) {
        msg_out = amsg;
        return false;
    }

    if (!s.dry_run) {
        {
            std::lock_guard<std::mutex> lock(mtx_);
            last_T_Q_Vraw_ = pa.T_Q_Vraw;
            has_last_calib_ = true;
            last_rmse_mm_ = pa.median_error_mm;
            last_overlap_ratio_ = pa.overlap_ratio;
            last_visual_confidence_ = pa.visual_confidence;
            last_edge_hit_5px_ratio_ = pa.edge_hit_5px_ratio;
            last_matched_landmarks_ = pa.matched_landmarks;
            saved_vut_fingerprint_ = cur_vut_fp;
            map_changed_warning_ = false;
            pending_.valid = false;
            stage_ = AlignmentStage::Applied;
            rebuild_cached_map_previews_unlocked();
        }

        if (pa.has_anchor_pose) {
            double anchor_tilt = 0.0;
            RigidTransform T_Qraw_QP = RigidTransform::from_hmd_pair_4dof(pa.anchor_raw_hmd, pa.anchor_head_pose.T_qp_h, &anchor_tilt);
            if (anchor_tilt <= 5.0) {
                RigidTransform perm = compute_permanent_room_offset(pa.T_Q_Vraw, T_Qraw_QP);
                nlohmann::json refine_j = {
                    {"rmse_mm", pa.median_error_mm},
                    {"n_inliers", pa.matched_landmarks},
                    {"overlap_ratio", pa.overlap_ratio},
                    {"visual_confidence", pa.visual_confidence},
                    {"edge_hit_5px_ratio", pa.edge_hit_5px_ratio},
                };
                nlohmann::json j = {
                    {"T_qpMap_vutMap", perm.to_json()},
                    {"T_Q_Vraw", pa.T_Q_Vraw.to_json()},
                    {"vut_fingerprint", cur_vut_fp},
                    {"raw_hmd", pa.anchor_raw_hmd.to_json()},
                    {"quest_pro_adb", {
                        {"valid", true},
                        {"position_m", {pa.anchor_head_pose.T_qp_h.t.x, pa.anchor_head_pose.T_qp_h.t.y, pa.anchor_head_pose.T_qp_h.t.z}},
                        {"rotation_xyzw", {pa.anchor_head_pose.T_qp_h.q.x, pa.anchor_head_pose.T_qp_h.q.y, pa.anchor_head_pose.T_qp_h.q.z, pa.anchor_head_pose.T_qp_h.q.w}},
                    }},
                    {"refine", refine_j},
                };
                namespace fs = std::filesystem;
                fs::path pp(path_perm_calib());
                if (pp.has_parent_path()) fs::create_directories(pp.parent_path());
                fs::path tmp_p(path_perm_calib() + ".tmp");
                std::ofstream ofs(tmp_p, std::ios::binary | std::ios::trunc);
                if (ofs) {
                    std::string dumped = j.dump(2);
                    ofs.write(dumped.data(), static_cast<std::streamsize>(dumped.size()));
                    ofs.flush();
                    bool good = ofs.good();
                    ofs.close();
                    std::error_code ec;
                    if (good) fs::rename(tmp_p, pp, ec);
                    else fs::remove(tmp_p, ec);
                }
                std::lock_guard<std::mutex> lock(mtx_);
                perm_T_qpMap_vutMap_ = perm;
                has_perm_calib_ = true;
                last_synced_T_Qraw_qpMap_ = T_Qraw_QP;
                has_synced_ref_ = true;
            }
        }
    }

    msg_out = s.dry_run
        ? fmt_lang(lang,
            "Dry-run preview OK: ~%.1f mm error (%d matched landmarks).",
            "仅预览校验通过：偏差约 %.1f mm（匹配 %d 个空间特征点）。",
            "プレビュー検証完了: 誤差約 %.1f mm（一致 %d 点）。",
            "미리보기 검증 완료: 오차 약 %.1f mm(일치 특징점 %d개).",
            std::round(pa.median_error_mm * 10.0) / 10.0, pa.matched_landmarks)
        : fmt_lang(lang,
            "SLAM alignment applied: ~%.1f mm error (%d matched landmarks).",
            "已应用 SLAM 空间对齐：偏差约 %.1f mm（匹配 %d 个空间特征点）。",
            "SLAM ルーム整列を適用しました: 誤差約 %.1f mm（一致 %d 点）。",
            "SLAM 공간 정렬 적용됨: 오차 약 %.1f mm(일치 특징점 %d개).",
            std::round(pa.median_error_mm * 10.0) / 10.0, pa.matched_landmarks);
    return true;
}

void SyncEngine::start_spatial_align_async(int num_frames, bool auto_apply) {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Capturing room views...",
        "正在采集房间视角...",
        "ルーム視点をキャプチャ中...",
        "공간 시야 캡처 중..."), [this, num_frames, auto_apply, lang]() {
        int n = std::clamp(num_frames, 3, 9);
        std::vector<CapturedFrameRecord> frames;
        std::string err;
        set_stage(AlignmentStage::LoadingMaps, 1, pick_lang(lang,
            "Look around the room naturally...",
            "请佩戴头显自然环视房间...",
            "ヘッドセットで部屋を自然に見渡してください...",
            "헤드셋을 쓰고 방을 자연스럽게 둘러보세요..."));
        for (int i = 0; i < n && !stop_.load(); ++i) {
            {
                std::lock_guard<std::mutex> lock(mtx_);
                busy_text_ = fmt_lang(lang,
                    "Capturing room view (%d/%d)...",
                    "正在采集房间视角（第 %d/%d 帧）...",
                    "ルーム視点をキャプチャ中（%d/%d フレーム）...",
                    "공간 시야 캡처 중 (%d/%d 프레임)...", i + 1, n);
            }
            wait_for_head_stability(1200);
            if (stop_.load()) return;
            CapturedFrameRecord rec;
            if (!capture_one_frame_sync(rec, err)) {
                set_stage(AlignmentStage::Error, 0);
                set_status(err, true);
                return;
            }
            rec.index = i + 1;
            frames.push_back(std::move(rec));
            if (i + 1 < n) std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
        std::string msg;
        bool ok = solve_frames_to_preview_sync(frames, msg);
        if (ok && auto_apply) {
            ok = apply_pending_alignment_sync(msg);
        }
        set_status(msg, !ok);
    });
}

void SyncEngine::apply_preview_alignment_async() {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Backing up & applying alignment...",
        "正在安全备份并应用对齐...",
        "バックアップして整列を適用中...",
        "안전 백업 및 정렬 적용 중..."), [this]() {
        std::string msg;
        bool ok = apply_pending_alignment_sync(msg);
        set_status(msg, !ok);
    });
}

void SyncEngine::discard_preview_alignment() {
    UiLang lang = resolve_ui_lang(settings().language);
    std::lock_guard<std::mutex> lock(mtx_);
    pending_.valid = false;
    stage_ = has_last_calib_ ? AlignmentStage::Applied : AlignmentStage::Idle;
    stage_step_ = 0;
    rebuild_cached_map_previews_unlocked();
    status_message_ = pick_lang(lang,
        "Discarded alignment preview.",
        "已取消待应用的对齐预览。",
        "整列プレビューをキャンセルしました。",
        "정렬 미리보기를 취소했습니다.");
    status_is_error_ = false;
}

void SyncEngine::capture_manual_frame_async() {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Capturing room view...",
        "正在采集房间视角...",
        "ルーム視点をキャプチャ中...",
        "공간 시야 캡처 중..."), [this, lang]() {
        CapturedFrameRecord rec;
        std::string err;
        if (!capture_one_frame_sync(rec, err)) {
            set_status(err, true);
            return;
        }
        int total = 0, pts = static_cast<int>(rec.image_frame.stereo_room_pts_Q.size());
        {
            std::lock_guard<std::mutex> lock(mtx_);
            rec.index = static_cast<int>(manual_frames_.size()) + 1;
            rec.image_frame.index = rec.index;
            manual_frames_.push_back(std::move(rec));
            total = static_cast<int>(manual_frames_.size());
        }
        set_status(fmt_lang(lang,
            "Captured frame %d (%d 3D room features).",
            "已采集第 %d 帧（提取到 %d 个空间特征点）。",
            "%d フレーム目をキャプチャしました（%d 個の空間特徴点）。",
            "%d번째 프레임 캡처 완료(3D 특징점 %d개).", total, pts));
    });
}

void SyncEngine::clear_manual_frames() {
    UiLang lang = resolve_ui_lang(settings().language);
    std::lock_guard<std::mutex> lock(mtx_);
    manual_frames_.clear();
    status_message_ = pick_lang(lang,
        "Cleared manual frames.",
        "已清空手动采集帧。",
        "手動キャプチャフレームをクリアしました。",
        "수동 캡처 프레임을 비웠습니다.");
    status_is_error_ = false;
}

void SyncEngine::solve_manual_frames_async(bool auto_apply) {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Solving SLAM alignment...",
        "正在计算 SLAM 房间对齐方案...",
        "SLAM 整列を計算中...",
        "SLAM 공간 정렬 계산 중..."), [this, auto_apply]() {
        std::vector<CapturedFrameRecord> copy;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            copy = manual_frames_;
        }
        std::string msg;
        bool ok = solve_frames_to_preview_sync(copy, msg);
        if (ok) {
            {
                std::lock_guard<std::mutex> lock(mtx_);
                manual_frames_.clear();
            }
            if (auto_apply) {
                ok = apply_pending_alignment_sync(msg);
            }
        }
        set_status(msg, !ok);
    });
}

bool SyncEngine::recenter_sync_internal(std::string& msg_out) {
    AppSettings s = settings();
    UiLang lang = resolve_ui_lang(s.language);
    bool has_perm_snap = false;
    RigidTransform perm_snap;
    OpenVRBridge* vr = nullptr;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        has_perm_snap = has_perm_calib_;
        perm_snap = perm_T_qpMap_vutMap_;
        vr = shared_vr_;
    }
    if (!has_perm_snap) {
        msg_out = pick_lang(lang,
            "No saved room anchor yet. Run SLAM Room Align once first.",
            "尚未完成首次 SLAM 房间对齐，请先执行一次 SLAM 房间对齐。",
            "保存済みのルームアンカーがありません。先に SLAM ルーム整列を 1 回実行してください。",
            "저장된 공간 앵커가 없습니다. 먼저 SLAM 공간 정렬을 1회 실행하세요.");
        return false;
    }

    std::vector<VrDeviceInfo> devs;
    RigidTransform T_Qraw_QP_4dof;
    bool got_clean_pair = false;
    std::string last_err = pick_lang(lang,
        "Unable to read headset pose. Check headset connection.",
        "无法读取头显位姿，请检查连接。",
        "ヘッドセット姿勢を取得できません。接続を確認してください。",
        "헤드셋 포즈를 읽을 수 없습니다. 연결 상태를 확인하세요.");

    for (int attempt = 0; attempt < 5 && !stop_.load(); ++attempt) {
        if (attempt > 0) std::this_thread::sleep_for(std::chrono::milliseconds(110));

        std::vector<VrDeviceInfo> devs_pre;
        RigidTransform hmd_pre;
        bool got_pre = false;
        if (vr && vr->is_initialized()) {
            std::string verr;
            if (vr->poll_devices(devs_pre, verr)) {
                if (const VrDeviceInfo* hp0 = find_hmd_device(devs_pre); hp0 && hp0->pose_valid) {
                    hmd_pre = hp0->raw_pose;
                    got_pre = true;
                }
            }
        }

        QuestHeadPose hp = qp_lan_headpose(s.quest_host, s.quest_tcp_port, 1200);
        if (!hp.valid && !s.quest_adb_addr.empty()) hp = adb_headpose(s.quest_adb_addr);
        if (!hp.valid) {
            last_err = hp.error.empty()
                ? std::string(pick_lang(lang,
                    "Unable to read headset pose. Check connection.",
                    "无法读取头显位姿，请检查连接。",
                    "ヘッドセット姿勢を取得できません。接続を確認してください。",
                    "헤드셋 포즈를 읽을 수 없습니다. 연결을 확인하세요."))
                : fmt_lang(lang,
                    "Unable to read headset pose (%s).",
                    "无法读取头显位姿（%s）。",
                    "ヘッドセット姿勢の取得失敗（%s）。",
                    "헤드셋 포즈 읽기 실패(%s).", hp.error.c_str());
            continue;
        }

        devs.clear();
        if (vr && vr->is_initialized()) {
            std::string verr;
            vr->poll_devices(devs, verr);
        }
        if (devs.empty()) {
            OpenVRBridge tmp;
            std::string verr;
            if (tmp.init(false, verr)) tmp.poll_devices(devs, verr);
        }
        const VrDeviceInfo* hmd = find_hmd_device(devs);
        if (!hmd || !hmd->pose_valid) {
            last_err = pick_lang(lang,
                "SteamVR headset pose is invalid. Ensure the headset is awake.",
                "SteamVR 头显位姿无效，请确认头显已唤醒。",
                "SteamVR のヘッドセット姿勢が無効です。ヘッドセットを起動してください。",
                "SteamVR 헤드셋 포즈가 유효하지 않습니다. 헤드셋 상태를 확인하세요.");
            continue;
        }

        RigidTransform hmd_ref = hmd->raw_pose;
        if (got_pre) {
            double rot_span = rotation_angle_deg(hmd_pre.R(), hmd->raw_pose.R());
            double pos_span = (hmd_pre.t - hmd->raw_pose.t).norm();
            if (rot_span > 4.0 || pos_span > 0.04) {
                last_err = pick_lang(lang,
                    "Head moved too fast during sync. Hold still briefly and retry.",
                    "同步期间头部移动较大，请稍作停顿后重试。",
                    "同期中に頭が大きく動きました。一瞬静止して再試行してください。",
                    "동기화 중 머리 움직임이 컸습니다. 잠시 멈춘 뒤 다시 시도하세요.");
                continue;
            }
            hmd_ref = RigidTransform{"RAW", "H", (hmd_pre.t + hmd->raw_pose.t) * 0.5,
                                     Quat::midpoint(hmd_pre.q, hmd->raw_pose.q)};
        }

        double tilt = 0.0;
        T_Qraw_QP_4dof = RigidTransform::from_hmd_pair_4dof(hmd_ref, hp.T_qp_h, &tilt);
        if (tilt > 5.0) {
            last_err = pick_lang(lang,
                "Headset tilt mismatch detected. Keep head steady and retry.",
                "头显位姿倾角异常，请保持头部平稳后重试。",
                "ヘッドセットの傾き異常を検出しました。頭を安定させて再試行してください。",
                "헤드셋 기울기 이상이 감지되었습니다. 머리를 고정하고 다시 시도하세요.");
            continue;
        }
        got_clean_pair = true;
        break;
    }

    if (!got_clean_pair) {
        msg_out = last_err;
        return false;
    }

    RigidTransform T_Qraw_Vraw = T_Qraw_QP_4dof.compose(perm_snap);
    T_Qraw_Vraw = RigidTransform::from_yaw_translation("Qraw", "Vraw", T_Qraw_Vraw.yaw_rad(), T_Qraw_Vraw.t);

    std::vector<uint32_t> vut_ids;
    for (const auto& d : devs) {
        if (d.role_hint == "vut_tracker" && d.connected) vut_ids.push_back(d.open_vr_id);
    }
    std::string amsg;
    if (!spacecal_apply_transforms(vut_ids, T_Qraw_Vraw, path_backup(), s.dry_run, amsg)) {
        msg_out = amsg;
        return false;
    }
    if (!s.dry_run) {
        std::lock_guard<std::mutex> lock(mtx_);
        last_T_Q_Vraw_ = T_Qraw_Vraw;
        has_last_calib_ = true;
        last_synced_T_Qraw_qpMap_ = T_Qraw_QP_4dof;
        has_synced_ref_ = true;
        stage_ = AlignmentStage::Applied;
        rebuild_cached_map_previews_unlocked();
    }
    msg_out = s.dry_run
        ? pick_lang(lang,
            "Head-Pose Sync preview complete.",
            "头显位姿同步预览完成。",
            "HMD 位置同期プレビュー完了。",
            "헤드셋 위치 동기화 미리보기 완료.")
        : pick_lang(lang,
            "Trackers synced from current headset pose.",
            "已根据当前头显位姿同步追踪器位置。",
            "現在の HMD 位置からトラッカーを同期しました。",
            "현재 헤드셋 위치 기준으로 트래커를 동기화했습니다.");
    return true;
}

void SyncEngine::recenter_sync_async() {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Syncing from current headset pose...",
        "正在同步当前头显位姿...",
        "現在の HMD 位置から同期中...",
        "현재 헤드셋 위치로 동기화 중..."), [this]() {
        std::string msg;
        bool ok = recenter_sync_internal(msg);
        set_status(msg, !ok);
    });
}

void SyncEngine::drift_check_async() {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Checking alignment drift...",
        "正在校验当前空间偏差...",
        "現在の位置ズレを検証中...",
        "현재 공간 오차 확인 중..."), [this, lang]() {
        bool has_cal = false;
        RigidTransform T_cur;
        std::map<std::string, QuestProCameraCalib> cams_snap;
        VutAssetStatus vut_snap;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            has_cal = has_last_calib_;
            T_cur = last_T_Q_Vraw_;
            cams_snap = qp_cams_;
            vut_snap = vut_assets_;
        }
        if (!has_cal) {
            set_status(pick_lang(lang,
                "Not aligned yet. Run SLAM Room Align first.",
                "尚未完成 SLAM 房间对齐，请先执行 SLAM 房间对齐。",
                "まだ整列されていません。先に SLAM ルーム整列を実行してください。",
                "아직 정렬되지 않았습니다. 먼저 SLAM 공간 정렬을 실행하세요."), true);
            return;
        }
        if (!vut_snap.map_found || vut_snap.map_path.empty() || cams_snap.count("0") == 0 || cams_snap.count("1") == 0) {
            set_status(pick_lang(lang,
                "Missing room map or camera calibration for drift check.",
                "缺少房间地图或相机标定数据，无法校验偏差。",
                "ルームマップまたはカメラキャリブレーションが不足しているため検証できません。",
                "공간 맵 또는 카메라 캘리브레이션이 없어 오차를 확인할 수 없습니다."), true);
            return;
        }
        VutSlamMap vut_map;
        std::string merr;
        if (!load_vut_slam_map(vut_snap.map_path, vut_map, merr)) {
            set_status(fmt_lang(lang,
                "Failed to read room map: %s",
                "读取房间地图失败：%s",
                "ルームマップ読み込み失敗: %s",
                "공간 맵 읽기 실패: %s", merr.c_str()), true);
            return;
        }
        CapturedFrameRecord rec;
        std::string err;
        if (!capture_one_frame_sync(rec, err)) {
            set_status(err, true);
            return;
        }
        auto vr = verify_alignment_with_headset_frame(rec.image_frame, cams_snap.at("0"), cams_snap.at("1"), vut_map, T_cur);
        if (!vr.ok) {
            set_status(pick_lang(lang,
                "Not enough room features in view. Face walls or furniture and retry.",
                "当前视野房间特征不足，请面向墙面或家具后重试。",
                "視野内の特徴点が不足しています。壁や家具の方を向いて再試行してください。",
                "시야 내 공간 특징점이 부족합니다. 벽이나 가구 쪽을 보고 다시 시도하세요."), true);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mtx_);
            last_drift_mm_ = vr.median_p2plane_mm;
            last_drift_matched_ = vr.matched_points;
            drift_needs_recalib_ = vr.needs_realign;
        }
        set_status(fmt_lang(lang,
            "Drift check complete: %.1f mm (%s).",
            "空间校验完成：中位偏差 %.1f mm（%s）。",
            "ズレ検証完了: 中央誤差 %.1f mm（%s）。",
            "오차 확인 완료: %.1f mm (%s).",
            std::round(vr.median_p2plane_mm * 10.0) / 10.0,
            vr.needs_realign
                ? pick_lang(lang, "re-align recommended", "建议重新对齐", "再整列推奨", "재정렬 권장")
                : pick_lang(lang, "healthy", "状态良好", "良好", "양호")), false);
    });
}

void SyncEngine::rollback_async() {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Undoing last alignment...",
        "正在撤销上次对齐...",
        "前回の整列を取り消し中...",
        "이전 정렬 실행 취소 중..."), [this, lang]() {
        AppSettings s = settings();
        std::vector<uint32_t> rb_ids;
        RigidTransform rb_tf;
        bool rb_en = false;
        std::string perr;
        bool parsed = parse_rollback_snapshot(path_backup(), rb_ids, rb_tf, rb_en, perr);
        std::string msg;
        bool ok = spacecal_rollback(path_backup(), s.dry_run, msg);
        if (ok && !s.dry_run && parsed) {
            std::lock_guard<std::mutex> lock(mtx_);
            if (rb_en) {
                last_T_Q_Vraw_ = rb_tf;
                has_last_calib_ = true;
                stage_ = AlignmentStage::Applied;
            } else {
                has_last_calib_ = false;
                stage_ = AlignmentStage::Idle;
            }
            pending_.valid = false;
            rebuild_cached_map_previews_unlocked();
        }
        if (ok) {
            set_status(pick_lang(lang,
                "Reverted to previous alignment.",
                "已撤销上次对齐。",
                "前回の整列に戻しました。",
                "이전 정렬 상태로 복원했습니다."), false);
        } else {
            set_status(msg, true);
        }
    });
}

void SyncEngine::install_native_driver_async() {
    UiLang lang = resolve_ui_lang(settings().language);
    launch_action(pick_lang(lang,
        "Registering built-in SteamVR driver...",
        "正在注册内置 SteamVR 驱动...",
        "内蔵 SteamVR ドライバを登録中...",
        "내장 SteamVR 드라이버 등록 중..."), [this, lang]() {
        std::string msg;
        bool ok = register_native_driver(repo_root_ + "/driver/trackersync", msg);
        if (ok) {
            set_status(pick_lang(lang,
                "Built-in SteamVR driver registered. Restart SteamVR to activate.",
                "内置 SteamVR 驱动已注册，请重启 SteamVR 使驱动生效。",
                "内蔵 SteamVR ドライバを登録しました。SteamVR を再起動して有効にしてください。",
                "내장 SteamVR 드라이버가 등록되었습니다. SteamVR을 재시작하여 활성화하세요."), false);
        } else {
            set_status(msg, true);
        }
    });
}

} // namespace ts
