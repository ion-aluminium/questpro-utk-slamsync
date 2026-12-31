#pragma once
// SpaceCalibrator v1.5.1 (Protocol v4) Named Pipe IPC, PoseMemoryV1 shared memory,
// DriverFromHead composition, guardrails, backup/rollback, and zero-subprocess GUI check.
// Exact struct layouts verified against driver_01spacecalibrator.dll v1.5.1 PE disassembly.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "core/math_types.hpp"
#include "driver/driver_protocol.hpp"

namespace ts {

inline constexpr uint32_t kSpaceCalProtocolVersion = 4;
inline constexpr const char* kSpaceCalPipeName = R"(\\.\pipe\OpenVRSpaceCalibratorDriver)";
inline constexpr const char* kSpaceCalShmemName = "OpenVRSpaceCalibratorPoseMemoryV1";
inline constexpr uint32_t kShmBufferCount = 65536u;
inline constexpr uint32_t kShmIndexMask = kShmBufferCount - 1u;

struct SpaceCalVec3d {
    double v[3];
};

struct SpaceCalQuatWxyz {
    double w;
    double x;
    double y;
    double z;
};

struct alignas(8) SpaceCalSetDeviceTransform {
    uint32_t openVRID;         // +0x00
    uint8_t enabled;           // +0x04
    uint8_t updateTranslation; // +0x05
    uint8_t updateRotation;    // +0x06
    uint8_t updateScale;       // +0x07
    SpaceCalVec3d translation; // +0x08 (24 B)
    SpaceCalQuatWxyz rotation; // +0x20 (32 B) — wxyz scalar-first!
    double scale;              // +0x40 (8 B)
    uint8_t lerp;              // +0x48
    uint8_t quash;             // +0x49
    uint8_t pad[6];            // +0x4a..+0x4f
};
static_assert(sizeof(SpaceCalSetDeviceTransform) == 80, "SetDeviceTransform must be 80 B");

struct alignas(8) SpaceCalRequest {
    int32_t type;              // +0x00: 1=Handshake, 2=SetDeviceTransform
    uint8_t pad[4];            // +0x04..+0x07
    union {
        SpaceCalSetDeviceTransform setDeviceTransform; // +0x08 (80 B)
        uint8_t raw[80];
    };
};
static_assert(sizeof(SpaceCalRequest) == 88, "SpaceCalRequest must be 88 B");

struct SpaceCalResponse {
    int32_t type;      // +0x00: 1=Handshake, 2=Success
    uint32_t version;  // +0x04: 4
};
static_assert(sizeof(SpaceCalResponse) == 8, "SpaceCalResponse must be 8 B");

struct alignas(8) DriverPoseShmem {
    double poseTimeOffset;                   // +0x00
    SpaceCalQuatWxyz qWorldFromDriver;       // +0x08
    double vecWorldFromDriverTranslation[3]; // +0x28
    SpaceCalQuatWxyz qDriverFromHead;        // +0x40
    double vecDriverFromHeadTranslation[3];  // +0x60
    double vecPosition[3];                   // +0x78
    double vecVelocity[3];                   // +0x90
    double vecAcceleration[3];               // +0xA8
    SpaceCalQuatWxyz qRotation;              // +0xC0
    double vecAngularVelocity[3];            // +0xE0
    double vecAngularAcceleration[3];        // +0xF8
    int32_t result;                          // +0x110
    uint8_t poseIsValid;                     // +0x114
    uint8_t willDriftInYaw;                  // +0x115
    uint8_t shouldApplyHeadModel;            // +0x116
    uint8_t deviceIsConnected;               // +0x117
};
static_assert(sizeof(DriverPoseShmem) == 280, "DriverPoseShmem must be 280 B");

struct alignas(8) AugmentedPoseShmem {
    int64_t sample_time;  // +0x00
    int32_t deviceId;     // +0x08
    uint8_t pad[4];       // +0x0c..+0x0f
    DriverPoseShmem pose; // +0x10 (280 B)
};
static_assert(sizeof(AugmentedPoseShmem) == 296, "AugmentedPoseShmem must be 296 B");

inline constexpr size_t kShmHeaderSize = 8;
inline constexpr size_t kShmTotalSize = kShmHeaderSize + static_cast<size_t>(kShmBufferCount) * sizeof(AugmentedPoseShmem);
static_assert(kShmTotalSize == 19398664u, "PoseMemoryV1 total size must be 0x1280008");

struct ShmemDevicePose {
    uint32_t open_vr_id = 0;
    int64_t sample_time = 0;
    bool valid = false;
    RigidTransform T_world_head;
    double pose_time_offset_s = 0.0;
    Vec3 velocity_world_mps{};
    Vec3 angular_velocity_rps{};
    double linear_speed_mps = 0.0;
    double angular_speed_dps = 0.0;
};

struct GuardrailConfig {
    double max_tilt_deg = 8.0;
    double max_translation_m = 5.0;
    double min_scale = 0.99;
    double max_scale = 1.01;
    bool allow_scale = false;
};

struct GuardrailReport {
    bool ok = false;
    std::vector<std::string> reasons;
    double tilt_deg = 0.0;
    double translation_norm_m = 0.0;
};

GuardrailReport validate_transform(const RigidTransform& tf, const GuardrailConfig& cfg = {}, double scale = 1.0);

// Fast native Win32 CreateToolhelp32Snapshot check with 3s TTL cache (zero subprocesses).
bool is_spacecal_gui_running(bool bypass_cache = false);

enum class DriverBackend {
    None = 0,
    NativeTrackerSync = 1,
    SpaceCalibrator = 2,
};

// Returns which driver backend responded to the most recent handshake/read.
DriverBackend active_driver_backend();
const char* driver_backend_label(DriverBackend b);

// Handshake with our native VUT-pure driver_trackersync.dll (\\.\pipe\TrackerSyncDriver).
bool native_driver_handshake(uint32_t& version_out, std::string& err_out);

// Register / unregister our native SteamVR driver directory via SteamVR vrpathreg.
bool register_native_driver(const std::string& driver_dir, std::string& msg_out);
bool unregister_native_driver(const std::string& driver_dir, std::string& msg_out);

// Handshake with active driver backend (prefers native driver_trackersync, falls back to SpaceCalibrator v4).
bool spacecal_handshake(uint32_t& version_out, std::string& err_out);

// Pack SetDeviceTransform request bytes (explicit wxyz wire quaternion).
std::vector<uint8_t> pack_set_device_transform_request(
    uint32_t open_vr_id,
    const RigidTransform& tf,
    bool enabled = true,
    double scale = 1.0,
    bool update_scale = false
);

// Apply transform to specified OpenVR device IDs via Named Pipe v4 (backs up previous snapshot first).
// Aborts immediately without applying if a non-empty backup_path cannot be persisted.
bool spacecal_apply_transforms(
    const std::vector<uint32_t>& device_ids,
    const RigidTransform& tf,
    const std::string& backup_path,
    bool dry_run,
    std::string& msg_out,
    const GuardrailConfig& cfg = {},
    bool enabled = true,
    const RigidTransform* previous_tf = nullptr,
    bool previous_enabled = true
);

// Roll back previously saved calibration snapshot (dry_run=true validates & previews only).
bool spacecal_rollback(const std::string& backup_path, bool dry_run, std::string& msg_out);

// Pure helper reading rollback target from backup JSON (returns false if invalid/missing devices).
bool parse_rollback_snapshot(
    const std::string& backup_path,
    std::vector<uint32_t>& device_ids_out,
    RigidTransform& target_tf_out,
    bool& target_enabled_out,
    std::string& err_out
);

// Read latest valid poses from OpenVRSpaceCalibratorPoseMemoryV1 (composes DriverFromHead!).
bool spacecal_read_shmem_poses(std::map<uint32_t, ShmemDevicePose>& out, std::string& err_out, uint32_t scan_count = 4096);

// Pure helper composing T_world_driver * T_driver_device * T_device_head (verified 0.05 mm vs OpenVR).
RigidTransform compose_driver_pose_to_head(
    const Quat& q_world_drv, const Vec3& t_world_drv,
    const Quat& q_drv_head,  const Vec3& t_drv_head,
    const Quat& q_drv_dev,   const Vec3& t_drv_dev
);

} // namespace ts
