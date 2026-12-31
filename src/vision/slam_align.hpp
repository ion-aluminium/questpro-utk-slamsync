#pragma once
// Headset-image and Dual-SLAM (Quest Pro <-> VUT map_*.db) 4DoF spatial alignment engine.
// Pure C++20 with zero external vision/SQLite runtime dependencies.
//
// Dual-SLAM room alignment pipeline:
// 1. Read-only VUT map_*.db parser (MapPoints, viewing normals, KeyFrame free-space centers).
// 2. Read-only Quest Pro mapdb parser (FlatBuffers submaps + Thrift node poses + gravity leveling).
// 3. Headset stereo-image 3D room corner triangulation directly in Fisheye62Lut space.
// 4. Stage 1: 360-deg global 2D-XZ wall distance-field + 1D-Y histogram + free-space check +
//             GNC-TLS 4DoF Point-to-Plane / Point-to-Point ICP.
// 5. Stage 2: Multi-scale headset-image direct Edge/Corner DT + 3D structural joint 4DoF refinement.

#include <cstdint>
#include <string>
#include <vector>

#include "core/math_types.hpp"
#include "vision/qp_camera.hpp"

namespace ts {

struct VutMapPoint {
    int64_t id = 0;
    Vec3 pos_V{};
    Vec3 normal_V{};
    double min_dist_m = 0.0;
    double max_dist_m = 10.0;
};

struct VutSlamMap {
    std::vector<VutMapPoint> points;
    std::vector<Vec3> kf_centers_V;
    std::string source_path;
};

struct QuestProSlamMap {
    std::vector<Vec3> points_leveled; // Gravity-leveled (+Y up) 3D room landmarks
    std::vector<Vec3> kf_centers_leveled;
    Vec3 estimated_up_raw{0.0, 1.0, 0.0};
    int submap_count = 0;
    std::string source_dir;
};

struct StereoRoomOptions {
    int max_keypoints = 800;
    int cell_size_px = 16;
    double min_range_m = 0.55;
    double max_range_m = 4.8;
    int depth_steps = 88;
    float min_zncc = 0.85f;
    float min_uniqueness = 0.05f;
};

struct BodyProximityAnchor {
    bool valid = false;
    Vec3 hmd_pos_Q{};          // Live HMD position in Qraw
    Vec3 tracker_centroid_V{}; // Live pre-SpaceCal VUT tracker centroid in Vraw
    double max_horiz_m = 1.05; // Physical horizontal body envelope (m)
    double min_rel_y_m = -2.05;// Trackers up to 2.05 m below HMD (feet)
    double max_rel_y_m = 0.25; // Trackers cannot float > 25 cm above HMD
};

struct HeadsetImageFrame {
    int index = 0;
    RigidTransform raw_hmd;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> cam0;
    std::vector<uint8_t> cam1;
    std::vector<Vec3> stereo_room_pts_Q; // Metric 3D room corners in Qraw from stereo cam0+cam1
    std::vector<Vec3> tracker_positions_Vraw; // Pre-SpaceCal VUT tracker positions in Vraw (for body-proximity gating)
};

struct SlamAlignOptions {
    double max_point_radius_m = 6.5;
    double wall_grid_cell_m = 0.06;
    int yaw_step_deg = 2;
    int max_hypotheses = 8;
    double edge_dt_weight = 0.35;
    double p2plane_inlier_thresh_m = 0.06;
    bool use_free_space_scoring = true;
    std::vector<BodyProximityAnchor> body_anchors;
};

// Verify that candidate T_Q_Vraw keeps worn VUT trackers within human-body physical proximity of HMD.
bool passes_body_proximity(
    const RigidTransform& T_Q_Vraw,
    const std::vector<BodyProximityAnchor>& anchors,
    double* max_horiz_m_out = nullptr,
    double* worst_rel_y_m_out = nullptr
);

struct SlamAlignResult {
    bool success = false;
    std::string reason;
    RigidTransform T_Q_Vraw;
    double yaw_rad = 0.0;
    double p2plane_inlier_ratio = 0.0; // Fraction of VUT planar matches within p2plane_inlier_thresh_m
    double p2p_10cm_ratio = 0.0;       // Fraction of VUT points within 10 cm of headset room cloud
    double median_p2plane_m = 9.9;
    double edge_hit_5px_ratio = 0.0;   // Fraction of visible VUT points landing <= 5px from image edges
    double overlap_ratio = 0.0;        // [0, 1] room footprint overlap
    double visual_confidence = 0.0;    // [0, 1] combined geometric + visual lock confidence
    int matched_landmarks = 0;
    int src_point_count = 0;
    int vut_point_count = 0;
    int free_space_violations = 0;
};

struct SlamVerifyResult {
    bool ok = false;
    std::string reason;
    double median_p2plane_mm = 999.0;
    double edge_hit_5px_ratio = 0.0;
    int matched_points = 0;
    bool needs_realign = false;
};

// Zero-dependency read-only SQLite3 B-tree reader for VUT map_*.db (never touches encrypted kf_*.db).
bool load_vut_slam_map(const std::string& db_path, VutSlamMap& out, std::string& err_out);

// Zero-dependency read-only Quest Pro mapdb reader (nd_*_16.mapdata + nd_*_3.mapdata + nd_*_1.mapdata).
bool load_quest_pro_mapdb(const std::string& mapdb_dir, QuestProSlamMap& out, std::string& err_out);

// Extract metric 3D room corner points in HMD OpenVR frame H from a calibrated Quest Pro stereo pair.
std::vector<Vec3> extract_headset_stereo_room_points(
    const uint8_t* raw0,
    const uint8_t* raw1,
    int w,
    int h,
    const QuestProCameraCalib& cam0,
    const QuestProCameraCalib& cam1,
    const StereoRoomOptions& opts = {}
);

// Estimate local surface normals via k-NN PCA (non-planar points return {0,0,0}).
std::vector<Vec3> estimate_point_cloud_normals(
    const std::vector<Vec3>& pts,
    double max_radius_m = 0.40,
    double max_planarity = 0.09
);

// Stage 1: Global 360-deg 4DoF alignment between a gravity-aligned headset room cloud (in Qraw) and VUT SLAM map.
SlamAlignResult align_room_clouds_4dof(
    const std::vector<Vec3>& src_pts_Q,
    const VutSlamMap& vut_map,
    const RigidTransform* prior_T_Q_Vraw = nullptr,
    const SlamAlignOptions& opts = {},
    const std::string& dst_frame = "Qraw",
    const std::string& src_frame = "Vraw"
);

// Stage 2: Joint 4DoF refinement using headset multi-camera Edge/Corner distance fields + 3D room cloud.
SlamAlignResult refine_with_headset_images_4dof(
    const std::vector<HeadsetImageFrame>& frames,
    const QuestProCameraCalib& cam0,
    const QuestProCameraCalib& cam1,
    const VutSlamMap& vut_map,
    const RigidTransform& init_T_Q_Vraw,
    const SlamAlignOptions& opts = {},
    const std::string& dst_frame = "Qraw",
    const std::string& src_frame = "Vraw"
);

// Verify current alignment against a single live headset stereo frame + VUT SLAM map (no tracker LEDs).
SlamVerifyResult verify_alignment_with_headset_frame(
    const HeadsetImageFrame& frame,
    const QuestProCameraCalib& cam0,
    const QuestProCameraCalib& cam1,
    const VutSlamMap& vut_map,
    const RigidTransform& T_Q_Vraw
);

// Compute gravity-locked 4DoF permanent room offset T_qpMap_vutMap = inv(T_Qraw_QP_4dof) * T_Qraw_Vraw.
RigidTransform compute_permanent_room_offset(
    const RigidTransform& T_Qraw_Vraw,
    const RigidTransform& T_Qraw_QP
);

// Fuse optional Quest Pro whole-room SLAM map (mapdb) with live headset stereo frames and VUT SLAM map.
// Automatically evaluates both direct stereo->VUT and mapdb-bridged hypotheses and picks the stronger
// visually-locked 4DoF solution (never degrades accuracy if mapdb is absent or from another room).
SlamAlignResult fuse_dual_slam_with_headset_frames(
    const std::vector<HeadsetImageFrame>& frames,
    const QuestProCameraCalib& cam0,
    const QuestProCameraCalib& cam1,
    const VutSlamMap& vut_map,
    const QuestProSlamMap* qp_map_opt,
    const RigidTransform* prior_T_Q_Vraw = nullptr,
    const SlamAlignOptions& opts = {},
    std::vector<Vec3>* qp_map_in_Q_out = nullptr
);

// 2D floor-plane (X-Z) spatial visualization helpers (for Desktop & VR Overlay canvas).
std::vector<Vec3> compute_convex_hull_xz(const std::vector<Vec3>& pts);
std::vector<Vec3> downsample_room_points_xz(const std::vector<Vec3>& pts, size_t max_pts = 240);
std::vector<Vec3> extract_visual_lock_clusters(
    const std::vector<Vec3>& src_pts_Q,
    const VutSlamMap& vut_map,
    const RigidTransform& T_Q_Vraw,
    size_t max_clusters = 6
);

} // namespace ts
