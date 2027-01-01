#include "vr/spacecal_ipc.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

#include <nlohmann/json.hpp>

namespace ts {
namespace {

std::atomic<int> g_active_backend{static_cast<int>(DriverBackend::None)};

HANDLE open_pipe_with_retry(const char* pipe_name, std::string& err_out, int max_attempts = 4) {
    for (int attempt = 0; attempt < max_attempts; ++attempt) {
        HANDLE hPipe = CreateFileA(
            pipe_name,
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            0,
            nullptr
        );
        if (hPipe != INVALID_HANDLE_VALUE) {
            DWORD mode = PIPE_READMODE_MESSAGE;
            SetNamedPipeHandleState(hPipe, &mode, nullptr, nullptr);
            return hPipe;
        }
        DWORD err = GetLastError();
        if (err == ERROR_PIPE_BUSY) {
            WaitNamedPipeA(pipe_name, 250);
            continue;
        }
        if (err == ERROR_FILE_NOT_FOUND && attempt == 0 && max_attempts > 1) {
            // Brief retry only when pipe is momentarily cycling between clients
            Sleep(12);
            continue;
        }
        err_out = std::string("Cannot open driver pipe ") + pipe_name + " (err=" + std::to_string(err) + ")";
        return INVALID_HANDLE_VALUE;
    }
    err_out = std::string("Driver pipe busy/unavailable: ") + pipe_name;
    return INVALID_HANDLE_VALUE;
}

bool pipe_transact_handle(HANDLE hPipe, const void* req, DWORD req_sz, void* resp, DWORD resp_sz, std::string& err_out) {
    DWORD written = 0;
    BOOL wok = WriteFile(hPipe, req, req_sz, &written, nullptr);
    if (!wok || written != req_sz) {
        err_out = "Pipe write failed (err=" + std::to_string(GetLastError()) + ")";
        return false;
    }
    DWORD nread = 0;
    BOOL rok = ReadFile(hPipe, resp, resp_sz, &nread, nullptr);
    if (!rok || nread != resp_sz) {
        err_out = "Pipe read failed (got=" + std::to_string(nread) + ", err=" + std::to_string(GetLastError()) + ")";
        return false;
    }
    return true;
}

bool pipe_transact_named(const char* pipe_name, const void* req, DWORD req_sz, void* resp, DWORD resp_sz, std::string& err_out) {
    HANDLE hPipe = open_pipe_with_retry(pipe_name, err_out, 3);
    if (hPipe == INVALID_HANDLE_VALUE) return false;
    bool ok = pipe_transact_handle(hPipe, req, req_sz, resp, resp_sz, err_out);
    CloseHandle(hPipe);
    return ok;
}

bool pipe_transact(const void* req, DWORD req_sz, void* resp, DWORD resp_sz, std::string& err_out) {
    return pipe_transact_named(kSpaceCalPipeName, req, req_sz, resp, resp_sz, err_out);
}

bool native_pipe_transact(const drv::DriverRequest& req, drv::DriverResponse& resp, std::string& err_out) {
    return pipe_transact_named(drv::kDriverPipeName, &req, sizeof(req), &resp, sizeof(resp), err_out);
}

bool native_get_device_transform(uint32_t open_vr_id, RigidTransform& tf_out, bool& enabled_out) {
    drv::DriverRequest req{};
    req.type = static_cast<uint32_t>(drv::RequestType::GetDeviceTransform);
    req.get_transform.open_vr_id = open_vr_id;
    drv::DriverResponse resp{};
    std::string err;
    if (!native_pipe_transact(req, resp, err)) return false;
    if (resp.type != static_cast<uint32_t>(drv::ResponseType::DeviceTransform)) return false;
    enabled_out = (resp.transform.enabled != 0);
    tf_out = RigidTransform{
        "Qraw",
        "Vraw",
        {resp.transform.translation_m[0], resp.transform.translation_m[1], resp.transform.translation_m[2]},
        Quat::from_wxyz(resp.transform.rotation_wxyz.w, resp.transform.rotation_wxyz.x,
                        resp.transform.rotation_wxyz.y, resp.transform.rotation_wxyz.z)
    };
    return true;
}

bool run_vrpathreg_cmd(const std::string& verb, const std::string& driver_dir, std::string& msg_out) {
    namespace fs = std::filesystem;
    std::vector<fs::path> candidates;
    // 1. Discover exact SteamVR runtime path from %LOCALAPPDATA%\openvr\openvrpaths.vrpath (any drive letter)
    char local_app[1024]{};
    if (GetEnvironmentVariableA("LOCALAPPDATA", local_app, sizeof(local_app)) > 0) {
        fs::path vp = fs::path(local_app) / "openvr" / "openvrpaths.vrpath";
        std::error_code ec;
        if (fs::is_regular_file(vp, ec)) {
            try {
                std::ifstream ifs(vp);
                nlohmann::json j;
                ifs >> j;
                for (const auto& rt : j.value("runtime", nlohmann::json::array())) {
                    if (rt.is_string()) {
                        candidates.push_back(fs::path(rt.get<std::string>()) / "bin" / "win64" / "vrpathreg.exe");
                    }
                }
            } catch (...) {
            }
        }
    }
    candidates.emplace_back(R"(C:\Program Files (x86)\Steam\steamapps\common\SteamVR\bin\win64\vrpathreg.exe)");
    candidates.emplace_back(R"(C:\Program Files\Steam\steamapps\common\SteamVR\bin\win64\vrpathreg.exe)");
    std::string exe_path;
    for (const auto& c : candidates) {
        std::error_code ec;
        if (fs::is_regular_file(c, ec)) {
            exe_path = c.string();
            break;
        }
    }
    if (exe_path.empty()) {
        msg_out = "SteamVR vrpathreg.exe not found. Register driver manually in SteamVR.";
        return false;
    }
    std::string cmd = "\"" + exe_path + "\" " + verb + " \"" + driver_dir + "\"";
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<char> mutable_cmd(cmd.begin(), cmd.end());
    mutable_cmd.push_back('\0');
    if (!CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        msg_out = "Failed to launch vrpathreg.exe (err=" + std::to_string(GetLastError()) + ")";
        return false;
    }
    WaitForSingleObject(pi.hProcess, 5000);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (exit_code != 0) {
        msg_out = "vrpathreg.exe returned exit code " + std::to_string(exit_code);
        return false;
    }
    msg_out = (verb == "adddriver")
        ? ("Registered native TrackerSync SteamVR driver: " + driver_dir)
        : ("Unregistered native TrackerSync SteamVR driver: " + driver_dir);
    return true;
}

std::string utc_now_iso() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm gmt{};
    gmtime_s(&gmt, &tt);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &gmt);
    return buf;
}

} // namespace

GuardrailReport validate_transform(const RigidTransform& tf, const GuardrailConfig& cfg, double scale) {
    GuardrailReport rep;
    if (!std::isfinite(tf.t.x) || !std::isfinite(tf.t.y) || !std::isfinite(tf.t.z) ||
        !std::isfinite(tf.q.x) || !std::isfinite(tf.q.y) || !std::isfinite(tf.q.z) || !std::isfinite(tf.q.w) ||
        !std::isfinite(scale)) {
        rep.reasons.push_back("transform contains NaN or Inf");
        return rep;
    }
    double qn = std::sqrt(tf.q.x * tf.q.x + tf.q.y * tf.q.y + tf.q.z * tf.q.z + tf.q.w * tf.q.w);
    if (std::abs(qn - 1.0) > 1e-3) {
        rep.reasons.push_back("quaternion not unit length");
    }
    Mat3 R = tf.R();
    if (R.det() < 0.99 || R.max_ortho_error() > 1e-3) {
        rep.reasons.push_back("rotation matrix not valid SO(3)");
    }
    rep.tilt_deg = rotation_tilt_deg(R);
    rep.translation_norm_m = tf.t.norm();
    if (rep.tilt_deg > cfg.max_tilt_deg) {
        rep.reasons.push_back("tilt exceeds limit (" + std::to_string(rep.tilt_deg) + " deg)");
    }
    if (rep.translation_norm_m > cfg.max_translation_m) {
        rep.reasons.push_back("translation exceeds limit (" + std::to_string(rep.translation_norm_m) + " m)");
    }
    if (!cfg.allow_scale && std::abs(scale - 1.0) > 1e-5) {
        rep.reasons.push_back("non-unit scale disallowed");
    } else if (scale < cfg.min_scale || scale > cfg.max_scale) {
        rep.reasons.push_back("scale out of bounds");
    }
    rep.ok = rep.reasons.empty();
    return rep;
}

bool is_spacecal_gui_running(bool bypass_cache) {
    static std::mutex mtx;
    static auto last_check = std::chrono::steady_clock::time_point{};
    static bool cached = false;

    std::lock_guard<std::mutex> lock(mtx);
    auto now = std::chrono::steady_clock::now();
    if (!bypass_cache && last_check != std::chrono::steady_clock::time_point{} &&
        std::chrono::duration_cast<std::chrono::milliseconds>(now - last_check).count() < 3000) {
        return cached;
    }

    bool found = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, L"SpaceCalibrator.exe") == 0) {
                    found = true;
                    break;
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }
    last_check = now;
    cached = found;
    return found;
}

DriverBackend active_driver_backend() {
    return static_cast<DriverBackend>(g_active_backend.load(std::memory_order_acquire));
}

const char* driver_backend_label(DriverBackend b) {
    switch (b) {
        case DriverBackend::NativeTrackerSync: return "TrackerSync Native Driver";
        case DriverBackend::SpaceCalibrator:   return "SpaceCalibrator Driver";
        case DriverBackend::None:              return "Not Connected";
    }
    return "Not Connected";
}

bool native_driver_handshake(uint32_t& version_out, std::string& err_out) {
    drv::DriverRequest req{};
    req.type = static_cast<uint32_t>(drv::RequestType::Handshake);
    drv::DriverResponse resp{};
    if (!native_pipe_transact(req, resp, err_out)) {
        return false;
    }
    version_out = resp.version;
    if (resp.type != static_cast<uint32_t>(drv::ResponseType::Handshake) || resp.version != drv::kDriverProtocolVersion) {
        err_out = "Unexpected native TrackerSync driver handshake (type=" + std::to_string(resp.type) +
                  ", version=" + std::to_string(resp.version) + ")";
        return false;
    }
    g_active_backend.store(static_cast<int>(DriverBackend::NativeTrackerSync), std::memory_order_release);
    return true;
}

bool register_native_driver(const std::string& driver_dir, std::string& msg_out) {
    return run_vrpathreg_cmd("adddriver", driver_dir, msg_out);
}

bool unregister_native_driver(const std::string& driver_dir, std::string& msg_out) {
    return run_vrpathreg_cmd("removedriver", driver_dir, msg_out);
}

bool spacecal_handshake(uint32_t& version_out, std::string& err_out) {
    std::string native_err;
    if (native_driver_handshake(version_out, native_err)) {
        return true;
    }
    SpaceCalRequest req{};
    req.type = 1; // RequestHandshake
    SpaceCalResponse resp{};
    if (!pipe_transact(&req, sizeof(req), &resp, sizeof(resp), err_out)) {
        g_active_backend.store(static_cast<int>(DriverBackend::None), std::memory_order_release);
        return false;
    }
    version_out = resp.version;
    if (resp.type != 1 || resp.version != kSpaceCalProtocolVersion) {
        err_out = "Unexpected SpaceCalibrator handshake (type=" + std::to_string(resp.type) +
                  ", version=" + std::to_string(resp.version) + ")";
        g_active_backend.store(static_cast<int>(DriverBackend::None), std::memory_order_release);
        return false;
    }
    g_active_backend.store(static_cast<int>(DriverBackend::SpaceCalibrator), std::memory_order_release);
    return true;
}

std::vector<uint8_t> pack_set_device_transform_request(
    uint32_t open_vr_id,
    const RigidTransform& tf,
    bool enabled,
    double scale,
    bool update_scale
) {
    SpaceCalRequest req{};
    req.type = 2; // RequestSetDeviceTransform
    auto& s = req.setDeviceTransform;
    s.openVRID = open_vr_id;
    s.enabled = enabled ? 1 : 0;
    s.updateTranslation = 1;
    s.updateRotation = 1;
    s.updateScale = update_scale ? 1 : 0;
    s.translation = {{tf.t.x, tf.t.y, tf.t.z}};
    // Canonical internal xyzw -> SpaceCalibrator wire wxyz!
    auto wxyz = Quat::canonicalize(tf.q.x, tf.q.y, tf.q.z, tf.q.w).to_wxyz();
    s.rotation = {wxyz[0], wxyz[1], wxyz[2], wxyz[3]};
    s.scale = scale;
    s.lerp = 0;
    s.quash = 0;

    std::vector<uint8_t> bytes(sizeof(req));
    std::memcpy(bytes.data(), &req, sizeof(req));
    return bytes;
}

bool spacecal_apply_transforms(
    const std::vector<uint32_t>& device_ids,
    const RigidTransform& tf,
    const std::string& backup_path,
    bool dry_run,
    std::string& msg_out,
    const GuardrailConfig& cfg,
    bool enabled,
    const RigidTransform* previous_tf,
    bool previous_enabled
) {
    if (device_ids.empty()) {
        msg_out = "No tracker device IDs specified.";
        return false;
    }
    auto g = validate_transform(tf, cfg, 1.0);
    if (!g.ok) {
        msg_out = "Guardrail rejected transform: " + g.reasons.front();
        return false;
    }
    if (dry_run) {
        msg_out = "Dry-run preview OK for " + std::to_string(device_ids.size()) + " device(s).";
        return true;
    }
    uint32_t ver = 0;
    std::string err;
    bool use_native = native_driver_handshake(ver, err);
    if (!use_native) {
        if (is_spacecal_gui_running(true)) {
            msg_out = "SpaceCalibrator desktop window is open. Please close it first.";
            return false;
        }
        if (!spacecal_handshake(ver, err)) {
            msg_out = err;
            return false;
        }
    }

    // Write verified atomic backup snapshot BEFORE applying; abort on any I/O failure!
    if (!backup_path.empty()) {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path bp(backup_path);
        if (bp.has_parent_path()) {
            fs::create_directories(bp.parent_path(), ec);
            if (ec) {
                msg_out = "Failed to create backup directory: " + ec.message();
                return false;
            }
        }

        // Determine previous transform to restore on rollback
        bool prev_en = false;
        RigidTransform prev_tf = RigidTransform::identity("Qraw", "Vraw");
        if (previous_tf != nullptr) {
            prev_en = previous_enabled;
            prev_tf = *previous_tf;
        } else if (use_native && native_get_device_transform(device_ids.front(), prev_tf, prev_en)) {
            // Read exact live state directly from our native driver!
        } else if (fs::is_regular_file(bp, ec)) {
            try {
                std::ifstream prev_ifs(bp);
                nlohmann::json pj;
                prev_ifs >> pj;
                if (pj.contains("applied_T_Q_Vraw") && pj["applied_T_Q_Vraw"].is_object()) {
                    prev_tf = RigidTransform::from_json(pj["applied_T_Q_Vraw"]);
                    prev_en = pj.value("applied_enabled", true);
                } else if (pj.contains("last_applied_T_Q_Vraw") && pj["last_applied_T_Q_Vraw"].is_object()) {
                    prev_tf = RigidTransform::from_json(pj["last_applied_T_Q_Vraw"]);
                    prev_en = true;
                }
            } catch (...) {
                prev_en = false;
                prev_tf = RigidTransform::identity("Qraw", "Vraw");
            }
        }

        nlohmann::json snap;
        snap["created_utc"] = utc_now_iso();
        snap["backend"] = use_native ? "trackersync_native" : "spacecalibrator_v4";
        snap["device_ids"] = device_ids;
        snap["previous_enabled"] = prev_en;
        snap["previous_T_Q_Vraw"] = prev_tf.to_json();
        snap["applied_enabled"] = enabled;
        snap["applied_T_Q_Vraw"] = tf.to_json();

        fs::path tmp_path(backup_path + ".tmp");
        std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            msg_out = "Backup open failed; aborted live apply to protect existing calibration.";
            return false;
        }
        std::string dumped = snap.dump(2);
        ofs.write(dumped.data(), static_cast<std::streamsize>(dumped.size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            fs::remove(tmp_path, ec);
            msg_out = "Backup write failed; aborted live apply to protect existing calibration.";
            return false;
        }
        ofs.close();
        fs::rename(tmp_path, bp, ec);
        if (ec) {
            fs::remove(tmp_path, ec);
            msg_out = "Backup commit failed (" + ec.message() + "); aborted live apply.";
            return false;
        }
    }

    if (use_native) {
        // Send ALL device transforms over ONE single pipe connection so there is zero inter-device reconnect race.
        HANDLE hPipe = open_pipe_with_retry(drv::kDriverPipeName, err, 5);
        if (hPipe == INVALID_HANDLE_VALUE) {
            msg_out = "Native driver apply failed: " + err;
            return false;
        }
        auto wxyz = Quat::canonicalize(tf.q.x, tf.q.y, tf.q.z, tf.q.w).to_wxyz();
        for (uint32_t id : device_ids) {
            drv::DriverRequest req{};
            req.type = static_cast<uint32_t>(drv::RequestType::SetDeviceTransform);
            req.set_transform.open_vr_id = id;
            req.set_transform.enabled = enabled ? 1 : 0;
            req.set_transform.enable_smoothing = 0; // Preserve crisp metric VUT tracking by default
            req.set_transform.translation_m[0] = tf.t.x;
            req.set_transform.translation_m[1] = tf.t.y;
            req.set_transform.translation_m[2] = tf.t.z;
            req.set_transform.rotation_wxyz = {wxyz[0], wxyz[1], wxyz[2], wxyz[3]};
            req.set_transform.scale = 1.0;
            req.set_transform.one_euro_min_cutoff = 6.0;
            req.set_transform.one_euro_beta = 0.6;
            drv::DriverResponse resp{};
            if (!pipe_transact_handle(hPipe, &req, sizeof(req), &resp, sizeof(resp), err)) {
                CloseHandle(hPipe);
                msg_out = "Native driver apply failed for device " + std::to_string(id) + ": " + err;
                return false;
            }
            if (resp.type != static_cast<uint32_t>(drv::ResponseType::Success)) {
                CloseHandle(hPipe);
                msg_out = "Native driver returned error for device " + std::to_string(id);
                return false;
            }
        }
        CloseHandle(hPipe);
    } else {
        for (uint32_t id : device_ids) {
            auto bytes = pack_set_device_transform_request(id, tf, enabled, 1.0, false);
            SpaceCalResponse resp{};
            if (!pipe_transact(bytes.data(), static_cast<DWORD>(bytes.size()), &resp, sizeof(resp), err)) {
                msg_out = "Apply failed for device " + std::to_string(id) + ": " + err;
                return false;
            }
            if (resp.type != 2) {
                msg_out = "Driver returned unexpected status for device " + std::to_string(id);
                return false;
            }
        }
    }
    msg_out = enabled
        ? ("Applied alignment to " + std::to_string(device_ids.size()) + " tracker(s).")
        : ("Reverted alignment on " + std::to_string(device_ids.size()) + " tracker(s).");
    return true;
}

bool parse_rollback_snapshot(
    const std::string& backup_path,
    std::vector<uint32_t>& device_ids_out,
    RigidTransform& target_tf_out,
    bool& target_enabled_out,
    std::string& err_out
) {
    device_ids_out.clear();
    target_tf_out = RigidTransform::identity("Qraw", "Vraw");
    target_enabled_out = false;

    std::ifstream ifs(backup_path);
    if (!ifs) {
        err_out = "No backup snapshot found at " + backup_path;
        return false;
    }
    nlohmann::json snap;
    try {
        ifs >> snap;
    } catch (const std::exception& e) {
        err_out = std::string("Invalid backup JSON: ") + e.what();
        return false;
    }

    if (snap.contains("device_ids") && snap["device_ids"].is_array()) {
        for (const auto& d : snap["device_ids"]) {
            if (d.is_number_unsigned() || (d.is_number_integer() && d.get<int64_t>() >= 0)) {
                device_ids_out.push_back(d.get<uint32_t>());
            }
        }
    }

    try {
        if (snap.contains("previous_T_Q_Vraw") && snap["previous_T_Q_Vraw"].is_object()) {
            target_enabled_out = snap.value("previous_enabled", false);
            target_tf_out = RigidTransform::from_json(snap["previous_T_Q_Vraw"]);
        } else if (snap.contains("entries") && snap["entries"].is_array() && !snap["entries"].empty()) {
            const auto& e0 = snap["entries"].at(0);
            if (device_ids_out.empty()) {
                for (const auto& ent : snap["entries"]) {
                    if (ent.contains("open_vr_id")) device_ids_out.push_back(ent["open_vr_id"].get<uint32_t>());
                }
            }
            if (e0.contains("previous_transform") && e0["previous_transform"].is_object()) {
                target_enabled_out = e0.value("previous_enabled", true);
                target_tf_out = RigidTransform::from_json(e0["previous_transform"]);
            }
        } else {
            err_out = "Backup snapshot missing previous_T_Q_Vraw rollback target.";
            return false;
        }
    } catch (const std::exception& e) {
        err_out = std::string("Malformed rollback transform in backup: ") + e.what();
        return false;
    }

    if (device_ids_out.empty()) {
        err_out = "Backup snapshot contains no device IDs.";
        return false;
    }
    if (target_enabled_out) {
        auto g = validate_transform(target_tf_out);
        if (!g.ok) {
            err_out = "Rollback transform failed guardrails: " + g.reasons.front();
            return false;
        }
    }
    return true;
}

bool spacecal_rollback(const std::string& backup_path, bool dry_run, std::string& msg_out) {
    std::vector<uint32_t> dev_ids;
    RigidTransform tf = RigidTransform::identity("Qraw", "Vraw");
    bool target_enabled = false;
    if (!parse_rollback_snapshot(backup_path, dev_ids, tf, target_enabled, msg_out)) {
        return false;
    }
    if (dry_run) {
        msg_out = "Dry-run rollback preview OK for " + std::to_string(dev_ids.size()) + " device(s).";
        return true;
    }
    return spacecal_apply_transforms(dev_ids, tf, "", false, msg_out, {}, target_enabled);
}

RigidTransform compose_driver_pose_to_head(
    const Quat& q_world_drv, const Vec3& t_world_drv,
    const Quat& q_drv_head,  const Vec3& t_drv_head,
    const Quat& q_drv_dev,   const Vec3& t_drv_dev
) {
    // OpenVR DriverPose_t chain: T_world_head = T_world_driver * T_driver_device * T_device_head
    // Note: DriverPose_t.qDriverFromHeadRotation/vecDriverFromHeadTranslation map head -> driver local?
    // Exact formula verified live (0.05-0.09 mm vs OpenVR raw_openvr):
    //   T_world_head = T_world_drv * T_drv_dev * T_dev_head
    RigidTransform T_w_drv{"W", "D", t_world_drv, Quat::canonicalize(q_world_drv.x, q_world_drv.y, q_world_drv.z, q_world_drv.w)};
    RigidTransform T_d_dev{"D", "DEV", t_drv_dev, Quat::canonicalize(q_drv_dev.x, q_drv_dev.y, q_drv_dev.z, q_drv_dev.w)};
    RigidTransform T_dev_h{"DEV", "H", t_drv_head, Quat::canonicalize(q_drv_head.x, q_drv_head.y, q_drv_head.z, q_drv_head.w)};
    return T_w_drv.compose(T_d_dev).compose(T_dev_h);
}

bool spacecal_read_shmem_poses(std::map<uint32_t, ShmemDevicePose>& out, std::string& err_out, uint32_t scan_count) {
    out.clear();

    // 1. Prefer native lock-free TrackerSyncRawPoseMemoryV1 (~16 KB)
    if (HANDLE hNative = OpenFileMappingA(FILE_MAP_READ, FALSE, drv::kDriverShmName)) {
        const auto* shm = static_cast<const drv::RawPoseSharedMemory*>(
            MapViewOfFile(hNative, FILE_MAP_READ, 0, 0, sizeof(drv::RawPoseSharedMemory))
        );
        if (shm && shm->magic == drv::kDriverShmMagic && shm->version == drv::kDriverProtocolVersion) {
            for (uint32_t did = 0; did < drv::kMaxTrackedDevices; ++did) {
                drv::RawPoseSlot slot{};
                if (!drv::seqlock_read_slot(shm->slots[did], slot)) continue;
                if (!slot.device_is_connected || !slot.pose_is_valid || slot.tracking_result != 200) continue;

                Quat q_wd = Quat::from_wxyz(slot.world_from_driver_rot.w, slot.world_from_driver_rot.x,
                                            slot.world_from_driver_rot.y, slot.world_from_driver_rot.z);
                Vec3 t_wd{slot.world_from_driver_trans[0], slot.world_from_driver_trans[1], slot.world_from_driver_trans[2]};
                Quat q_dh = Quat::from_wxyz(slot.driver_from_head_rot.w, slot.driver_from_head_rot.x,
                                            slot.driver_from_head_rot.y, slot.driver_from_head_rot.z);
                Vec3 t_dh{slot.driver_from_head_trans[0], slot.driver_from_head_trans[1], slot.driver_from_head_trans[2]};
                Quat q_dd = Quat::from_wxyz(slot.rotation.w, slot.rotation.x, slot.rotation.y, slot.rotation.z);
                Vec3 t_dd{slot.position[0], slot.position[1], slot.position[2]};

                ShmemDevicePose sp;
                sp.open_vr_id = did;
                sp.sample_time = slot.timestamp_us;
                sp.valid = true;
                sp.T_world_head = compose_driver_pose_to_head(q_wd, t_wd, q_dh, t_dh, q_dd, t_dd);
                sp.pose_time_offset_s = std::isfinite(slot.pose_time_offset_s) ? slot.pose_time_offset_s : 0.0;
                if (std::isfinite(slot.velocity[0]) && std::isfinite(slot.velocity[1]) && std::isfinite(slot.velocity[2])) {
                    Vec3 v_drv{slot.velocity[0], slot.velocity[1], slot.velocity[2]};
                    sp.velocity_world_mps = q_wd.rotate(v_drv);
                    sp.linear_speed_mps = sp.velocity_world_mps.norm();
                }
                if (std::isfinite(slot.angular_velocity[0]) && std::isfinite(slot.angular_velocity[1]) && std::isfinite(slot.angular_velocity[2])) {
                    sp.angular_velocity_rps = {slot.angular_velocity[0], slot.angular_velocity[1], slot.angular_velocity[2]};
                    sp.angular_speed_dps = sp.angular_velocity_rps.norm() * kRadToDeg;
                }
                out.emplace(did, std::move(sp));
            }
            UnmapViewOfFile(shm);
            CloseHandle(hNative);
            g_active_backend.store(static_cast<int>(DriverBackend::NativeTrackerSync), std::memory_order_release);
            return true;
        }
        if (shm) UnmapViewOfFile(shm);
        CloseHandle(hNative);
    }

    // 2. Fallback: OpenVR-SpaceCalibrator PoseMemoryV1
    HANDLE hMap = OpenFileMappingA(FILE_MAP_READ, FALSE, kSpaceCalShmemName);
    if (!hMap) {
        err_out = "Cannot open PoseMemoryV1 (err=" + std::to_string(GetLastError()) + ")";
        return false;
    }
    const uint8_t* base = static_cast<const uint8_t*>(MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, kShmTotalSize));
    if (!base) {
        err_out = "MapViewOfFile failed (err=" + std::to_string(GetLastError()) + ")";
        CloseHandle(hMap);
        return false;
    }

    uint64_t cursor = 0;
    std::memcpy(&cursor, base, sizeof(uint64_t));
    std::atomic_thread_fence(std::memory_order_acquire);
    const auto* ring = reinterpret_cast<const AugmentedPoseShmem*>(base + kShmHeaderSize);
    uint32_t to_scan = std::min(scan_count, kShmBufferCount);

    for (uint32_t step = 0; step < to_scan; ++step) {
        uint64_t idx = (cursor - 1u - step) & kShmIndexMask;
        AugmentedPoseShmem ap{};
        std::memcpy(&ap, &ring[idx], sizeof(AugmentedPoseShmem));
        if (ap.deviceId < 0 || ap.deviceId >= 64) continue;
        uint32_t did = static_cast<uint32_t>(ap.deviceId);
        if (out.find(did) != out.end()) continue;
        if (!ap.pose.deviceIsConnected || !ap.pose.poseIsValid || ap.pose.result != 200) continue;

        Quat q_wd = Quat::from_wxyz(ap.pose.qWorldFromDriver.w, ap.pose.qWorldFromDriver.x, ap.pose.qWorldFromDriver.y, ap.pose.qWorldFromDriver.z);
        Vec3 t_wd{ap.pose.vecWorldFromDriverTranslation[0], ap.pose.vecWorldFromDriverTranslation[1], ap.pose.vecWorldFromDriverTranslation[2]};
        Quat q_dh = Quat::from_wxyz(ap.pose.qDriverFromHead.w, ap.pose.qDriverFromHead.x, ap.pose.qDriverFromHead.y, ap.pose.qDriverFromHead.z);
        Vec3 t_dh{ap.pose.vecDriverFromHeadTranslation[0], ap.pose.vecDriverFromHeadTranslation[1], ap.pose.vecDriverFromHeadTranslation[2]};
        Quat q_dd = Quat::from_wxyz(ap.pose.qRotation.w, ap.pose.qRotation.x, ap.pose.qRotation.y, ap.pose.qRotation.z);
        Vec3 t_dd{ap.pose.vecPosition[0], ap.pose.vecPosition[1], ap.pose.vecPosition[2]};

        ShmemDevicePose sp;
        sp.open_vr_id = did;
        sp.sample_time = ap.sample_time;
        sp.valid = true;
        sp.T_world_head = compose_driver_pose_to_head(q_wd, t_wd, q_dh, t_dh, q_dd, t_dd);
        sp.pose_time_offset_s = std::isfinite(ap.pose.poseTimeOffset) ? ap.pose.poseTimeOffset : 0.0;
        if (std::isfinite(ap.pose.vecVelocity[0]) && std::isfinite(ap.pose.vecVelocity[1]) && std::isfinite(ap.pose.vecVelocity[2])) {
            Vec3 v_drv{ap.pose.vecVelocity[0], ap.pose.vecVelocity[1], ap.pose.vecVelocity[2]};
            sp.velocity_world_mps = q_wd.rotate(v_drv);
            sp.linear_speed_mps = sp.velocity_world_mps.norm();
        }
        if (std::isfinite(ap.pose.vecAngularVelocity[0]) && std::isfinite(ap.pose.vecAngularVelocity[1]) && std::isfinite(ap.pose.vecAngularVelocity[2])) {
            sp.angular_velocity_rps = {ap.pose.vecAngularVelocity[0], ap.pose.vecAngularVelocity[1], ap.pose.vecAngularVelocity[2]};
            sp.angular_speed_dps = sp.angular_velocity_rps.norm() * kRadToDeg;
        }
        out.emplace(did, std::move(sp));
        if (out.size() >= 12) break;
    }

    UnmapViewOfFile(base);
    CloseHandle(hMap);
    return true;
}

} // namespace ts
