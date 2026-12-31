#include "vr/openvr_bridge.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#define bool ov_c_bool
#include "openvr_capi.h"
#undef bool
#pragma GCC diagnostic pop

namespace ts {
namespace {

using FnVRInitInternal2 = intptr_t (*)(EVRInitError*, EVRApplicationType, const char*);
using FnVRShutdownInternal = void (*)();
using FnVRGetGenericInterface = intptr_t (*)(const char*, EVRInitError*);

FnVRInitInternal2 g_init2 = nullptr;
FnVRShutdownInternal g_shutdown = nullptr;
FnVRGetGenericInterface g_get_iface = nullptr;

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

RigidTransform hmd_mat34_to_tf(const HmdMatrix34_t& m, const char* dst, const char* src) {
    Mat3 R;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            R(r, c) = static_cast<double>(m.m[r][c]);
    Vec3 t{static_cast<double>(m.m[0][3]), static_cast<double>(m.m[1][3]), static_cast<double>(m.m[2][3])};
    return RigidTransform::from_Rt(dst, src, R, t);
}

std::string infer_role(const std::string& cls, const std::string& sys_name, const std::string& sn) {
    std::string cl = to_lower(cls);
    std::string sl = to_lower(sys_name);
    std::string snl = to_lower(sn);
    if (cl == "hmd") return "hmd";
    if (cl == "controller") {
        if (snl.find("left") != std::string::npos) return "controller_left";
        if (snl.find("right") != std::string::npos) return "controller_right";
        return "controller";
    }
    if (cl == "generictracker") {
        if (sl.find("vive_ultimate_tracker") != std::string::npos || sl.find("vut") != std::string::npos) {
            return "vut_tracker";
        }
        return "tracker";
    }
    return "other";
}

std::string find_openvr_dll_path() {
    namespace fs = std::filesystem;
    char exe_buf[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exe_buf, MAX_PATH);
    fs::path exe_dir = fs::path(exe_buf).parent_path();
    std::vector<fs::path> cands = {
        exe_dir / "openvr_api.dll",
        exe_dir / ".." / "third_party" / "openvr" / "openvr_api.dll",
        fs::path("third_party/openvr/openvr_api.dll"),
        fs::path("openvr_api.dll"),
    };
    for (const auto& c : cands) {
        std::error_code ec;
        if (fs::is_regular_file(c, ec)) return c.string();
    }
    return "openvr_api.dll";
}

} // namespace

OpenVRBridge::~OpenVRBridge() {
    shutdown();
}

bool OpenVRBridge::load_dll(std::string& err_out) {
    if (dll_) return true;
    std::string path = find_openvr_dll_path();
    HMODULE mod = LoadLibraryA(path.c_str());
    if (!mod) {
        err_out = "Cannot load openvr_api.dll (" + path + ", err=" + std::to_string(GetLastError()) + ")";
        return false;
    }
    g_init2 = reinterpret_cast<FnVRInitInternal2>(GetProcAddress(mod, "VR_InitInternal2"));
    g_shutdown = reinterpret_cast<FnVRShutdownInternal>(GetProcAddress(mod, "VR_ShutdownInternal"));
    g_get_iface = reinterpret_cast<FnVRGetGenericInterface>(GetProcAddress(mod, "VR_GetGenericInterface"));
    if (!g_init2 || !g_shutdown || !g_get_iface) {
        FreeLibrary(mod);
        err_out = "openvr_api.dll missing expected exports";
        return false;
    }
    dll_ = mod;
    return true;
}

bool OpenVRBridge::init(bool overlay_mode, std::string& err_out) {
    std::lock_guard<std::mutex> lock(vr_mtx_);
    if (initialized_) return true;
    if (!load_dll(err_out)) return false;

    EVRInitError init_err = EVRInitError_VRInitError_None;
    EVRApplicationType app_type = overlay_mode
        ? EVRApplicationType_VRApplication_Overlay
        : EVRApplicationType_VRApplication_Utility;
    g_init2(&init_err, app_type, nullptr);
    if (init_err != EVRInitError_VRInitError_None) {
        err_out = "SteamVR init error " + std::to_string(static_cast<int>(init_err)) + " (is SteamVR running?)";
        return false;
    }

    EVRInitError iface_err = EVRInitError_VRInitError_None;
    std::string sys_ver = std::string("FnTable:") + IVRSystem_Version;
    fn_system_ = reinterpret_cast<void*>(g_get_iface(sys_ver.c_str(), &iface_err));
    if (!fn_system_ || iface_err != EVRInitError_VRInitError_None) {
        g_shutdown();
        err_out = "Failed to bind " + sys_ver;
        return false;
    }

    if (overlay_mode) {
        std::string ov_ver = std::string("FnTable:") + IVROverlay_Version;
        fn_overlay_ = reinterpret_cast<void*>(g_get_iface(ov_ver.c_str(), &iface_err));
        if (!fn_overlay_ || iface_err != EVRInitError_VRInitError_None) {
            g_shutdown();
            fn_system_ = nullptr;
            err_out = "Failed to bind " + ov_ver;
            return false;
        }
    }

    std::string apps_ver = std::string("FnTable:") + IVRApplications_Version;
    fn_apps_ = reinterpret_cast<void*>(g_get_iface(apps_ver.c_str(), &iface_err));

    initialized_ = true;
    is_overlay_ = overlay_mode;
    return true;
}

void OpenVRBridge::shutdown() {
    std::lock_guard<std::mutex> lock(vr_mtx_);
    if (fn_overlay_ && overlay_main_ != 0) {
        auto* ov = reinterpret_cast<VR_IVROverlay_FnTable*>(fn_overlay_);
        ov->DestroyOverlay(overlay_main_);
    }
    overlay_main_ = 0;
    overlay_thumb_ = 0;
    if (initialized_ && g_shutdown) {
        g_shutdown();
    }
    initialized_ = false;
    is_overlay_ = false;
    fn_system_ = nullptr;
    fn_overlay_ = nullptr;
    fn_apps_ = nullptr;
}

std::string OpenVRBridge::get_string_prop(uint32_t dev_id, int prop) {
    if (!fn_system_) return "";
    auto* sys = reinterpret_cast<VR_IVRSystem_FnTable*>(fn_system_);
    char buf[256]{};
    ETrackedPropertyError perr = ETrackedPropertyError_TrackedProp_Success;
    sys->GetStringTrackedDeviceProperty(dev_id, static_cast<ETrackedDeviceProperty>(prop), buf, sizeof(buf), &perr);
    return (perr == ETrackedPropertyError_TrackedProp_Success) ? std::string(buf) : "";
}

float OpenVRBridge::get_float_prop(uint32_t dev_id, int prop, bool& ok) {
    ok = false;
    if (!fn_system_) return 0.0f;
    auto* sys = reinterpret_cast<VR_IVRSystem_FnTable*>(fn_system_);
    ETrackedPropertyError perr = ETrackedPropertyError_TrackedProp_Success;
    float v = sys->GetFloatTrackedDeviceProperty(dev_id, static_cast<ETrackedDeviceProperty>(prop), &perr);
    ok = (perr == ETrackedPropertyError_TrackedProp_Success);
    return v;
}

bool OpenVRBridge::poll_devices(std::vector<VrDeviceInfo>& out, std::string& err_out) {
    std::lock_guard<std::mutex> lock(vr_mtx_);
    out.clear();
    if (!initialized_ || !fn_system_) {
        err_out = "SteamVR not initialized";
        return false;
    }
    auto* sys = reinterpret_cast<VR_IVRSystem_FnTable*>(fn_system_);
    TrackedDevicePose_t standing[k_unMaxTrackedDeviceCount]{};
    TrackedDevicePose_t raw[k_unMaxTrackedDeviceCount]{};
    sys->GetDeviceToAbsoluteTrackingPose(ETrackingUniverseOrigin_TrackingUniverseStanding, 0.0f, standing, k_unMaxTrackedDeviceCount);
    sys->GetDeviceToAbsoluteTrackingPose(ETrackingUniverseOrigin_TrackingUniverseRawAndUncalibrated, 0.0f, raw, k_unMaxTrackedDeviceCount);

    for (uint32_t id = 0; id < k_unMaxTrackedDeviceCount; ++id) {
        if (!sys->IsTrackedDeviceConnected(id)) continue;
        ETrackedDeviceClass dcls = sys->GetTrackedDeviceClass(id);
        std::string cls_name = "Other";
        if (dcls == ETrackedDeviceClass_TrackedDeviceClass_HMD) cls_name = "HMD";
        else if (dcls == ETrackedDeviceClass_TrackedDeviceClass_Controller) cls_name = "Controller";
        else if (dcls == ETrackedDeviceClass_TrackedDeviceClass_GenericTracker) cls_name = "GenericTracker";
        else if (dcls == ETrackedDeviceClass_TrackedDeviceClass_TrackingReference) cls_name = "TrackingReference";

        VrDeviceInfo info;
        info.open_vr_id = id;
        info.device_class = cls_name;
        info.tracking_system = get_string_prop(id, ETrackedDeviceProperty_Prop_TrackingSystemName_String);
        info.model_number = get_string_prop(id, ETrackedDeviceProperty_Prop_ModelNumber_String);
        info.serial_number = get_string_prop(id, ETrackedDeviceProperty_Prop_SerialNumber_String);
        info.role_hint = infer_role(cls_name, info.tracking_system, info.serial_number);
        info.connected = true;

        bool bat_ok = false;
        float bat = get_float_prop(id, ETrackedDeviceProperty_Prop_DeviceBatteryPercentage_Float, bat_ok);
        if (bat_ok && bat >= 0.0f && bat <= 1.0f) info.battery_percent = bat * 100.0f;

        if (raw[id].bPoseIsValid && raw[id].bDeviceIsConnected) {
            info.pose_valid = true;
            info.raw_pose = hmd_mat34_to_tf(raw[id].mDeviceToAbsoluteTracking, "Qraw", "DEV");
        }
        if (standing[id].bPoseIsValid && standing[id].bDeviceIsConnected) {
            info.standing_pose = hmd_mat34_to_tf(standing[id].mDeviceToAbsoluteTracking, "Qstand", "DEV");
        }
        out.push_back(std::move(info));
    }
    return true;
}

bool OpenVRBridge::create_dashboard_overlay(
    const std::string& key,
    const std::string& friendly_name,
    const std::string& icon_png_path,
    float width_m,
    float mouse_w,
    float mouse_h,
    std::string& err_out
) {
    if (!fn_overlay_) {
        err_out = "VROverlay interface not available";
        return false;
    }
    auto* ov = reinterpret_cast<VR_IVROverlay_FnTable*>(fn_overlay_);
    std::string k = key, fn = friendly_name;
    EVROverlayError oerr = ov->CreateDashboardOverlay(k.data(), fn.data(), &overlay_main_, &overlay_thumb_);
    if (oerr != EVROverlayError_VROverlayError_None) {
        err_out = "CreateDashboardOverlay failed (err=" + std::to_string(static_cast<int>(oerr)) + ")";
        return false;
    }
    if (!icon_png_path.empty() && std::filesystem::exists(icon_png_path)) {
        std::string abs_icon = std::filesystem::absolute(icon_png_path).string();
        ov->SetOverlayFromFile(overlay_thumb_, abs_icon.data());
    }
    ov->SetOverlayWidthInMeters(overlay_main_, width_m);
    ov->SetOverlayInputMethod(overlay_main_, VROverlayInputMethod_Mouse);
    HmdVector2_t ms{};
    ms.v[0] = mouse_w;
    ms.v[1] = mouse_h;
    ov->SetOverlayMouseScale(overlay_main_, &ms);
    return true;
}

void OpenVRBridge::destroy_dashboard_overlay() {
    if (fn_overlay_ && overlay_main_ != 0) {
        auto* ov = reinterpret_cast<VR_IVROverlay_FnTable*>(fn_overlay_);
        ov->DestroyOverlay(overlay_main_);
    }
    overlay_main_ = 0;
    overlay_thumb_ = 0;
}

bool OpenVRBridge::is_overlay_visible() const {
    std::lock_guard<std::mutex> lock(vr_mtx_);
    if (!fn_overlay_ || overlay_main_ == 0) return false;
    auto* ov = reinterpret_cast<VR_IVROverlay_FnTable*>(fn_overlay_);
    return ov->IsOverlayVisible(overlay_main_);
}

bool OpenVRBridge::set_overlay_dx11_texture(ID3D11Texture2D* tex) {
    std::lock_guard<std::mutex> lock(vr_mtx_);
    if (!fn_overlay_ || overlay_main_ == 0 || !tex) return false;
    auto* ov = reinterpret_cast<VR_IVROverlay_FnTable*>(fn_overlay_);
    Texture_t t{};
    t.handle = reinterpret_cast<void*>(tex);
    t.eType = ETextureType_TextureType_DirectX;
    t.eColorSpace = EColorSpace_ColorSpace_Auto;
    return ov->SetOverlayTexture(overlay_main_, &t) == EVROverlayError_VROverlayError_None;
}

bool OpenVRBridge::poll_events(std::vector<OverlayMouseEvent>& events_out, float overlay_h) {
    std::lock_guard<std::mutex> lock(vr_mtx_);
    events_out.clear();
    if (!fn_system_ || !fn_overlay_ || overlay_main_ == 0) return false;
    auto* sys = reinterpret_cast<VR_IVRSystem_FnTable*>(fn_system_);
    auto* ov = reinterpret_cast<VR_IVROverlay_FnTable*>(fn_overlay_);

    VREvent_t ev{};
    while (sys->PollNextEvent(&ev, sizeof(ev))) {
        if (ev.eventType == EVREventType_VREvent_Quit) {
            sys->AcknowledgeQuit_Exiting();
            events_out.push_back({OverlayMouseEvent::Type::Quit, 0, 0, 0});
            return true;
        }
    }
    while (ov->PollNextOverlayEvent(overlay_main_, &ev, sizeof(ev))) {
        OverlayMouseEvent me;
        me.x = ev.data.mouse.x;
        me.y = overlay_h - ev.data.mouse.y;
        me.button = static_cast<int>(ev.data.mouse.button);
        if (ev.eventType == EVREventType_VREvent_MouseMove) {
            me.type = OverlayMouseEvent::Type::Move;
            events_out.push_back(me);
        } else if (ev.eventType == EVREventType_VREvent_MouseButtonDown) {
            me.type = OverlayMouseEvent::Type::Down;
            events_out.push_back(me);
        } else if (ev.eventType == EVREventType_VREvent_MouseButtonUp) {
            me.type = OverlayMouseEvent::Type::Up;
            events_out.push_back(me);
        }
    }
    return true;
}

bool OpenVRBridge::install_manifest(const std::string& manifest_path, const std::string& app_key, bool autolaunch, std::string& msg_out) {
    OpenVRBridge vr;
    if (!vr.init(false, msg_out)) return false;
    if (!vr.fn_apps_) {
        msg_out = "IVRApplications unavailable";
        return false;
    }
    std::string abs_mp = std::filesystem::absolute(manifest_path).string();
    auto* apps = reinterpret_cast<VR_IVRApplications_FnTable*>(vr.fn_apps_);
    EVRApplicationError err = apps->AddApplicationManifest(abs_mp.data(), false);
    if (err != EVRApplicationError_VRApplicationError_None) {
        msg_out = "AddApplicationManifest failed (err=" + std::to_string(static_cast<int>(err)) + ")";
        return false;
    }
    std::string k = app_key;
    apps->SetApplicationAutoLaunch(k.data(), autolaunch);
    bool inst = apps->IsApplicationInstalled(k.data());
    msg_out = "Manifest registered: " + abs_mp + " (installed=" + (inst ? "true" : "false") + ")";
    return inst;
}

bool OpenVRBridge::uninstall_manifest(const std::string& manifest_path, std::string& msg_out) {
    OpenVRBridge vr;
    if (!vr.init(false, msg_out)) return false;
    if (!vr.fn_apps_) {
        msg_out = "IVRApplications unavailable";
        return false;
    }
    std::string abs_mp = std::filesystem::absolute(manifest_path).string();
    auto* apps = reinterpret_cast<VR_IVRApplications_FnTable*>(vr.fn_apps_);
    EVRApplicationError err = apps->RemoveApplicationManifest(abs_mp.data());
    msg_out = (err == EVRApplicationError_VRApplicationError_None)
        ? ("Manifest removed: " + abs_mp)
        : ("RemoveApplicationManifest returned " + std::to_string(static_cast<int>(err)));
    return err == EVRApplicationError_VRApplicationError_None;
}

bool OpenVRBridge::is_manifest_installed(const std::string& app_key) {
    std::string err;
    OpenVRBridge vr;
    if (!vr.init(false, err) || !vr.fn_apps_) return false;
    std::string k = app_key;
    auto* apps = reinterpret_cast<VR_IVRApplications_FnTable*>(vr.fn_apps_);
    return apps->IsApplicationInstalled(k.data());
}

} // namespace ts
