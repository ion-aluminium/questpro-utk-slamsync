#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "app/core_service.hpp"
#include "core/math_types.hpp"
#include "driver/driver_protocol.hpp"
#include "driver/one_euro_filter.hpp"
#include "vision/qp_camera.hpp"
#include "vision/slam_align.hpp"
#include "vr/qp_lan_client.hpp"
#include "vr/spacecal_ipc.hpp"

using namespace ts;

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; std::printf("[FAIL] %s (line %d)\n", (msg), __LINE__); } \
} while (0)

static void test_ipc_structs_and_driver_from_head() {
    CHECK(sizeof(SpaceCalSetDeviceTransform) == 80, "SetDeviceTransform == 80B");
    CHECK(sizeof(SpaceCalRequest) == 88, "SpaceCalRequest == 88B");
    CHECK(sizeof(SpaceCalResponse) == 8, "SpaceCalResponse == 8B");
    CHECK(sizeof(DriverPoseShmem) == 280, "DriverPoseShmem == 280B");
    CHECK(sizeof(AugmentedPoseShmem) == 296, "AugmentedPoseShmem == 296B");
    CHECK(kShmTotalSize == 19398664u, "PoseMemoryV1 == 19,398,664B");

    RigidTransform tf = RigidTransform::from_yaw_translation("Qraw", "Vraw", -83.647 * kDegToRad, {0.7838, -0.0019, -0.6525});
    auto bytes = pack_set_device_transform_request(3, tf, true, 1.0, false);
    CHECK(bytes.size() == 88, "packed request size == 88");
    SpaceCalRequest req{};
    std::memcpy(&req, bytes.data(), sizeof(req));
    CHECK(req.type == 2, "req.type == SetDeviceTransform(2)");
    CHECK(req.setDeviceTransform.openVRID == 3, "openVRID == 3");
    auto wxyz = tf.q.to_wxyz();
    CHECK(std::abs(req.setDeviceTransform.rotation.w - wxyz[0]) < 1e-12, "wire quat w matches wxyz");
    CHECK(std::abs(req.setDeviceTransform.rotation.x - wxyz[1]) < 1e-12, "wire quat x matches wxyz");
    CHECK(std::abs(req.setDeviceTransform.rotation.y - wxyz[2]) < 1e-12, "wire quat y matches wxyz");
    CHECK(std::abs(req.setDeviceTransform.rotation.z - wxyz[3]) < 1e-12, "wire quat z matches wxyz");

    Quat q_dh = Quat::from_wxyz(0.0, 1.0, 0.0, 0.0);
    Vec3 t_dh{-0.017, 0.01008, 0.01552};
    RigidTransform composed = compose_driver_pose_to_head(
        Quat::identity(), {0.0, 0.0, 0.0},
        q_dh, t_dh,
        Quat::identity(), {1.0, 1.2, -0.8}
    );
    CHECK(std::abs((composed.t - Vec3{1.0 - 0.017, 1.2 + 0.01008, -0.8 + 0.01552}).norm()) < 1e-9, "DriverFromHead translation exact");
    CHECK(std::abs(rotation_angle_deg(composed.R(), Mat3::from_quat(q_dh))) < 1e-9, "DriverFromHead rotation exact");
}

static void test_math_and_stability() {
    for (double deg : {-179.0, -90.0, -37.5, 0.0, 1.5, 42.3, 120.0, 179.0}) {
        Mat3 R = Mat3::from_yaw_y(deg * kDegToRad);
        double rec = project_rotation_to_yaw_y(R) * kRadToDeg;
        CHECK(std::abs(rec - deg) < 1e-9, "yaw projection roundtrip");
    }

    // Frobenius-optimal yaw projection under combined pitch/roll tilt (contracts §5.3)
    for (double yaw_deg : {-140.0, -83.647, -15.0, 0.0, 32.5, 138.2}) {
        for (double tilt_deg : {5.0, 20.0, 45.0, 89.0}) {
            Mat3 R_tilted = Mat3::from_quat(Quat::from_axis_angle({1.0, 0.0, 0.0}, tilt_deg * kDegToRad))
                          * Mat3::from_yaw_y(yaw_deg * kDegToRad);
            double rec = project_rotation_to_yaw_y(R_tilted) * kRadToDeg;
            double diff = std::abs(rec - yaw_deg);
            if (diff > 180.0) diff = 360.0 - diff;
            CHECK(diff < 1e-6, "Frobenius yaw projection invariant under X tilt");
        }
    }

    // Antipodal Quat::midpoint near w == 0 (+/-179 deg -> +/-180 deg, NOT 0 deg)
    {
        Quat qa = Quat::from_yaw_y(179.0 * kDegToRad);
        Quat qb = Quat::from_yaw_y(-179.0 * kDegToRad);
        Quat qm = Quat::midpoint(qa, qb);
        double mid_yaw = std::abs(project_rotation_to_yaw_y(Mat3::from_quat(qm)) * kRadToDeg);
        CHECK(mid_yaw > 179.9, "Quat::midpoint across +/-179 deg stays at +/-180 deg");
    }

    // from_hmd_pair_4dof eliminates tilt lever-arm translation bias (contracts §5.3)
    {
        RigidTransform T_QP_H{"QP_NATIVE", "H", {0.0, 1.60, 0.0}, Quat::identity()};
        double true_yaw = 30.0 * kDegToRad;
        Vec3 true_t{0.5, 0.0, -0.4};
        Quat q_tilted = Quat::from_axis_angle({1.0, 0.0, 0.0}, 2.0 * kDegToRad) * Quat::from_yaw_y(true_yaw);
        Vec3 pos_Q_H = Mat3::from_yaw_y(true_yaw) * T_QP_H.t + true_t;
        RigidTransform T_Q_H{"Qraw", "H", pos_Q_H, q_tilted};
        double tilt_out = 0.0;
        RigidTransform T_4 = RigidTransform::from_hmd_pair_4dof(T_Q_H, T_QP_H, &tilt_out);
        CHECK(std::abs(tilt_out - 2.0) < 1e-6, "from_hmd_pair_4dof reports exact 2 deg tilt");
        CHECK((T_4.t - true_t).norm() * 1000.0 < 1e-3, "from_hmd_pair_4dof has zero lever-arm translation error");
    }

    Mat3 C = c_openvr_opencv();
    CHECK(std::abs(C.det() - 1.0) < 1e-12, "C_OPENVR_OPENCV det == +1");
    CHECK((C * C).max_ortho_error() < 1e-12, "C_OPENVR_OPENCV self-inverse");

    RigidTransform p0 = RigidTransform::from_yaw_translation("Q", "H", 0.0, {0, 1.5, 0});
    RigidTransform p1 = RigidTransform::from_yaw_translation("Q", "H", 1.0 * kDegToRad, {0.005, 1.5, 0});
    CHECK(check_head_stability(p0, p1, 0.5).is_stable, "slow head motion marked stable");
    RigidTransform p2 = RigidTransform::from_yaw_translation("Q", "H", 25.0 * kDegToRad, {0.2, 1.5, 0});
    CHECK(!check_head_stability(p0, p2, 0.5).is_stable, "fast head motion marked unstable");
}

static void test_guardrails_and_rollback() {
    RigidTransform good = RigidTransform::from_yaw_translation("Qraw", "Vraw", -83.0 * kDegToRad, {0.8, 0.0, -0.6});
    CHECK(validate_transform(good).ok, "valid 4DoF passes guardrails");
    RigidTransform bad_tilt{"Qraw", "Vraw", {0, 0, 0}, Quat::from_axis_angle({1, 0, 0}, 20.0 * kDegToRad)};
    CHECK(!validate_transform(bad_tilt).ok, "20 deg tilt rejected by guardrails");
    RigidTransform bad_t = RigidTransform::from_yaw_translation("Qraw", "Vraw", 0.0, {9.0, 0.0, 0.0});
    CHECK(!validate_transform(bad_t).ok, "9m translation rejected by guardrails");
    CHECK(!validate_transform(good, {}, 1.05).ok, "non-unit scale rejected");

    namespace fs = std::filesystem;
    fs::path tmp = fs::temp_directory_path() / "trackersync_rollback_reg.json";
    RigidTransform tf_prev = RigidTransform::from_yaw_translation("Qraw", "Vraw", -12.0 * kDegToRad, {0.1, 0.2, 0.3});
    RigidTransform tf_new  = RigidTransform::from_yaw_translation("Qraw", "Vraw", -83.0 * kDegToRad, {0.8, 0.0, -0.6});
    {
        std::ofstream ofs(tmp, std::ios::trunc);
        nlohmann::json j;
        j["device_ids"] = {1, 2, 3};
        j["previous_enabled"] = true;
        j["previous_T_Q_Vraw"] = tf_prev.to_json();
        j["applied_enabled"] = true;
        j["applied_T_Q_Vraw"] = tf_new.to_json();
        ofs << j.dump(2);
    }
    std::vector<uint32_t> ids;
    RigidTransform target;
    bool en = false;
    std::string err;
    CHECK(parse_rollback_snapshot(tmp.string(), ids, target, en, err), "parse valid rollback snapshot");
    CHECK(ids.size() == 3 && en == true, "rollback ids and enabled flag parsed");
    CHECK(rotation_angle_deg(target.R(), tf_prev.R()) < 1e-6, "rollback restores PREVIOUS rotation");
    CHECK((target.t - tf_prev.t).norm() < 1e-6, "rollback restores PREVIOUS translation");

    {
        std::ofstream ofs(tmp, std::ios::trunc);
        nlohmann::json j;
        j["device_ids"] = nlohmann::json::array();
        j["previous_enabled"] = true;
        j["previous_T_Q_Vraw"] = tf_prev.to_json();
        ofs << j.dump(2);
    }
    CHECK(!spacecal_rollback(tmp.string(), true, err), "dry-run rollback rejects empty device_ids");

    std::error_code ec;
    fs::remove(tmp, ec);
}

static void test_synthetic_fisheye_lut_and_slam_alignment() {
    // 1. Synthetic Deg90CW stereo Fisheye62Lut camera + LUT inversion + analytical Jacobian check
    QuestProCameraCalib c0;
    c0.camera_id = "0";
    c0.width = 640;
    c0.height = 480;
    c0.params.model = "Fisheye62Lut";
    c0.params.f = 260.0;
    c0.params.cx = 320.0;
    c0.params.cy = 240.0;
    c0.params.k[0] = -0.05;
    c0.params.k[1] = 0.01;
    c0.params.p[0] = 1e-4;
    c0.params.p[1] = -1e-4;
    c0.params.has_lut = true;
    c0.params.lut_spacing_px = 20.0;
    c0.params.lut_w = 33;
    c0.params.lut_h = 25;
    c0.params.lut_dx_dy.resize(static_cast<size_t>(c0.params.lut_w * c0.params.lut_h * 2), 0.0f);
    for (int x = 0; x < c0.params.lut_w; ++x) {
        for (int y = 0; y < c0.params.lut_h; ++y) {
            size_t idx = static_cast<size_t>((x * c0.params.lut_h + y) * 2);
            double nx = (x - 16.0) / 16.0, ny = (y - 12.0) / 12.0;
            c0.params.lut_dx_dy[idx] = static_cast<float>(1.2 * nx + 0.3 * ny);
            c0.params.lut_dx_dy[idx + 1] = static_cast<float>(-0.4 * nx + 0.9 * ny);
        }
    }
    Mat3 R0;
    R0.m = {0, -1, 0, -1, 0, 0, 0, 0, -1};
    c0.T_hmd_cam = RigidTransform::from_Rt("H", "C0", R0, {-0.032, -0.02, -0.05});
    c0.mounting_rotation = detect_upright_rotation(c0.T_hmd_cam);
    c0.max_valid_theta_rad = 1.45;
    QuestProCameraCalib c1 = c0;
    c1.camera_id = "1";
    c1.T_hmd_cam.t = {0.032, -0.02, -0.05};

    double ub = 0.0, vb = 0.0;
    CHECK(invert_fisheye62_lut(c0.params, 320.0, 240.0, ub, vb), "synthetic LUT invert interior ok");
    CHECK(invert_fisheye62_lut(c0.params, 2.0, 2.0, ub, vb), "synthetic LUT invert border ok");
    CHECK(!invert_fisheye62_lut(c0.params, std::numeric_limits<double>::quiet_NaN(), 10.0, ub, vb), "LUT invert rejects NaN safely");

    Vec3 pt_c{0.20, -0.15, 0.70};
    double J[2][3] = {};
    CHECK(project_fisheye62_base_with_jacobian(c0.params, c0.max_valid_theta_rad, pt_c, ub, vb, J), "fisheye62 base jacobian ok");
    double max_j_err = 0.0;
    const double eps = 1e-6;
    for (int axis = 0; axis < 3; ++axis) {
        Vec3 pp = pt_c, pm = pt_c;
        pp[static_cast<size_t>(axis)] += eps;
        pm[static_cast<size_t>(axis)] -= eps;
        double up = 0, vp = 0, um = 0, vm = 0, dummy[2][3] = {};
        project_fisheye62_base_with_jacobian(c0.params, c0.max_valid_theta_rad, pp, up, vp, dummy);
        project_fisheye62_base_with_jacobian(c0.params, c0.max_valid_theta_rad, pm, um, vm, dummy);
        max_j_err = std::max(max_j_err, std::abs((up - um) / (2.0 * eps) - J[0][axis]));
        max_j_err = std::max(max_j_err, std::abs((vp - vm) / (2.0 * eps) - J[1][axis]));
    }
    CHECK(max_j_err < 1e-3, "fisheye62 analytical Jacobian matches finite differences");

    // 2. Synthetic asymmetric L-shaped room + floor + shelf: blind 360-deg 4DoF SLAM alignment recovery!
    std::mt19937 rng(2026);
    std::normal_distribution<double> n_small(0.0, 0.0004);
    std::uniform_real_distribution<double> u_out(-2.5, 2.5);

    const double gt_yaw = 138.21 * kDegToRad;
    const Vec3 gt_t{-0.42, -0.35, 0.88};
    const RigidTransform T_gt = RigidTransform::from_yaw_translation("Qraw", "Vraw", gt_yaw, gt_t);

    VutSlamMap vut_map;
    std::vector<Vec3> room_Q;
    int id_seq = 1;
    auto add_plane = [&](Vec3 origin, Vec3 u_axis, Vec3 v_axis, Vec3 normal, int nu, int nv, bool add_to_both) {
        for (int i = 0; i < nu; ++i) {
            for (int j = 0; j < nv; ++j) {
                double s = (nu > 1) ? static_cast<double>(i) / (nu - 1) : 0.0;
                double t = (nv > 1) ? static_cast<double>(j) / (nv - 1) : 0.0;
                Vec3 pV = origin + u_axis * s + v_axis * t;
                vut_map.points.push_back({id_seq++, pV, normal.normalized(), 0.3, 6.0});
                if (add_to_both) {
                    Vec3 pQ = T_gt.apply(pV) + Vec3{n_small(rng), n_small(rng), n_small(rng)};
                    room_Q.push_back(pQ);
                }
            }
        }
    };
    // Asymmetric L-room: Long front wall (3.2m), short right wall (1.9m), oblique corner shelf (1.1m), floor patch
    add_plane({-1.6, 0.2, -1.5}, {3.2, 0, 0}, {0, 2.0, 0}, {0, 0, 1}, 16, 8, true);
    add_plane({+1.6, 0.2, -1.5}, {0, 0, 1.9}, {0, 2.0, 0}, {-1, 0, 0}, 10, 8, true);
    add_plane({-1.6, 0.4, -0.4}, {0.9, 0, 0.9}, {0, 1.4, 0}, {0.707, 0, -0.707}, 6, 6, true);
    add_plane({-1.0, 0.0, -1.0}, {2.0, 0, 0}, {0, 0, 1.6}, {0, 1, 0}, 8, 6, true);
    // Add VUT free-space keyframe centers inside the room interior
    for (int k = 0; k < 12; ++k) {
        vut_map.kf_centers_V.push_back({-0.3 + 0.1 * k, 1.1, -0.2 + 0.08 * (k % 3)});
    }
    // Add ~10% random clutter points to room_Q
    for (int k = 0; k < 30; ++k) {
        room_Q.push_back({u_out(rng), 0.2 + std::abs(u_out(rng)) * 0.5, u_out(rng)});
    }

    auto res = align_room_clouds_4dof(room_Q, vut_map, nullptr);
    double rot_err = rotation_angle_deg(res.T_Q_Vraw.R(), T_gt.R());
    double t_err_mm = (res.T_Q_Vraw.t - T_gt.t).norm() * 1000.0;
    std::printf("  [metrics] Blind 360-deg Dual-SLAM 4DoF: rot_err=%.4f deg, t_err=%.3f mm, p2pl_in=%.1f%%, med=%.2f mm\n",
        rot_err, t_err_mm, res.p2plane_inlier_ratio * 100.0, res.median_p2plane_m * 1000.0);
    CHECK(res.success, "blind 360-deg Dual-SLAM 4DoF alignment succeeded");
    CHECK(rot_err < 0.1, "blind 360-deg Dual-SLAM rotation recovery < 0.1 deg");
    CHECK(t_err_mm < 1.0, "blind 360-deg Dual-SLAM translation recovery < 1.0 mm");

    // 3. Verify alignment health check detects aligned vs 150 mm drifted frame
    HeadsetImageFrame vf;
    vf.raw_hmd = RigidTransform::identity("Qraw", "H");
    vf.stereo_room_pts_Q = room_Q;
    auto ok_v = verify_alignment_with_headset_frame(vf, c0, c1, vut_map, res.T_Q_Vraw);
    CHECK(ok_v.ok && !ok_v.needs_realign && ok_v.median_p2plane_mm < 5.0, "SLAM verify passes on aligned room");
    RigidTransform T_drift = RigidTransform::from_yaw_translation("Qraw", "Vraw", res.yaw_rad, res.T_Q_Vraw.t + Vec3{0.18, 0.0, 0.0});
    auto bad_v = verify_alignment_with_headset_frame(vf, c0, c1, vut_map, T_drift);
    CHECK(bad_v.ok && bad_v.needs_realign, "SLAM verify flags 180 mm drift");
}

static void test_real_captures_if_present() {
    std::string qp_cal_p = "captures/quest_pro/online_calibration.json";
    if (!std::filesystem::exists(qp_cal_p)) {
        std::printf("  [skip] captures/ not present (CI mode)\n");
        return;
    }
    auto cams = load_quest_pro_calibrations(qp_cal_p);
    CHECK(cams.count("0") && cams.count("1"), "parsed Quest Pro cam0 & cam1");
    for (const auto& id : {"0", "1"}) {
        const auto& c = cams.at(id);
        Vec3 ray_gt = Vec3{0.25, -0.18, 0.95}.normalized();
        double u = 0.0, v = 0.0;
        CHECK(project_fisheye62(c.params, c.max_valid_theta_rad, ray_gt, u, v), "project_fisheye62 ok");
        Vec3 ray_rec{};
        CHECK(unproject_fisheye62(c.params, c.max_valid_theta_rad, u, v, ray_rec), "unproject_fisheye62 ok");
        double ang = std::acos(std::clamp(ray_gt.dot(ray_rec.normalized()), -1.0, 1.0)) * kRadToDeg;
        CHECK(ang < 0.01, "fisheye62 roundtrip angular error < 0.01 deg");

        int lut_fail = 0;
        for (int y = 40; y < c.height - 40; y += 16) {
            for (int x = 40; x < c.width - 40; x += 16) {
                double lu = 0.0, lv = 0.0;
                if (!invert_fisheye62_lut(c.params, static_cast<double>(x), static_cast<double>(y), lu, lv)) lut_fail++;
            }
        }
        CHECK(lut_fail == 0, "real Quest Pro Fisheye62Lut interior inversion has 0 failures");
    }

    // Zero-dependency SQLite3 B-tree reader on real VUT map_61.db
    std::string vut_p = "captures/vut_map2/extracted/map_61.db";
    VutSlamMap vut_map;
    std::string err;
    if (std::filesystem::exists(vut_p)) {
        CHECK(load_vut_slam_map(vut_p, vut_map, err), "zero-dep SQLite3 reader loaded real VUT map_61.db");
        CHECK(vut_map.points.size() >= 1100, "real VUT map_61.db parsed >= 1100 valid 3D MapPoints");
        CHECK(vut_map.kf_centers_V.size() == 179, "real VUT map_61.db parsed all 179 KeyFrame centers");
        std::printf("  [metrics] VUT map_61.db (zero-dep SQLite3): points=%zu, keyframes=%zu\n",
            vut_map.points.size(), vut_map.kf_centers_V.size());
    }

    // Zero-dependency Quest Pro mapdb reader on real captures/quest_pro/mapdb
    std::string qp_map_dir = "captures/quest_pro/mapdb";
    QuestProSlamMap qp_map;
    if (std::filesystem::is_directory(qp_map_dir)) {
        CHECK(load_quest_pro_mapdb(qp_map_dir, qp_map, err), "loaded real Quest Pro mapdb");
        CHECK(qp_map.submap_count == 4 && qp_map.points_leveled.size() >= 1500, "real Quest Pro mapdb parsed 4 submaps & >= 1500 pts");
        std::printf("  [metrics] Quest Pro mapdb: submaps=%d, points=%zu, kfs=%zu\n",
            qp_map.submap_count, qp_map.points_leveled.size(), qp_map.kf_centers_leveled.size());
    }

    // Real headset stereo image -> 3D room corner triangulation (NO tracker LEDs!)
    std::string r0p = "captures/quest_pro/live_sync/cam0_f0.raw";
    std::string r1p = "captures/quest_pro/live_sync/cam1_f0.raw";
    if (std::filesystem::exists(r0p) && std::filesystem::exists(r1p)) {
        std::ifstream f0(r0p, std::ios::binary), f1(r1p, std::ios::binary);
        std::vector<uint8_t> raw0((std::istreambuf_iterator<char>(f0)), {});
        std::vector<uint8_t> raw1((std::istreambuf_iterator<char>(f1)), {});
        const auto& c0 = cams.at("0");
        const auto& c1 = cams.at("1");
        const size_t exp0 = static_cast<size_t>(c0.width) * static_cast<size_t>(c0.height);
        const size_t exp1 = static_cast<size_t>(c1.width) * static_cast<size_t>(c1.height);
        if (raw0.size() >= exp0 && raw1.size() >= exp1) {
            auto room_pts = extract_headset_stereo_room_points(raw0.data(), raw1.data(), c0.width, c0.height, c0, c1);
            CHECK(room_pts.size() >= 200, "real headset stereo image extracted >= 200 metric 3D room corners");
            std::printf("  [metrics] Real headset stereo image (live_sync): %zu metric 3D room corners (0 LED logic)\n", room_pts.size());
        }
    }
}

static void test_ui_localization_and_theme() {
    // 1. English UI string table must contain zero CJK UTF-8 bytes.
    if (std::filesystem::exists("src/ui/i18n.hpp")) {
        std::ifstream ifs("src/ui/i18n.hpp");
        std::string line;
        bool in_ken = false;
        int ken_cjk_lines = 0;
        while (std::getline(ifs, line)) {
            if (line.find("kEn = {") != std::string::npos) in_ken = true;
            else if (in_ken && line.find("};") != std::string::npos) { in_ken = false; break; }
            else if (in_ken) {
                for (size_t i = 0; i + 2 < line.size(); ++i) {
                    unsigned char b0 = static_cast<unsigned char>(line[i]);
                    unsigned char b1 = static_cast<unsigned char>(line[i + 1]);
                    unsigned char b2 = static_cast<unsigned char>(line[i + 2]);
                    if (b0 >= 0xE4 && b0 <= 0xE9 && (b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
                        ++ken_cjk_lines;
                        break;
                    }
                }
            }
        }
        CHECK(ken_cjk_lines == 0, "English UI string table must contain zero CJK characters");
    }

    // 2. Backend user-facing sources must route localized strings via pick_lang/fmt_lang.
    for (const char* path : {"src/app/sync_engine.cpp", "src/vr/qp_lan_client.cpp", "src/vr/spacecal_ipc.cpp", "src/main.cpp"}) {
        if (!std::filesystem::exists(path)) continue;
        std::ifstream ifs(path);
        std::string line;
        int raw_cjk = 0;
        bool in_pick = false;
        while (std::getline(ifs, line)) {
            auto trim_pos = line.find_first_not_of(" \t");
            if (trim_pos != std::string::npos && line.compare(trim_pos, 2, "//") == 0) continue;
            if (line.find("pick_lang(") != std::string::npos || line.find("fmt_lang(") != std::string::npos) in_pick = true;
            bool has_cjk = false;
            for (size_t i = 0; i + 2 < line.size(); ++i) {
                unsigned char b0 = static_cast<unsigned char>(line[i]);
                unsigned char b1 = static_cast<unsigned char>(line[i + 1]);
                unsigned char b2 = static_cast<unsigned char>(line[i + 2]);
                if (b0 >= 0xE4 && b0 <= 0xE9 && (b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
                    has_cjk = true;
                    break;
                }
            }
            if (has_cjk && !in_pick) ++raw_cjk;
            if (in_pick && line.find(");") != std::string::npos) in_pick = false;
        }
        CHECK(raw_cjk == 0, (std::string("Backend file ") + path + " must route localized strings via pick_lang/fmt_lang").c_str());
    }

    // 3. UI renderer uses flat theme colors without multi-color gradients.
    if (std::filesystem::exists("src/ui/app_ui.cpp")) {
        std::ifstream ifs("src/ui/app_ui.cpp");
        std::ostringstream oss;
        oss << ifs.rdbuf();
        std::string txt = oss.str();
        CHECK(txt.find("AddRectFilledMultiColor") == std::string::npos,
              "UI renderer must not use multi-color gradients");
    }
}

static void test_core_viewmodel_and_dual_slam_fusion() {
    // 1. UiSnapshot schema_version=2 JSON serialization check
    UiSnapshot snap;
    snap.stage = AlignmentStage::PreviewReady;
    snap.stage_step = 4;
    snap.has_pending_preview = true;
    snap.overlap_ratio = 0.86;
    snap.visual_confidence = 0.82;
    snap.last_rmse_mm = 3.2;
    snap.vut_fingerprint = "map_61.db#deadbeef";
    snap.qp_fingerprint = "mapdb:12#cafebabe";
    nlohmann::json sj = snap.to_json();
    CHECK(sj.value("schema_version", 0) == 2, "UiSnapshot schema_version == 2");
    CHECK(sj.value("stage", std::string{}) == "preview_ready", "UiSnapshot stage key matches preview_ready");
    CHECK(sj.value("has_pending_preview", false), "UiSnapshot JSON preserves pending preview flag");
    CHECK(std::abs(sj.value("overlap_ratio", 0.0) - 0.86) < 1e-6, "UiSnapshot JSON preserves overlap_ratio");

    // 2. 2D floor-plane convex hull (with stray radial outlier trimming) + downsampling + visual-lock clusters
    std::vector<Vec3> room_pts;
    for (int i = 0; i <= 40; ++i) {
        double u = -2.0 + 4.0 * static_cast<double>(i) / 40.0;
        room_pts.push_back({u, 1.0, -1.6});
        room_pts.push_back({u, 1.0,  1.6});
        room_pts.push_back({-2.0, 1.0, u * 0.8});
        room_pts.push_back({ 2.0, 1.0, u * 0.8});
    }
    room_pts.push_back({18.0, 1.0, 18.0}); // 1 stray outlier (< 3%) must be trimmed from hull
    auto hull = compute_convex_hull_xz(room_pts);
    CHECK(hull.size() >= 4, "2D floor-plane convex hull has >= 4 vertices");
    double max_hull_r = 0.0;
    for (const auto& hp : hull) max_hull_r = std::max(max_hull_r, std::hypot(hp.x, hp.z));
    CHECK(max_hull_r < 3.5, "2D floor-plane convex hull trims stray far outlier");

    auto ds = downsample_room_points_xz(room_pts, 64);
    CHECK(ds.size() >= 16 && ds.size() <= 64, "downsampled room cloud bounded by max_pts");

    // 3. Synthetic Dual-SLAM (Quest Pro mapdb + partial stereo frame -> VUT map) 4DoF fusion ground truth
    std::mt19937 rng(2026);
    std::uniform_real_distribution<double> noise(-0.002, 0.002);
    VutSlamMap vut_map;
    std::vector<Vec3> dense_room_V;
    auto add_wall = [&](Vec3 p0, Vec3 p1, Vec3 normal_in, double y0, double y1, int nu, int ny) {
        for (int i = 0; i <= nu; ++i) {
            double fu = static_cast<double>(i) / static_cast<double>(nu);
            for (int j = 0; j <= ny; ++j) {
                double fy = static_cast<double>(j) / static_cast<double>(ny);
                Vec3 p{
                    p0.x + (p1.x - p0.x) * fu + noise(rng),
                    y0 + (y1 - y0) * fy + noise(rng),
                    p0.z + (p1.z - p0.z) * fu + noise(rng),
                };
                VutMapPoint mp;
                mp.id = static_cast<int64_t>(vut_map.points.size() + 1);
                mp.pos_V = p;
                mp.normal_V = normal_in;
                vut_map.points.push_back(mp);
                dense_room_V.push_back(p);
            }
        }
    };
    // Asymmetric L-shaped room in Vraw (unambiguous 360-deg geometry)
    add_wall({-2.2, 0, -1.7}, { 1.9, 0, -1.7}, { 0, 0,  1}, 0.2, 2.3, 18, 5);
    add_wall({ 1.9, 0, -1.7}, { 1.9, 0,  0.4}, {-1, 0,  0}, 0.2, 2.3, 10, 5);
    add_wall({ 1.9, 0,  0.4}, { 0.3, 0,  0.4}, { 0, 0, -1}, 0.2, 2.3,  8, 5);
    add_wall({ 0.3, 0,  0.4}, { 0.3, 0,  1.8}, {-1, 0,  0}, 0.2, 2.3,  8, 5);
    add_wall({ 0.3, 0,  1.8}, {-2.2, 0,  1.8}, { 0, 0, -1}, 0.2, 2.3, 12, 5);
    add_wall({-2.2, 0,  1.8}, {-2.2, 0, -1.7}, { 1, 0,  0}, 0.2, 2.3, 16, 5);
    vut_map.kf_centers_V = {{0.0, 1.4, -0.5}, {-0.8, 1.4, 0.2}, {-0.4, 1.4, 0.8}};

    const RigidTransform T_Q_V_gt = RigidTransform::from_yaw_translation("Qraw", "Vraw", 128.5 * kDegToRad, {-0.72, 0.14, 0.55});
    const RigidTransform T_QPmapdb_V_gt = RigidTransform::from_yaw_translation("QP_MAPDB", "Vraw", -63.0 * kDegToRad, {0.41, -0.19, -0.33});

    QuestProSlamMap qp_map;
    qp_map.submap_count = 3;
    for (const auto& pV : dense_room_V) qp_map.points_leveled.push_back(T_QPmapdb_V_gt.apply(pV));
    for (const auto& kV : vut_map.kf_centers_V) qp_map.kf_centers_leveled.push_back(T_QPmapdb_V_gt.apply(kV));

    HeadsetImageFrame hf;
    hf.index = 1;
    hf.raw_hmd = RigidTransform::from_yaw_translation("Qraw", "H", 0.3, {0.0, 1.5, 0.0});
    for (size_t i = 0; i < dense_room_V.size(); i += 2) {
        hf.stereo_room_pts_Q.push_back(T_Q_V_gt.apply(dense_room_V[i]));
    }
    QuestProCameraCalib dummy_cam;
    std::vector<Vec3> qp_in_Q;
    auto fused = fuse_dual_slam_with_headset_frames({hf}, dummy_cam, dummy_cam, vut_map, &qp_map, nullptr, {}, &qp_in_Q);
    CHECK(fused.success, "fuse_dual_slam_with_headset_frames succeeds on synthetic room");
    double rot_err_deg = rotation_angle_deg(T_Q_V_gt.R(), fused.T_Q_Vraw.R());
    double t_err_mm = (T_Q_V_gt.t - fused.T_Q_Vraw.t).norm() * 1000.0;
    CHECK(rot_err_deg < 0.1, "Dual-SLAM fusion recovers 4DoF rotation < 0.1 deg");
    CHECK(t_err_mm < 1.0, "Dual-SLAM fusion recovers 4DoF translation < 1.0 mm");
    CHECK(qp_in_Q.size() == qp_map.points_leveled.size(), "Dual-SLAM fusion bridges Quest mapdb points into Qraw");

    auto clusters = extract_visual_lock_clusters(hf.stereo_room_pts_Q, vut_map, fused.T_Q_Vraw, 6);
    CHECK(clusters.size() >= 3 && clusters.size() <= 6, "extract_visual_lock_clusters finds 3..6 structural clusters");
    std::printf("  [metrics] Dual-SLAM + mapdb Fusion: rot_err=%.4f deg, t_err=%.3f mm, clusters=%zu\n",
                rot_err_deg, t_err_mm, clusters.size());
}

static void test_native_driver_protocol_and_one_euro() {
    // 1. Native driver wire & shared-memory struct layout + seqlock consistency
    CHECK(sizeof(drv::DriverRequest) == 96, "native DriverRequest == 96 B");
    CHECK(sizeof(drv::DriverResponse) == 96, "native DriverResponse == 96 B");
    CHECK(sizeof(drv::RawPoseSlot) == 256, "native RawPoseSlot == 256 B");
    CHECK(sizeof(drv::RawPoseSharedMemory) == 16400, "native RawPoseSharedMemory == 16400 B (~16 KB)");

    drv::RawPoseSharedMemory shm{};
    drv::RawPoseSlot src{};
    src.timestamp_us = 123456789LL;
    src.open_vr_id = 3;
    src.tracking_result = 200;
    src.pose_is_valid = 1;
    src.device_is_connected = 1;
    Quat q_asym = Quat::canonicalize(0.12, -0.34, 0.56, 0.74);
    auto wxyz = q_asym.to_wxyz();
    src.rotation = {wxyz[0], wxyz[1], wxyz[2], wxyz[3]};
    src.position[0] = 0.42; src.position[1] = 1.15; src.position[2] = -0.73;

    drv::seqlock_write_slot(shm.slots[3], src);
    drv::RawPoseSlot rd{};
    CHECK(drv::seqlock_read_slot(shm.slots[3], rd), "seqlock_read_slot succeeds after write");
    CHECK(rd.seq == 2u && rd.timestamp_us == 123456789LL && rd.open_vr_id == 3u, "seqlock preserves seq and metadata");
    Quat q_back = Quat::from_wxyz(rd.rotation.w, rd.rotation.x, rd.rotation.y, rd.rotation.z);
    CHECK(rotation_angle_deg(Mat3::from_quat(q_asym), Mat3::from_quat(q_back)) < 1e-9, "native wire wxyz quaternion round-trip exact");
    CHECK(std::abs(rd.position[0] - 0.42) < 1e-12 && std::abs(rd.position[2] + 0.73) < 1e-12, "seqlock preserves position");

    // Odd sequence (simulated concurrent writer) must be rejected cleanly
    shm.slots[3].seq = 3u;
    CHECK(!drv::seqlock_read_slot(shm.slots[3], rd, 2), "seqlock rejects torn odd-sequence read");

    // 2. One-Euro filter: stationary micro-jitter attenuation + VUT relocalization jump instant reset
    drv::OneEuroPoseFilter flt;
    drv::OneEuroConfig cfg;
    cfg.min_cutoff_hz = 2.0;
    cfg.beta = 0.5;
    std::mt19937 rng(777);
    std::normal_distribution<double> jit(0.0, 0.004); // 4 mm stationary jitter
    double raw_sq = 0.0, flt_sq = 0.0;
    const Vec3 true_p{0.5, 1.0, -0.4};
    const Quat true_q = Quat::from_yaw_y(0.6);
    for (int i = 0; i < 120; ++i) {
        Vec3 p{true_p.x + jit(rng), true_p.y + jit(rng), true_p.z + jit(rng)};
        Quat q = true_q;
        if (i >= 20) raw_sq += (p - true_p).norm2();
        bool jumped = flt.filter(p, q, 1.0 / 90.0, cfg);
        CHECK(!jumped, "stationary jitter must not trigger relocalization jump reset");
        if (i >= 20) flt_sq += (p - true_p).norm2();
    }
    double raw_rms_mm = std::sqrt(raw_sq / 100.0) * 1000.0;
    double flt_rms_mm = std::sqrt(flt_sq / 100.0) * 1000.0;
    CHECK(flt_rms_mm < raw_rms_mm * 0.65, "OneEuroPoseFilter attenuates stationary optical micro-jitter");

    // Simulate sudden 0.45 m VUT SLAM relocalization jump -> must reset immediately with zero lag
    Vec3 jump_p{0.95, 1.0, -0.4};
    Quat jump_q = Quat::from_yaw_y(1.3);
    bool did_reset = flt.filter(jump_p, jump_q, 1.0 / 90.0, cfg);
    CHECK(did_reset, "OneEuroPoseFilter detects >0.25m VUT relocalization jump and resets");
    CHECK((jump_p - Vec3{0.95, 1.0, -0.4}).norm() < 1e-12, "post-reset position snaps immediately without lag");
    std::printf("  [metrics] Native Driver OneEuro: raw_rms=%.2f mm -> filtered_rms=%.2f mm (jump_reset=OK)\n",
                raw_rms_mm, flt_rms_mm);
}

static void test_broadcast_addrs() {
    auto addrs = get_local_broadcast_addrs();
    bool has_global = false;
    for (const auto& a : addrs) if (a == "255.255.255.255") has_global = true;
    CHECK(has_global && addrs.size() >= 1, "broadcast list includes 255.255.255.255");

    std::string adb_cmd = build_quest_adb_manual_commands("192.168.1.50:5555");
    CHECK(adb_cmd.find("adb -s 192.168.1.50:5555 install -r trackersync-qp-agent.apk") != std::string::npos, "ADB manual cmd includes APK install");
    CHECK(adb_cmd.find("/persist/calibration/online/") != std::string::npos, "ADB manual cmd includes Quest calibration path");
    CHECK(adb_cmd.find("/data/misc/vision/insideout/mapdb/nd_*_16.mapdata") != std::string::npos, "ADB manual cmd includes Quest mapdb pull");
    CHECK(adb_cmd.find("adb -s 192.168.1.50:5555 pull /data/local/tmp/ts_mapdb/.") != std::string::npos, "ADB manual cmd uses binary-safe adb pull");
    CHECK(adb_cmd.find("kf_") == std::string::npos, "ADB manual cmd never references encrypted kf_*.db");

    std::string vut_cmd = build_vut_manual_commands("");
    CHECK(vut_cmd.find("--pull-vut-map") != std::string::npos, "VUT manual cmd includes --pull-vut-map");
    CHECK(vut_cmd.find("UTLogRetriever.exe") != std::string::npos && vut_cmd.find("-getmap") != std::string::npos, "VUT manual cmd includes UTLogRetriever -getmap");

    // Regression test: real Quest Pro trackinginterface_cli flat JSON schema (pos_x/y/z + rot_q_x/y/z/w)
    const std::string live_qp_json =
        R"({"pos_x":0.10528,"pos_y":0.32483,"pos_z":1.04619,"rot_q_w":0.37947,"rot_q_x":-0.02572,"rot_q_y":0.92075,"rot_q_z":0.08695,"tracking_time":382442.93,"valid":true})";
    QuestHeadPose hp;
    CHECK(parse_headpose_json_text(live_qp_json, "192.168.8.124:19528", "lan", hp), "parse real trackinginterface_cli headpose JSON");
    CHECK(hp.valid && hp.connected, "parsed Quest Pro headpose is valid and connected");
    CHECK(std::abs(hp.T_qp_h.t.x - 0.10528) < 1e-5 && std::abs(hp.T_qp_h.t.z - 1.04619) < 1e-5, "parsed Quest Pro headpose translation exact");
    CHECK(std::abs(hp.T_qp_h.q.w - 0.37947) < 1e-4 && std::abs(hp.T_qp_h.q.y - 0.92075) < 1e-4, "parsed Quest Pro headpose quaternion exact");

    QuestHeadPose hp_bad;
    CHECK(!parse_headpose_json_text(R"({"pos_x":0,"pos_y":0,"pos_z":0,"rot_q_w":1,"rot_q_x":0,"rot_q_y":0,"rot_q_z":0,"valid":false})", "test", "lan", hp_bad),
          "headpose parser rejects valid=false payload");

    // Hardened parser schema variants (nested wrapper, lowercase, arrays, wxyz, log prefix with stray braces)
    {
        QuestHeadPose h1, h2, h3, h4;
        CHECK(parse_headpose_json_text(
            "INFO {tag}: {\"head_pose\":{\"position\":{\"x\":1.2,\"y\":1.6,\"z\":-0.5},\"orientation\":{\"x\":0.1,\"y\":0.2,\"z\":0.3,\"w\":0.92736},\"valid\":\"true\"}}",
            "test", "lan", h1) && h1.valid && std::abs(h1.T_qp_h.t.x - 1.2) < 1e-6,
            "headpose parser handles nested head_pose + lowercase + string valid + log prefix");
        CHECK(parse_headpose_json_text(
            R"({"data":{"translation":[0.3,1.5,-0.2],"rotation_wxyz":[0.7071,0.0,0.7071,0.0],"valid":1}})",
            "test", "lan", h2) && h2.valid && std::abs(h2.T_qp_h.q.y - 0.7071) < 1e-3,
            "headpose parser handles data wrapper + translation + rotation_wxyz + int valid");
        CHECK(parse_headpose_json_text(
            R"({"Pose":{"Position":{"x":-0.4,"y":1.1,"z":0.8},"Orientation":{"x":0.0,"y":0.0,"z":0.0,"w":1.0}}})",
            "test", "adb", h3) && h3.valid && std::abs(h3.T_qp_h.t.z - 0.8) < 1e-6,
            "headpose parser handles Pose/Position/Orientation");
        CHECK(!parse_headpose_json_text(R"({"pos_x":0,"pos_y":0,"pos_z":0,"rot_q_w":0,"rot_q_x":0,"rot_q_y":0,"rot_q_z":0,"valid":true})", "test", "lan", h4),
              "headpose parser rejects zero degenerate quaternion");
    }

    // Regression test: body-proximity constraint prevents multi-meter false shifts in a symmetric room
    // even when headset sees only ONE wall, AND controller recentering keeps 0-error invariance!
    {
        VutSlamMap sym_room;
        int sid = 1;
        auto add_w = [&](Vec3 p0, Vec3 p1, Vec3 nrm) {
            for (int i = 0; i <= 14; ++i) {
                double u = static_cast<double>(i) / 14.0;
                for (int j = 0; j <= 5; ++j) {
                    double v = 0.2 + 2.0 * static_cast<double>(j) / 5.0;
                    Vec3 p{p0.x + (p1.x - p0.x) * u, v, p0.z + (p1.z - p0.z) * u};
                    sym_room.points.push_back({sid++, p, nrm, 0.3, 6.0});
                }
            }
        };
        // 4m x 4m perfectly symmetric square room + floor in Vraw
        add_w({-2, 0, -2}, { 2, 0, -2}, { 0, 0,  1});
        add_w({ 2, 0, -2}, { 2, 0,  2}, {-1, 0,  0});
        add_w({ 2, 0,  2}, {-2, 0,  2}, { 0, 0, -1});
        add_w({-2, 0,  2}, {-2, 0, -2}, { 1, 0,  0});
        for (int ix = -4; ix <= 4; ++ix) {
            for (int iz = -4; iz <= 4; ++iz) {
                sym_room.points.push_back({sid++, {ix * 0.45, 0.0, iz * 0.45}, {0, 1, 0}, 0.3, 6.0});
            }
        }

        const RigidTransform T_gt = RigidTransform::from_yaw_translation("Qraw", "Vraw", -72.0 * kDegToRad, {0.65, 0.02, -0.45});
        // User stands off-center near (-0.9, 1.65, -0.8) in Vraw, looking ONLY at the front-left corner + floor
        const Vec3 trk_V{-0.85, 0.90, -0.75}; // waist tracker centroid in Vraw
        const Vec3 hmd_V{-0.90, 1.65, -0.80};
        const Vec3 hmd_Q = T_gt.apply(hmd_V);

        std::vector<Vec3> partial_Q;
        for (const auto& mp : sym_room.points) {
            if (mp.pos_V.z < -1.9 || (mp.pos_V.x < -1.9 && mp.pos_V.z < 0.0) ||
                (mp.pos_V.y < 0.05 && mp.pos_V.x < 0.0 && mp.pos_V.z < 0.0)) {
                partial_Q.push_back(T_gt.apply(mp.pos_V));
            }
        }
        SlamAlignOptions bopts;
        BodyProximityAnchor ba;
        ba.valid = true;
        ba.hmd_pos_Q = hmd_Q;
        ba.tracker_centroid_V = trk_V;
        bopts.body_anchors.push_back(ba);

        auto br = align_room_clouds_4dof(partial_Q, sym_room, nullptr, bopts);
        double rot_e = rotation_angle_deg(br.T_Q_Vraw.R(), T_gt.R());
        double pos_e_mm = (br.T_Q_Vraw.t - T_gt.t).norm() * 1000.0;
        std::printf("  [metrics] Body-Constrained Symmetric Room: rot_err=%.4f deg, pos_err=%.3f mm\n", rot_e, pos_e_mm);
        CHECK(br.success, "body-constrained SLAM succeeds on partial view of symmetric room");
        CHECK(passes_body_proximity(br.T_Q_Vraw, bopts.body_anchors), "solution satisfies body proximity");
        CHECK(rot_e < 0.1 && pos_e_mm < 2.0, "body-constrained SLAM disambiguates symmetric room (<0.1 deg, <2 mm)");

        // Reject a 3m-shifted false transform via passes_body_proximity
        RigidTransform T_bad = RigidTransform::from_yaw_translation("Qraw", "Vraw", 4.0 * kDegToRad, {-3.14, 1.50, -3.14});
        CHECK(!passes_body_proximity(T_bad, bopts.body_anchors), "body proximity hard-rejects 3m-shifted ceiling false match");

        // Controller recenter invariance across 10 arbitrary playspace resets
        const RigidTransform T_QP_H{"QP_NATIVE", "H", {0.1, 0.7, 1.2}, Quat::from_yaw_y(1.1)};
        const RigidTransform T_Q0_H{"Qraw", "H", hmd_Q, Quat::from_yaw_y(0.3)};
        const RigidTransform T_Q0_QP = RigidTransform::from_hmd_pair_4dof(T_Q0_H, T_QP_H);
        const RigidTransform T_perm = compute_permanent_room_offset(T_gt, T_Q0_QP);
        double max_rec_err_mm = 0.0;
        for (int k = 0; k < 10; ++k) {
            double rec_yaw = (-160.0 + 35.0 * k) * kDegToRad;
            Vec3 rec_t{0.3 * k - 1.5, 0.0, -0.25 * k + 1.0};
            RigidTransform T_recenter = RigidTransform::from_yaw_translation("Qraw_new", "Qraw", rec_yaw, rec_t);
            RigidTransform T_Qnew_H = T_recenter.compose(T_Q0_H);
            RigidTransform T_Qnew_QP = RigidTransform::from_hmd_pair_4dof(T_Qnew_H, T_QP_H);
            RigidTransform T_Qnew_V = T_Qnew_QP.compose(T_perm);
            T_Qnew_V = RigidTransform::from_yaw_translation("Qraw", "Vraw", T_Qnew_V.yaw_rad(), T_Qnew_V.t);
            Vec3 trk_expected = T_recenter.apply(T_gt.apply(trk_V));
            Vec3 trk_recovered = T_Qnew_V.apply(trk_V);
            max_rec_err_mm = std::max(max_rec_err_mm, (trk_recovered - trk_expected).norm() * 1000.0);
        }
        CHECK(max_rec_err_mm < 1e-6, "controller recenter recovers exact tracker position (<1e-6 mm) across 10 resets");
    }
}

int main() {
    test_ipc_structs_and_driver_from_head();
    test_math_and_stability();
    test_guardrails_and_rollback();
    test_synthetic_fisheye_lut_and_slam_alignment();
    test_core_viewmodel_and_dual_slam_fusion();
    test_native_driver_protocol_and_one_euro();
    test_real_captures_if_present();
    test_ui_localization_and_theme();
    test_broadcast_addrs();

    std::printf("\n=== TRACKERSYNC C++20 TEST SUMMARY: %d passed, %d failed ===\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
