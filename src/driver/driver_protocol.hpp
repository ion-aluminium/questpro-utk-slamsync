#pragma once
// Binary IPC and lock-free shared-memory protocol for driver_trackersync.dll.
// Designed specifically for VIVE Ultimate Tracker (VUT) + SLAM HMD setups:
// - Zero Lighthouse base-station state or head-tracker override overhead
// - Explicit wxyz wire quaternion order matching OpenVR vr::HmdQuaternion_t
// - Lock-free per-device seqlock snapshot (~24 KB total) for pre-transform raw poses

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ts::drv {

inline constexpr const char* kDriverPipeName = R"(\\.\pipe\TrackerSyncDriver)";
inline constexpr const char* kDriverShmName = "TrackerSyncRawPoseMemoryV1";
inline constexpr uint32_t kDriverProtocolVersion = 1u;
inline constexpr uint32_t kDriverShmMagic = 0x54535031u; // "TSP1"
inline constexpr uint32_t kMaxTrackedDevices = 64u;

// OpenVR-compatible wxyz quaternion on wire (scalar first!).
struct alignas(8) WireQuatWxyz {
    double w = 1.0;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};
static_assert(sizeof(WireQuatWxyz) == 32, "WireQuatWxyz must be 32 B");

enum class RequestType : uint32_t {
    Invalid = 0,
    Handshake = 1,
    SetDeviceTransform = 2,
    GetDeviceTransform = 3,
    ClearAllTransforms = 4,
    GetStatus = 5,
};

enum class ResponseType : uint32_t {
    Invalid = 0,
    Handshake = 1,
    Success = 2,
    DeviceTransform = 3,
    Status = 4,
    Error = 5,
};

struct alignas(8) SetTransformPayload {
    uint32_t open_vr_id = 0;         // +0x00
    uint8_t enabled = 0;             // +0x04
    uint8_t enable_smoothing = 0;    // +0x05
    uint8_t pad0[2] = {};            // +0x06
    double translation_m[3] = {};    // +0x08 (24 B)
    WireQuatWxyz rotation_wxyz{};    // +0x20 (32 B)
    double scale = 1.0;              // +0x40 (8 B)
    double one_euro_min_cutoff = 6.0;// +0x48 (8 B, Hz)
    double one_euro_beta = 0.6;      // +0x50 (8 B)
};
static_assert(sizeof(SetTransformPayload) == 88, "SetTransformPayload must be 88 B");

struct alignas(8) GetTransformPayload {
    uint32_t open_vr_id = 0;
    uint32_t pad0 = 0;
};
static_assert(sizeof(GetTransformPayload) == 8, "GetTransformPayload must be 8 B");

struct alignas(8) DriverRequest {
    uint32_t type = static_cast<uint32_t>(RequestType::Invalid); // +0x00
    uint32_t version = kDriverProtocolVersion;                   // +0x04
    union {
        SetTransformPayload set_transform;
        GetTransformPayload get_transform;
        uint8_t raw[88];
    };

    DriverRequest() { std::memset(raw, 0, sizeof(raw)); }
};
static_assert(sizeof(DriverRequest) == 96, "DriverRequest must be 96 B");

struct alignas(8) DriverStatusPayload {
    uint32_t protocol_version = kDriverProtocolVersion; // +0x00
    uint32_t active_transform_count = 0;                // +0x04
    uint64_t hooked_pose_updates = 0;                   // +0x08
    uint64_t filter_resets = 0;                         // +0x10
    uint64_t active_device_mask = 0;                    // +0x18
    uint64_t uptime_ms = 0;                             // +0x20
};
static_assert(sizeof(DriverStatusPayload) == 40, "DriverStatusPayload must be 40 B");

struct alignas(8) DriverResponse {
    uint32_t type = static_cast<uint32_t>(ResponseType::Invalid); // +0x00
    uint32_t version = kDriverProtocolVersion;                    // +0x04
    union {
        SetTransformPayload transform;
        DriverStatusPayload status;
        uint8_t raw[88];
    };

    DriverResponse() { std::memset(raw, 0, sizeof(raw)); }
};
static_assert(sizeof(DriverResponse) == 96, "DriverResponse must be 96 B");

// Lock-free per-device pre-transform raw pose slot (seqlock: odd = write in progress, even = stable).
struct alignas(8) RawPoseSlot {
    uint64_t seq = 0;                        // +0x00 seqlock counter
    int64_t timestamp_us = 0;                // +0x08 monotonic QPC microseconds
    uint32_t open_vr_id = 0;                 // +0x10
    int32_t tracking_result = 0;             // +0x14 vr::ETrackingResult
    uint8_t pose_is_valid = 0;               // +0x18
    uint8_t device_is_connected = 0;         // +0x19
    uint8_t pad0[6] = {};                    // +0x1a
    double pose_time_offset_s = 0.0;         // +0x20
    WireQuatWxyz world_from_driver_rot{};    // +0x28 (32 B)
    double world_from_driver_trans[3] = {};  // +0x48 (24 B)
    WireQuatWxyz driver_from_head_rot{};     // +0x60 (32 B)
    double driver_from_head_trans[3] = {};   // +0x80 (24 B)
    WireQuatWxyz rotation{};                 // +0x98 (32 B)
    double position[3] = {};                 // +0xb8 (24 B)
    double velocity[3] = {};                 // +0xd0 (24 B)
    double angular_velocity[3] = {};         // +0xe8 (24 B)
};
static_assert(sizeof(RawPoseSlot) == 256, "RawPoseSlot must be 256 B");

struct alignas(8) RawPoseSharedMemory {
    uint32_t magic = kDriverShmMagic;        // +0x00
    uint32_t version = kDriverProtocolVersion;// +0x04
    uint64_t writer_pid = 0;                 // +0x08
    RawPoseSlot slots[kMaxTrackedDevices];   // +0x10 (64 * 256 = 16384 B)
};
static_assert(sizeof(RawPoseSharedMemory) == 16400, "RawPoseSharedMemory must be 16400 B (~16 KB)");

// Cross-platform lock-free seqlock writer/reader helpers (also unit-testable on macOS).
inline void seqlock_write_slot(RawPoseSlot& dst, const RawPoseSlot& src) {
    auto* seq_atomic = reinterpret_cast<std::atomic<uint64_t>*>(&dst.seq);
    uint64_t s = seq_atomic->load(std::memory_order_relaxed);
    seq_atomic->store(s + 1u, std::memory_order_release); // odd = writing
    std::atomic_thread_fence(std::memory_order_release);
    std::memcpy(
        reinterpret_cast<uint8_t*>(&dst) + offsetof(RawPoseSlot, timestamp_us),
        reinterpret_cast<const uint8_t*>(&src) + offsetof(RawPoseSlot, timestamp_us),
        sizeof(RawPoseSlot) - offsetof(RawPoseSlot, timestamp_us)
    );
    std::atomic_thread_fence(std::memory_order_release);
    seq_atomic->store(s + 2u, std::memory_order_release); // even = stable
}

inline bool seqlock_read_slot(const RawPoseSlot& src, RawPoseSlot& out, int max_retries = 8) {
    const auto* seq_atomic = reinterpret_cast<const std::atomic<uint64_t>*>(&src.seq);
    for (int attempt = 0; attempt < max_retries; ++attempt) {
        uint64_t s1 = seq_atomic->load(std::memory_order_acquire);
        if (s1 == 0u || (s1 & 1u) != 0u) continue;
        std::memcpy(&out, &src, sizeof(RawPoseSlot));
        std::atomic_thread_fence(std::memory_order_acquire);
        uint64_t s2 = seq_atomic->load(std::memory_order_acquire);
        if (s1 == s2) {
            out.seq = s1;
            return true;
        }
    }
    return false;
}

} // namespace ts::drv
