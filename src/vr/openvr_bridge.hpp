#pragma once
// Dynamic OpenVR C API (FnTable) bridge — compiler-independent ABI on Windows x64.
// Supports device enumeration, Standing/Raw poses, DX11 Dashboard Overlay submission,
// mouse/laser event polling, and SteamVR manifest install/uninstall.

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "core/math_types.hpp"

struct ID3D11Texture2D;

namespace ts {

struct VrDeviceInfo {
    uint32_t open_vr_id = 0;
    std::string device_class;    // "HMD" | "GenericTracker" | "Controller" | "Other"
    std::string role_hint;       // "hmd" | "vut_tracker" | "controller_left" | "controller_right" | "tracker" | "other"
    std::string serial_number;
    std::string tracking_system;
    std::string model_number;
    bool connected = false;
    bool pose_valid = false;
    float battery_percent = -1.0f; // <0 if unavailable
    RigidTransform raw_pose;
    RigidTransform standing_pose;
};

struct OverlayMouseEvent {
    enum class Type { None, Move, Down, Up, Quit };
    Type type = Type::None;
    float x = 0.0f;
    float y = 0.0f;
    int button = 0;
};

class OpenVRBridge {
public:
    OpenVRBridge() = default;
    ~OpenVRBridge();

    OpenVRBridge(const OpenVRBridge&) = delete;
    OpenVRBridge& operator=(const OpenVRBridge&) = delete;

    bool init(bool overlay_mode, std::string& err_out);
    void shutdown();
    bool is_initialized() const { return initialized_; }

    // Enumerate all connected tracked devices with both Standing and Raw poses.
    bool poll_devices(std::vector<VrDeviceInfo>& out, std::string& err_out);

    // Dashboard overlay helpers (requires init(overlay_mode=true)).
    bool create_dashboard_overlay(
        const std::string& key,
        const std::string& friendly_name,
        const std::string& icon_png_path,
        float width_m,
        float mouse_w,
        float mouse_h,
        std::string& err_out
    );
    void destroy_dashboard_overlay();
    bool is_overlay_visible() const;
    bool set_overlay_dx11_texture(ID3D11Texture2D* tex);
    bool poll_events(std::vector<OverlayMouseEvent>& events_out, float overlay_h);

    // Register / remove SteamVR manifest without restarting vrserver.
    static bool install_manifest(const std::string& manifest_path, const std::string& app_key, bool autolaunch, std::string& msg_out);
    static bool uninstall_manifest(const std::string& manifest_path, std::string& msg_out);
    static bool is_manifest_installed(const std::string& app_key);

private:
    bool load_dll(std::string& err_out);
    std::string get_string_prop(uint32_t dev_id, int prop);
    float get_float_prop(uint32_t dev_id, int prop, bool& ok);

    void* dll_ = nullptr;
    void* fn_system_ = nullptr;
    void* fn_overlay_ = nullptr;
    void* fn_apps_ = nullptr;
    uint64_t overlay_main_ = 0;
    uint64_t overlay_thumb_ = 0;
    bool initialized_ = false;
    bool is_overlay_ = false;
    mutable std::mutex vr_mtx_;
};

} // namespace ts
