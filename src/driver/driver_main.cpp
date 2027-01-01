// Native OpenVR server driver for TrackerSync (driver_trackersync.dll).
// Responsibilities (One Job):
// 1. Hook IVRServerDriverHost::TrackedDevicePoseUpdated via MinHook.
// 2. Publish pre-transform raw poses to lock-free TrackerSyncRawPoseMemoryV1 (~16 KB).
// 3. Apply atomic 4DoF/6DoF transforms + optional tracking-loss-safe One-Euro smoothing.
// 4. Serve Win32 Named Pipe \\.\pipe\TrackerSyncDriver (Protocol v1) with clean shutdown.
//
// Explicit Anti-Jobs: Zero Lighthouse base-station logic, zero head-tracker override, zero UI.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include <MinHook.h>
#include <openvr_driver.h>

#include "core/math_types.hpp"
#include "driver/driver_protocol.hpp"
#include "driver/one_euro_filter.hpp"

namespace ts::drv {
namespace {

inline int64_t qpc_now_us() {
    static LARGE_INTEGER freq = []() {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return (freq.QuadPart > 0) ? ((now.QuadPart * 1000000LL) / freq.QuadPart) : 0LL;
}

inline WireQuatWxyz to_wire_quat(const vr::HmdQuaternion_t& q) {
    return WireQuatWxyz{q.w, q.x, q.y, q.z};
}

inline vr::HmdQuaternion_t quat_mul_wxyz(const vr::HmdQuaternion_t& a, const vr::HmdQuaternion_t& b) {
    return vr::HmdQuaternion_t{
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
    };
}

inline void quat_rotate_vec_wxyz(const vr::HmdQuaternion_t& q, const double v[3], double out[3]) {
    double qx = q.x, qy = q.y, qz = q.z, qw = q.w;
    double tx = 2.0 * (qy * v[2] - qz * v[1]);
    double ty = 2.0 * (qz * v[0] - qx * v[2]);
    double tz = 2.0 * (qx * v[1] - qy * v[0]);
    out[0] = v[0] + qw * tx + (qy * tz - qz * ty);
    out[1] = v[1] + qw * ty + (qz * tx - qx * tz);
    out[2] = v[2] + qw * tz + (qx * ty - qy * tx);
}

struct DeviceTransformSlot {
    std::atomic<uint64_t> seq{0}; // seqlock: odd = writing, even = readable
    bool enabled = false;
    bool enable_smoothing = false;
    double translation_m[3] = {0.0, 0.0, 0.0};
    vr::HmdQuaternion_t rotation_wxyz = {1.0, 0.0, 0.0, 0.0};
    double scale = 1.0;
    OneEuroConfig euro_cfg{};

    void write(const SetTransformPayload& p) {
        uint64_t s = seq.load(std::memory_order_relaxed);
        seq.store(s + 1u, std::memory_order_release);
        std::atomic_thread_fence(std::memory_order_release);
        enabled = (p.enabled != 0);
        enable_smoothing = (p.enable_smoothing != 0);
        translation_m[0] = p.translation_m[0];
        translation_m[1] = p.translation_m[1];
        translation_m[2] = p.translation_m[2];
        double qn = std::sqrt(
            p.rotation_wxyz.w * p.rotation_wxyz.w +
            p.rotation_wxyz.x * p.rotation_wxyz.x +
            p.rotation_wxyz.y * p.rotation_wxyz.y +
            p.rotation_wxyz.z * p.rotation_wxyz.z
        );
        if (qn > 1e-12 && std::isfinite(qn)) {
            rotation_wxyz = {
                p.rotation_wxyz.w / qn,
                p.rotation_wxyz.x / qn,
                p.rotation_wxyz.y / qn,
                p.rotation_wxyz.z / qn,
            };
        } else {
            rotation_wxyz = {1.0, 0.0, 0.0, 0.0};
        }
        scale = (std::isfinite(p.scale) && p.scale > 0.1 && p.scale < 10.0) ? p.scale : 1.0;
        euro_cfg.min_cutoff_hz = std::clamp(p.one_euro_min_cutoff, 0.5, 60.0);
        euro_cfg.beta = std::clamp(p.one_euro_beta, 0.0, 10.0);
        std::atomic_thread_fence(std::memory_order_release);
        seq.store(s + 2u, std::memory_order_release);
    }

    struct Snapshot {
        bool enabled = false;
        bool enable_smoothing = false;
        double translation_m[3] = {0.0, 0.0, 0.0};
        vr::HmdQuaternion_t rotation_wxyz = {1.0, 0.0, 0.0, 0.0};
        double scale = 1.0;
        OneEuroConfig euro_cfg{};
    };

    bool read_snapshot(Snapshot& out) const {
        for (int tries = 0; tries < 8; ++tries) {
            uint64_t s1 = seq.load(std::memory_order_acquire);
            if ((s1 & 1u) != 0u) continue;
            out.enabled = enabled;
            out.enable_smoothing = enable_smoothing;
            out.translation_m[0] = translation_m[0];
            out.translation_m[1] = translation_m[1];
            out.translation_m[2] = translation_m[2];
            out.rotation_wxyz = rotation_wxyz;
            out.scale = scale;
            out.euro_cfg = euro_cfg;
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq.load(std::memory_order_acquire) == s1) return true;
        }
        return false;
    }

    SetTransformPayload to_payload(uint32_t id) const {
        Snapshot s{};
        read_snapshot(s);
        SetTransformPayload p{};
        p.open_vr_id = id;
        p.enabled = s.enabled ? 1 : 0;
        p.enable_smoothing = s.enable_smoothing ? 1 : 0;
        p.translation_m[0] = s.translation_m[0];
        p.translation_m[1] = s.translation_m[1];
        p.translation_m[2] = s.translation_m[2];
        p.rotation_wxyz = to_wire_quat(s.rotation_wxyz);
        p.scale = s.scale;
        p.one_euro_min_cutoff = s.euro_cfg.min_cutoff_hz;
        p.one_euro_beta = s.euro_cfg.beta;
        return p;
    }
};

struct DeviceFilterRuntime {
    std::mutex mtx;
    OneEuroPoseFilter filter;
    int64_t last_us = 0;
};

using FnPoseUpdated = void (*)(void* host, uint32_t which_device, const vr::DriverPose_t& new_pose, uint32_t pose_struct_size);
using FnGetGenericInterface = void* (*)(void* ctx, const char* iface_version, vr::EVRInitError* err);

class TrackerSyncDriverProvider final : public vr::IServerTrackedDeviceProvider {
public:
    vr::EVRInitError Init(vr::IVRDriverContext* pDriverContext) override {
        VR_INIT_SERVER_DRIVER_CONTEXT(pDriverContext);
        shutting_down_.store(false, std::memory_order_release);
        start_time_us_ = qpc_now_us();

        init_shared_memory();
        install_hooks(pDriverContext);
        start_pipe_server();
        return vr::VRInitError_None;
    }

    void Cleanup() override {
        shutting_down_.store(true, std::memory_order_release);
        stop_pipe_server();
        remove_hooks();
        // Wait for any in-flight pose callbacks to exit before unmapping shared memory
        for (int i = 0; i < 200 && active_callbacks_.load(std::memory_order_acquire) > 0; ++i) {
            Sleep(1);
        }
        close_shared_memory();
        VR_CLEANUP_SERVER_DRIVER_CONTEXT();
    }

    const char* const* GetInterfaceVersions() override {
        return vr::k_InterfaceVersions;
    }

    void RunFrame() override {}
    bool ShouldBlockStandbyMode() override { return false; }
    void EnterStandby() override {}
    void LeaveStandby() override {}

    void on_pose_updated(
        FnPoseUpdated orig_fn,
        void* host,
        uint32_t device_id,
        const vr::DriverPose_t& pose_in,
        uint32_t pose_struct_size
    ) {
        if (!orig_fn) return;
        if (shutting_down_.load(std::memory_order_acquire) ||
            pose_struct_size < sizeof(vr::DriverPose_t)) {
            orig_fn(host, device_id, pose_in, pose_struct_size);
            return;
        }
        active_callbacks_.fetch_add(1u, std::memory_order_acq_rel);
        struct CallbackGuard {
            std::atomic<uint32_t>& cnt;
            ~CallbackGuard() { cnt.fetch_sub(1u, std::memory_order_acq_rel); }
        } cb_guard{active_callbacks_};

        if (shutting_down_.load(std::memory_order_acquire)) {
            orig_fn(host, device_id, pose_in, pose_struct_size);
            return;
        }
        hooked_pose_updates_.fetch_add(1u, std::memory_order_relaxed);

        // 1. Always publish pre-transform raw pose before modifying anything
        RawPoseSharedMemory* shm = shm_view_.load(std::memory_order_acquire);
        if (device_id < kMaxTrackedDevices && shm) {
            RawPoseSlot slot{};
            slot.timestamp_us = qpc_now_us();
            slot.open_vr_id = device_id;
            slot.tracking_result = static_cast<int32_t>(pose_in.result);
            slot.pose_is_valid = pose_in.poseIsValid ? 1 : 0;
            slot.device_is_connected = pose_in.deviceIsConnected ? 1 : 0;
            slot.pose_time_offset_s = pose_in.poseTimeOffset;
            slot.world_from_driver_rot = to_wire_quat(pose_in.qWorldFromDriverRotation);
            slot.driver_from_head_rot = to_wire_quat(pose_in.qDriverFromHeadRotation);
            slot.rotation = to_wire_quat(pose_in.qRotation);
            for (int i = 0; i < 3; ++i) {
                slot.world_from_driver_trans[i] = pose_in.vecWorldFromDriverTranslation[i];
                slot.driver_from_head_trans[i] = pose_in.vecDriverFromHeadTranslation[i];
                slot.position[i] = pose_in.vecPosition[i];
                slot.velocity[i] = pose_in.vecVelocity[i];
                slot.angular_velocity[i] = pose_in.vecAngularVelocity[i];
            }
            seqlock_write_slot(shm->slots[device_id], slot);
        }

        // 2. Apply active SE(3) transform + optional tracking-loss-safe One-Euro filter
        if (device_id < kMaxTrackedDevices) {
            DeviceTransformSlot::Snapshot tf{};
            if (transforms_[device_id].read_snapshot(tf) && tf.enabled) {
                vr::DriverPose_t pose = pose_in;

                // Scale local position if requested (unit scale 1.0 for metric VUT)
                if (std::abs(tf.scale - 1.0) > 1e-9) {
                    pose.vecPosition[0] *= tf.scale;
                    pose.vecPosition[1] *= tf.scale;
                    pose.vecPosition[2] *= tf.scale;
                }

                // Active SE(3) left-multiplication on WorldFromDriver
                pose.qWorldFromDriverRotation = quat_mul_wxyz(tf.rotation_wxyz, pose.qWorldFromDriverRotation);
                double rot_t[3]{};
                quat_rotate_vec_wxyz(tf.rotation_wxyz, pose.vecWorldFromDriverTranslation, rot_t);
                pose.vecWorldFromDriverTranslation[0] = rot_t[0] + tf.translation_m[0];
                pose.vecWorldFromDriverTranslation[1] = rot_t[1] + tf.translation_m[1];
                pose.vecWorldFromDriverTranslation[2] = rot_t[2] + tf.translation_m[2];

                // Optional One-Euro smoothing with automatic tracking-loss & relocalization-jump reset
                if (tf.enable_smoothing) {
                    auto& fr = filters_[device_id];
                    std::lock_guard<std::mutex> lock(fr.mtx);
                    if (!pose.poseIsValid || pose.result != vr::TrackingResult_Running_OK) {
                        if (fr.filter.is_primed()) {
                            fr.filter.reset();
                            filter_resets_.fetch_add(1u, std::memory_order_relaxed);
                        }
                        fr.last_us = 0;
                    } else {
                        int64_t now_us = qpc_now_us();
                        double dt_s = (fr.last_us > 0 && now_us > fr.last_us)
                            ? static_cast<double>(now_us - fr.last_us) * 1e-6
                            : (1.0 / 90.0);
                        fr.last_us = now_us;

                        Vec3 p{pose.vecPosition[0], pose.vecPosition[1], pose.vecPosition[2]};
                        Quat q = Quat::from_wxyz(pose.qRotation.w, pose.qRotation.x, pose.qRotation.y, pose.qRotation.z);
                        if (fr.filter.filter(p, q, dt_s, tf.euro_cfg)) {
                            filter_resets_.fetch_add(1u, std::memory_order_relaxed);
                        }
                        pose.vecPosition[0] = p.x;
                        pose.vecPosition[1] = p.y;
                        pose.vecPosition[2] = p.z;
                        pose.qRotation = {q.w, q.x, q.y, q.z};
                    }
                }

                orig_fn(host, device_id, pose, pose_struct_size);
                return;
            }
        }

        orig_fn(host, device_id, pose_in, pose_struct_size);
    }

    void try_hook_host_interface(void* iface_ptr) {
        if (!iface_ptr) return;
        void** vtbl = *reinterpret_cast<void***>(iface_ptr);
        if (!vtbl) return;
        void* target_fn = vtbl[1]; // IVRServerDriverHost::TrackedDevicePoseUpdated is slot 1
        if (!target_fn) return;

        std::lock_guard<std::mutex> lock(hook_mtx_);
        for (const auto& entry : pose_hooks_) {
            if (entry.target == target_fn) return;
        }
        if (pose_hooks_.size() >= kMaxPoseHooks) return;

        size_t slot_idx = pose_hooks_.size();
        void* detour = get_pose_detour(slot_idx);
        if (!detour) return;

        void* orig = nullptr;
        if (MH_CreateHook(target_fn, detour, &orig) == MH_OK && MH_EnableHook(target_fn) == MH_OK) {
            pose_hooks_.push_back(PoseHookEntry{target_fn, reinterpret_cast<FnPoseUpdated>(orig)});
            s_pose_orig_[slot_idx].store(reinterpret_cast<FnPoseUpdated>(orig), std::memory_order_release);
        }
    }

    static FnGetGenericInterface orig_get_interface() {
        return s_orig_get_iface_.load(std::memory_order_acquire);
    }

    static FnPoseUpdated orig_pose_fn(size_t slot_idx) {
        return (slot_idx < kMaxPoseHooks) ? s_pose_orig_[slot_idx].load(std::memory_order_acquire) : nullptr;
    }

private:
    static constexpr size_t kMaxPoseHooks = 4;

    struct PoseHookEntry {
        void* target = nullptr;
        FnPoseUpdated orig = nullptr;
    };

    static void* get_pose_detour(size_t idx);

    void init_shared_memory() {
        shm_handle_ = CreateFileMappingA(
            INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
            static_cast<DWORD>(sizeof(RawPoseSharedMemory)), kDriverShmName
        );
        if (!shm_handle_) return;
        auto* view = static_cast<RawPoseSharedMemory*>(
            MapViewOfFile(shm_handle_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(RawPoseSharedMemory))
        );
        if (view) {
            *view = RawPoseSharedMemory{};
            view->magic = kDriverShmMagic;
            view->version = kDriverProtocolVersion;
            view->writer_pid = static_cast<uint64_t>(GetCurrentProcessId());
            shm_view_.store(view, std::memory_order_release);
        }
    }

    void close_shared_memory() {
        RawPoseSharedMemory* view = shm_view_.exchange(nullptr, std::memory_order_acq_rel);
        if (view) {
            UnmapViewOfFile(view);
        }
        if (shm_handle_) {
            CloseHandle(shm_handle_);
            shm_handle_ = nullptr;
        }
    }

    void install_hooks(vr::IVRDriverContext* ctx) {
        if (MH_Initialize() != MH_OK) return;
        mh_inited_ = true;

        if (ctx) {
            // Hook IVRServerDriverHost::TrackedDevicePoseUpdated directly (avoid hooking shared GetGenericInterface).
            vr::EVRInitError e = vr::VRInitError_None;
            if (void* h6 = ctx->GetGenericInterface("IVRServerDriverHost_006", &e)) {
                try_hook_host_interface(h6);
            }
            if (void* h5 = ctx->GetGenericInterface("IVRServerDriverHost_005", &e)) {
                try_hook_host_interface(h5);
            }
        }
    }

    void remove_hooks() {
        if (mh_inited_) {
            MH_DisableHook(MH_ALL_HOOKS);
            MH_Uninitialize();
            mh_inited_ = false;
        }
        s_orig_get_iface_.store(nullptr, std::memory_order_release);
        for (size_t i = 0; i < kMaxPoseHooks; ++i) s_pose_orig_[i].store(nullptr, std::memory_order_release);
        std::lock_guard<std::mutex> lock(hook_mtx_);
        pose_hooks_.clear();
    }

    DriverResponse handle_request(const DriverRequest& req) {
        DriverResponse resp{};
        resp.version = kDriverProtocolVersion;
        auto rtype = static_cast<RequestType>(req.type);

        if (rtype == RequestType::Handshake) {
            resp.type = static_cast<uint32_t>(ResponseType::Handshake);
            resp.status = build_status();
            return resp;
        }
        if (rtype == RequestType::SetDeviceTransform) {
            uint32_t id = req.set_transform.open_vr_id;
            if (id >= kMaxTrackedDevices) {
                resp.type = static_cast<uint32_t>(ResponseType::Error);
                return resp;
            }
            transforms_[id].write(req.set_transform);
            if (!req.set_transform.enabled || !req.set_transform.enable_smoothing) {
                std::lock_guard<std::mutex> lock(filters_[id].mtx);
                filters_[id].filter.reset();
                filters_[id].last_us = 0;
            }
            resp.type = static_cast<uint32_t>(ResponseType::Success);
            return resp;
        }
        if (rtype == RequestType::GetDeviceTransform) {
            uint32_t id = req.get_transform.open_vr_id;
            if (id >= kMaxTrackedDevices) {
                resp.type = static_cast<uint32_t>(ResponseType::Error);
                return resp;
            }
            resp.type = static_cast<uint32_t>(ResponseType::DeviceTransform);
            resp.transform = transforms_[id].to_payload(id);
            return resp;
        }
        if (rtype == RequestType::ClearAllTransforms) {
            SetTransformPayload clear_p{};
            clear_p.enabled = 0;
            for (uint32_t i = 0; i < kMaxTrackedDevices; ++i) {
                clear_p.open_vr_id = i;
                transforms_[i].write(clear_p);
                std::lock_guard<std::mutex> lock(filters_[i].mtx);
                filters_[i].filter.reset();
                filters_[i].last_us = 0;
            }
            resp.type = static_cast<uint32_t>(ResponseType::Success);
            return resp;
        }
        if (rtype == RequestType::GetStatus) {
            resp.type = static_cast<uint32_t>(ResponseType::Status);
            resp.status = build_status();
            return resp;
        }
        resp.type = static_cast<uint32_t>(ResponseType::Error);
        return resp;
    }

    DriverStatusPayload build_status() const {
        DriverStatusPayload st{};
        st.protocol_version = kDriverProtocolVersion;
        uint32_t cnt = 0;
        uint64_t mask = 0;
        for (uint32_t i = 0; i < kMaxTrackedDevices; ++i) {
            DeviceTransformSlot::Snapshot s{};
            if (transforms_[i].read_snapshot(s) && s.enabled) {
                cnt++;
                mask |= (1ull << i);
            }
        }
        st.active_transform_count = cnt;
        st.active_device_mask = mask;
        st.hooked_pose_updates = hooked_pose_updates_.load(std::memory_order_relaxed);
        st.filter_resets = filter_resets_.load(std::memory_order_relaxed);
        int64_t elapsed_us = qpc_now_us() - start_time_us_;
        st.uptime_ms = (elapsed_us > 0) ? static_cast<uint64_t>(elapsed_us / 1000LL) : 0ull;
        return st;
    }

    void start_pipe_server() {
        stop_pipe_.store(false, std::memory_order_release);
        stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        pipe_thread_ = std::thread(&TrackerSyncDriverProvider::pipe_loop, this);
    }

    void stop_pipe_server() {
        stop_pipe_.store(true, std::memory_order_release);
        if (stop_event_) SetEvent(stop_event_);
        if (pipe_thread_.joinable()) pipe_thread_.join();
        if (stop_event_) {
            CloseHandle(stop_event_);
            stop_event_ = nullptr;
        }
    }

    void pipe_loop() {
        HANDLE io_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!io_event) return;

        // Keep ONE persistent named pipe handle open across clients so the pipe name never
        // briefly vanishes between DisconnectNamedPipe and the next CreateNamedPipeA call.
        HANDLE pipe = INVALID_HANDLE_VALUE;
        while (!stop_pipe_.load(std::memory_order_acquire)) {
            if (pipe == INVALID_HANDLE_VALUE) {
                pipe = CreateNamedPipeA(
                    kDriverPipeName,
                    PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                    PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
                    PIPE_UNLIMITED_INSTANCES,
                    sizeof(DriverResponse) * 8,
                    sizeof(DriverRequest) * 8,
                    1000,
                    nullptr
                );
                if (pipe == INVALID_HANDLE_VALUE) {
                    WaitForSingleObject(stop_event_, 100);
                    continue;
                }
            }

            ResetEvent(io_event);
            OVERLAPPED ov{};
            ov.hEvent = io_event;
            BOOL connected = ConnectNamedPipe(pipe, &ov);
            if (!connected) {
                DWORD err = GetLastError();
                if (err == ERROR_IO_PENDING) {
                    HANDLE waits[2] = {stop_event_, io_event};
                    DWORD wr = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
                    if (wr == WAIT_OBJECT_0) {
                        CancelIoEx(pipe, &ov);
                        break;
                    }
                    DWORD dummy = 0;
                    connected = GetOverlappedResult(pipe, &ov, &dummy, FALSE);
                } else if (err == ERROR_PIPE_CONNECTED) {
                    connected = TRUE;
                } else {
                    CloseHandle(pipe);
                    pipe = INVALID_HANDLE_VALUE;
                    continue;
                }
            }

            if (connected) {
                while (!stop_pipe_.load(std::memory_order_acquire)) {
                    DriverRequest req{};
                    DWORD nread = 0;
                    ResetEvent(io_event);
                    OVERLAPPED rov{};
                    rov.hEvent = io_event;
                    BOOL rok = ReadFile(pipe, &req, sizeof(req), &nread, &rov);
                    if (!rok) {
                        if (GetLastError() == ERROR_IO_PENDING) {
                            HANDLE waits[2] = {stop_event_, io_event};
                            DWORD wr = WaitForMultipleObjects(2, waits, FALSE, 2000);
                            if (wr != WAIT_OBJECT_0 + 1) {
                                CancelIoEx(pipe, &rov);
                                break;
                            }
                            rok = GetOverlappedResult(pipe, &rov, &nread, FALSE);
                        }
                    }
                    if (!rok || nread != sizeof(req)) break;

                    DriverResponse resp = handle_request(req);
                    DWORD nwritten = 0;
                    ResetEvent(io_event);
                    OVERLAPPED wov{};
                    wov.hEvent = io_event;
                    BOOL wok = WriteFile(pipe, &resp, sizeof(resp), &nwritten, &wov);
                    if (!wok && GetLastError() == ERROR_IO_PENDING) {
                        HANDLE waits[2] = {stop_event_, io_event};
                        DWORD wr = WaitForMultipleObjects(2, waits, FALSE, 2000);
                        if (wr == WAIT_OBJECT_0 + 1) {
                            wok = GetOverlappedResult(pipe, &wov, &nwritten, FALSE);
                        } else {
                            CancelIoEx(pipe, &wov);
                        }
                    }
                    if (!wok || nwritten != sizeof(resp)) break;
                }
                FlushFileBuffers(pipe);
                DisconnectNamedPipe(pipe);
            }
        }

        if (pipe != INVALID_HANDLE_VALUE) {
            CloseHandle(pipe);
        }
        CloseHandle(io_event);
    }

    static void* detour_get_interface(void* ctx, const char* iface_version, vr::EVRInitError* err);

    HANDLE shm_handle_ = nullptr;
    std::atomic<RawPoseSharedMemory*> shm_view_{nullptr};
    std::atomic<bool> shutting_down_{false};
    std::atomic<uint32_t> active_callbacks_{0};
    bool mh_inited_ = false;
    std::mutex hook_mtx_;
    std::vector<PoseHookEntry> pose_hooks_;

    std::atomic<bool> stop_pipe_{false};
    HANDLE stop_event_ = nullptr;
    std::thread pipe_thread_;

    int64_t start_time_us_ = 0;
    std::atomic<uint64_t> hooked_pose_updates_{0};
    std::atomic<uint64_t> filter_resets_{0};

    DeviceTransformSlot transforms_[kMaxTrackedDevices];
    DeviceFilterRuntime filters_[kMaxTrackedDevices];

    static std::atomic<FnGetGenericInterface> s_orig_get_iface_;
    static std::atomic<FnPoseUpdated> s_pose_orig_[kMaxPoseHooks];
};

std::atomic<FnGetGenericInterface> TrackerSyncDriverProvider::s_orig_get_iface_{nullptr};
std::atomic<FnPoseUpdated> TrackerSyncDriverProvider::s_pose_orig_[TrackerSyncDriverProvider::kMaxPoseHooks]{};

TrackerSyncDriverProvider g_provider;

template <size_t SlotIdx>
#if defined(__GNUC__)
__attribute__((force_align_arg_pointer))
#endif
void pose_detour_slot(void* host, uint32_t which_device, const vr::DriverPose_t& new_pose, uint32_t pose_struct_size) {
    g_provider.on_pose_updated(TrackerSyncDriverProvider::orig_pose_fn(SlotIdx), host, which_device, new_pose, pose_struct_size);
}

void* TrackerSyncDriverProvider::get_pose_detour(size_t idx) {
    switch (idx) {
        case 0: return reinterpret_cast<void*>(&pose_detour_slot<0>);
        case 1: return reinterpret_cast<void*>(&pose_detour_slot<1>);
        case 2: return reinterpret_cast<void*>(&pose_detour_slot<2>);
        case 3: return reinterpret_cast<void*>(&pose_detour_slot<3>);
        default: return nullptr;
    }
}

void* TrackerSyncDriverProvider::detour_get_interface(void* ctx, const char* iface_version, vr::EVRInitError* err) {
    FnGetGenericInterface orig = orig_get_interface();
    void* res = orig ? orig(ctx, iface_version, err) : nullptr;
    if (res && iface_version &&
        (std::strcmp(iface_version, "IVRServerDriverHost_006") == 0 ||
         std::strcmp(iface_version, "IVRServerDriverHost_005") == 0)) {
        g_provider.try_hook_host_interface(res);
    }
    return res;
}

} // namespace
} // namespace ts::drv

extern "C" __declspec(dllexport) void* HmdDriverFactory(const char* pInterfaceName, int* pReturnCode) {
    if (pInterfaceName && std::strcmp(pInterfaceName, vr::IServerTrackedDeviceProvider_Version) == 0) {
        if (pReturnCode) *pReturnCode = vr::VRInitError_None;
        return &ts::drv::g_provider;
    }
    if (pReturnCode) *pReturnCode = vr::VRInitError_Init_InterfaceNotFound;
    return nullptr;
}
