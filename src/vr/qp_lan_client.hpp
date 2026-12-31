#pragma once
// Quest Pro LAN daemon client (Winsock2 subnet UDP discovery + WinHTTP),
// optional ADB fallback/APK install helper, and VUT calibration/map discovery.

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/math_types.hpp"
#include "ui/i18n.hpp"

namespace ts {

struct DiscoveredQuestDaemon {
    std::string ip;
    int tcp_port = 19528;
    std::string mode;
    std::string device;
};

struct QuestHeadPose {
    bool valid = false;
    bool connected = false;
    std::string source;
    std::string transport; // "lan" | "adb"
    RigidTransform T_qp_h; // QP_NATIVE <- H
    std::string error;
};

// Extract the last balanced top-level JSON object from potentially log-prefixed CLI output.
inline bool extract_balanced_json_object(const std::string& text, std::string& json_out) {
    json_out.clear();
    bool in_str = false;
    bool esc = false;
    int depth = 0;
    size_t start = std::string::npos;
    std::string best;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (in_str) {
            if (esc) { esc = false; continue; }
            if (c == '\\') { esc = true; continue; }
            if (c == '"') in_str = false;
            continue;
        }
        if (c == '"') { in_str = true; continue; }
        if (c == '{') {
            if (depth == 0) start = i;
            depth++;
        } else if (c == '}' && depth > 0) {
            depth--;
            if (depth == 0 && start != std::string::npos) {
                std::string cand = text.substr(start, i - start + 1);
                if (cand.size() >= best.size()) best = std::move(cand);
                start = std::string::npos;
            }
        }
    }
    if (best.empty()) return false;
    json_out = std::move(best);
    return true;
}

// Parse Quest Pro head pose JSON from trackinginterface_cli (flat pos_x/rot_q_w)
// as well as Position/Orientation, position/orientation, position_m/rotation_xyzw,
// translation/rotation, pos/rot, rotation_wxyz, and nested wrapper schemas.
inline bool parse_headpose_json_text(
    const std::string& text,
    const std::string& source,
    const std::string& transport,
    QuestHeadPose& out
) {
    out = {};
    out.source = source;
    out.transport = transport;
    try {
        std::string payload;
        if (!extract_balanced_json_object(text, payload)) {
            out.error = "no JSON pose";
            return false;
        }
        auto j = nlohmann::json::parse(payload);
        out.connected = true;

        auto check_valid_flag = [&](const nlohmann::json& obj, bool& ok_out) {
            if (!obj.is_object() || !obj.contains("valid")) return;
            const auto& v = obj["valid"];
            if (v.is_boolean()) ok_out = v.get<bool>();
            else if (v.is_number_integer()) ok_out = (v.get<int64_t>() != 0);
            else if (v.is_string()) {
                std::string s = v.get<std::string>();
                ok_out = (s == "true" || s == "True" || s == "TRUE" || s == "1");
            }
        };

        bool is_valid_flag = true;
        check_valid_flag(j, is_valid_flag);
        if (!is_valid_flag) {
            out.error = j.value("error", "pose invalid");
            return false;
        }

        // Unwrap common container keys (up to 2 levels)
        for (int depth = 0; depth < 2 && j.is_object(); ++depth) {
            bool unwrapped = false;
            for (const char* key : {"head_pose", "HeadPose", "Pose", "pose", "data", "Data"}) {
                if (j.contains(key) && j[key].is_object()) {
                    j = j[key];
                    check_valid_flag(j, is_valid_flag);
                    if (!is_valid_flag) {
                        out.error = j.value("error", "pose invalid");
                        return false;
                    }
                    unwrapped = true;
                    break;
                }
            }
            if (!unwrapped) break;
        }

        auto read_vec3 = [](const nlohmann::json& v, Vec3& dst) -> bool {
            if (v.is_array() && v.size() >= 3) {
                dst = {v.at(0).get<double>(), v.at(1).get<double>(), v.at(2).get<double>()};
                return true;
            }
            if (v.is_object()) {
                if (v.contains("x") && v.contains("y") && v.contains("z")) {
                    dst = {v.at("x").get<double>(), v.at("y").get<double>(), v.at("z").get<double>()};
                    return true;
                }
                if (v.contains("X") && v.contains("Y") && v.contains("Z")) {
                    dst = {v.at("X").get<double>(), v.at("Y").get<double>(), v.at("Z").get<double>()};
                    return true;
                }
            }
            return false;
        };

        auto read_quat_xyzw = [](const nlohmann::json& v, bool wxyz_array, double& qx, double& qy, double& qz, double& qw) -> bool {
            if (v.is_array() && v.size() >= 4) {
                if (wxyz_array) {
                    qw = v.at(0).get<double>(); qx = v.at(1).get<double>();
                    qy = v.at(2).get<double>(); qz = v.at(3).get<double>();
                } else {
                    qx = v.at(0).get<double>(); qy = v.at(1).get<double>();
                    qz = v.at(2).get<double>(); qw = v.at(3).get<double>();
                }
                return true;
            }
            if (v.is_object()) {
                if (v.contains("x") && v.contains("y") && v.contains("z") && v.contains("w")) {
                    qx = v.at("x").get<double>(); qy = v.at("y").get<double>();
                    qz = v.at("z").get<double>(); qw = v.at("w").get<double>();
                    return true;
                }
                if (v.contains("X") && v.contains("Y") && v.contains("Z") && v.contains("W")) {
                    qx = v.at("X").get<double>(); qy = v.at("Y").get<double>();
                    qz = v.at("Z").get<double>(); qw = v.at("W").get<double>();
                    return true;
                }
            }
            return false;
        };

        Vec3 pos{};
        double qx = 0.0, qy = 0.0, qz = 0.0, qw = 1.0;
        bool parsed_pos = false;
        bool parsed_rot = false;

        if (j.contains("pos_x") && j.contains("pos_y") && j.contains("pos_z")) {
            pos = {j.at("pos_x").get<double>(), j.at("pos_y").get<double>(), j.at("pos_z").get<double>()};
            parsed_pos = true;
        }
        if (j.contains("rot_q_x") && j.contains("rot_q_y") && j.contains("rot_q_z") && j.contains("rot_q_w")) {
            qx = j.at("rot_q_x").get<double>();
            qy = j.at("rot_q_y").get<double>();
            qz = j.at("rot_q_z").get<double>();
            qw = j.at("rot_q_w").get<double>();
            parsed_rot = true;
        }

        if (!parsed_pos) {
            for (const char* pk : {"Position", "position", "position_m", "translation_m", "translation", "pos"}) {
                if (j.contains(pk) && read_vec3(j[pk], pos)) {
                    parsed_pos = true;
                    break;
                }
            }
        }
        if (!parsed_rot) {
            if (j.contains("rotation_wxyz") && read_quat_xyzw(j["rotation_wxyz"], true, qx, qy, qz, qw)) {
                parsed_rot = true;
            } else {
                for (const char* rk : {"Orientation", "orientation", "rotation_xyzw", "rotation", "rot", "quat"}) {
                    if (j.contains(rk) && read_quat_xyzw(j[rk], false, qx, qy, qz, qw)) {
                        parsed_rot = true;
                        break;
                    }
                }
            }
        }

        if (!parsed_pos || !parsed_rot) {
            out.error = "unrecognized pose JSON schema";
            return false;
        }

        if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) ||
            !std::isfinite(qx) || !std::isfinite(qy) || !std::isfinite(qz) || !std::isfinite(qw)) {
            out.error = "non-finite pose values";
            return false;
        }
        if (std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw) < 1e-6) {
            out.error = "degenerate quaternion";
            return false;
        }
        out.T_qp_h = RigidTransform{"QP_NATIVE", "H", pos, Quat::canonicalize(qx, qy, qz, qw)};
        out.valid = true;
        return true;
    } catch (const std::exception& ex) {
        out.error = ex.what();
        return false;
    }
}

struct StereoCaptureBundle {
    bool ok = false;
    std::string error;
    std::string transport; // "lan" | "adb"
    int width = 1280;
    int height = 1024;
    std::vector<uint8_t> cam0;
    std::vector<uint8_t> cam1;
    QuestHeadPose head_pose;
    bool pids_unchanged = false;
    double capture_ms = 0.0;
};

struct QuestHealthInfo {
    bool ok = false;
    std::string mode;
    int64_t uptime_s = 0;
    int64_t captures_ok = 0;
    int64_t captures_err = 0;
    std::string error;
};

// Enumerate 255.255.255.255 + /24 directed broadcasts for all active IPv4 adapters.
std::vector<std::string> get_local_broadcast_addrs();

// UDP subnet-directed broadcast discovery for TrackerSync Quest Agent (port 19529).
std::vector<DiscoveredQuestDaemon> discover_quest_pro_daemons(int udp_port = 19529, int timeout_ms = 500);

// WinHTTP GET helpers for Quest Pro LAN daemon (port 19528).
QuestHealthInfo qp_lan_health(const std::string& host, int port = 19528, int timeout_ms = 1200);
QuestHeadPose qp_lan_headpose(const std::string& host, int port = 19528, int timeout_ms = 1500);
StereoCaptureBundle qp_lan_capture(const std::string& host, int port = 19528, int timeout_ms = 5000);
bool qp_lan_download_calibration(const std::string& host, int port, const std::string& dst_path, std::string& err_out);
bool qp_lan_sync_mapdb_summary(const std::string& host, int port, int& file_count_out, int64_t& total_bytes_out, std::string& err_out);
bool qp_lan_sync_mapdb_files(
    const std::string& host,
    int port,
    const std::string& dst_dir,
    int& downloaded_count_out,
    int& total_relevant_out,
    std::string& err_out
);

// Optional ADB helpers (used only during initial connect / APK install / ADB map extraction).
struct AdbProbeStatus {
    bool adb_found = false;
    std::string adb_path;
    std::vector<std::string> devices;
    std::vector<std::string> unauthorized;
};

std::string find_adb_executable();
AdbProbeStatus adb_probe_status();
std::vector<std::string> adb_list_devices();
bool adb_connect(const std::string& addr, std::string& out_msg);
bool adb_install_apk(const std::string& serial, const std::string& apk_path, std::string& out_msg, UiLang lang = UiLang::En);
bool adb_pull_online_calibration(const std::string& serial, const std::string& dst_path, std::string& err_out, UiLang lang = UiLang::En);
bool adb_pull_mapdb_files(const std::string& serial, const std::string& dst_dir, int& pulled_count_out, std::string& err_out, UiLang lang = UiLang::En);
bool adb_pull_quest_assets(const std::string& repo_root, const std::string& adb_addr_override, std::string& msg_out, UiLang lang = UiLang::En);
QuestHeadPose adb_headpose(const std::string& serial);

// Ready-to-copy manual terminal commands for guided dialogs & troubleshooting.
inline std::string build_quest_adb_manual_commands(const std::string& serial_or_empty = "") {
    std::string s = serial_or_empty.empty() ? "" : ("-s " + serial_or_empty + " ");
    return
        "# 1. 检查头显 ADB 连接（首次请在头显内点击“允许 USB 调试”）\n"
        "adb devices\n\n"
        "# 2. （可选）安装头显端 App，用于后续 Wi-Fi 自动发现与同步\n"
        "adb " + s + "install -r trackersync-qp-agent.apk\n\n"
        "# 3. 通过 ADB 提取头显相机标定（首次请在头显内 Magisk 弹窗点允许）\n"
        "mkdir captures\\quest_pro\\mapdb\n"
        "adb " + s + "shell \"su -c 'cp $(ls -t /persist/calibration/online/* | head -n 1) /data/local/tmp/ts_cal.json && chmod 644 /data/local/tmp/ts_cal.json'\"\n"
        "adb " + s + "pull /data/local/tmp/ts_cal.json captures/quest_pro/online_calibration.json\n"
        "adb " + s + "shell rm -f /data/local/tmp/ts_cal.json\n\n"
        "# 4. 通过 ADB 提取头显 SLAM 房间地图（仅读取未加密地图子文件，约 3 MB）\n"
        "adb " + s + "shell \"su -c 'rm -rf /data/local/tmp/ts_mapdb && mkdir -p /data/local/tmp/ts_mapdb && cp /data/misc/vision/insideout/mapdb/nd_*_1.mapdata /data/misc/vision/insideout/mapdb/nd_*_3.mapdata /data/misc/vision/insideout/mapdb/nd_*_16.mapdata /data/local/tmp/ts_mapdb/ 2>/dev/null; chmod 644 /data/local/tmp/ts_mapdb/*'\"\n"
        "adb " + s + "pull /data/local/tmp/ts_mapdb/. captures/quest_pro/mapdb/\n"
        "adb " + s + "shell rm -rf /data/local/tmp/ts_mapdb\n";
}

inline std::string build_vut_manual_commands(const std::string& retriever_path = "") {
    std::string tool = retriever_path.empty()
        ? R"(C:\Program Files (x86)\VIVE\VIVE Hub\VIVE Ultimate Tracker\ViveUTUpdateManager\UTCollectLog\Tools\TrackerLogRetriever\UTLogRetriever.exe)"
        : retriever_path;
    return
        "# 1. 用 USB-C 数据线将任意 1 个 VIVE Ultimate Tracker 直连电脑\n"
        "# 2. 一键提取（推荐）\n"
        ".\\TrackerSync.exe --pull-vut-map\n\n"
        "# 或手动调用 VIVE Hub 官方工具并仅解包 map_*.db：\n"
        "\"" + tool + "\" \"-LogFolder:captures\\vut_map\" -getmap\n"
        "# 解包生成的 hdlog_*.tgz 后点击界面“重新扫描”即可\n";
}

// Generic VUT Calibration.json & map_*.db auto-discovery on Windows.
struct VutAssetStatus {
    bool calib_found = false;
    std::string calib_path;
    bool map_found = false;
    std::string map_path;
    bool retriever_found = false;
    std::string retriever_path;
    int archive_count = 0;
};
VutAssetStatus discover_vut_assets(const std::string& repo_root);

// Locate HTC VIVE Hub's official UTLogRetriever.exe via %LOCALAPPDATA%\openvr\openvrpaths.vrpath.
std::string find_vut_log_retriever();

// Extract only unencrypted map_*.db from an hdlog_*.tgz archive using built-in Windows tar.exe.
bool extract_vut_map_from_tgz(const std::string& tgz_path, const std::string& out_dir, std::string& map_db_out, std::string& err_out, UiLang lang = UiLang::En);

// Invoke official VIVE Hub UTLogRetriever.exe (-LogFolder:<dir> -getmap) to pull VUT room map over USB,
// then unpack map_*.db (never touches encrypted kf_*.db).
bool pull_vut_map_via_vive_hub(const std::string& repo_root, std::string& map_db_out, std::string& msg_out, UiLang lang = UiLang::En);

} // namespace ts
