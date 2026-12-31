#pragma once
// Meta Quest Pro (seacliff) Fisheye62 / Fisheye62Lut camera calibration & upright rectification.
// Pure C++20, zero OpenCV runtime dependency.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "core/math_types.hpp"

namespace ts {

enum class UprightRotation {
    Deg0,
    Deg90CW,
    Deg90CCW,
    Deg180,
};

struct Fisheye62Params {
    double f = 0.0;
    double cx = 0.0;
    double cy = 0.0;
    double k[6] = {0, 0, 0, 0, 0, 0};
    double p[2] = {0, 0};
    std::string model = "Fisheye62";
    bool has_lut = false;
    double lut_spacing_px = 0.0;
    int lut_w = 0;
    int lut_h = 0;
    std::vector<float> lut_dx_dy; // column-major (x * lut_h + y) * 2 -> (dx, dy)
};

struct QuestProCameraCalib {
    std::string camera_id;
    std::string sensor_type;
    int width = 1280;
    int height = 1024;
    Fisheye62Params params;
    RigidTransform T_hmd_cam; // H (OpenVR/RUB) <- C (OpenCV raw)
    UprightRotation mounting_rotation = UprightRotation::Deg0;
    double max_valid_theta_rad = 1.5;

    std::pair<int, int> upright_size() const {
        if (mounting_rotation == UprightRotation::Deg90CW || mounting_rotation == UprightRotation::Deg90CCW) {
            return {height, width};
        }
        return {width, height};
    }
};

struct RectifiedUprightFrame {
    std::vector<uint8_t> image;
    int width = 0;
    int height = 0;
    Mat3 K_upright = Mat3::identity();
    RigidTransform T_hmd_cam_upright;
    UprightRotation rotation = UprightRotation::Deg0;
};

// Parse online_calibration.json into map keyed by camera_id ("0", "1", ...).
std::map<std::string, QuestProCameraCalib> load_quest_pro_calibrations(const std::string& json_path);

// Parse online_calibration.json directly from in-memory JSON string.
std::map<std::string, QuestProCameraCalib> parse_quest_pro_calibrations_json(const std::string& json_text);

// Auto-detect in-plane 90-deg rotation aligning OpenCV +Y (down) with HMD -Y (down).
UprightRotation detect_upright_rotation(const RigidTransform& T_hmd_cam);

// Invert Fisheye62Lut residual table once: raw distorted pixel (u_raw, v_raw) -> base Fisheye62 pixel (u_base, v_base).
bool invert_fisheye62_lut(const Fisheye62Params& p, double u_raw, double v_raw, double& u_base_out, double& v_base_out);

// Project 3D OpenCV ray/point to base Fisheye62 pixel (without LUT) and compute exact 2x3 analytical Jacobian d(u_base, v_base)/d(pt_cam).
bool project_fisheye62_base_with_jacobian(
    const Fisheye62Params& p,
    double max_theta,
    const Vec3& pt_cam,
    double& u_base_out,
    double& v_base_out,
    double J_out[2][3]
);

// Project 3D OpenCV ray/point (x, y, z > 0) to raw distorted pixel (u, v).
bool project_fisheye62(const Fisheye62Params& p, double max_theta, const Vec3& pt_cam, double& u_out, double& v_out);

// Unproject raw distorted pixel (u, v) to unit 3D OpenCV ray.
bool unproject_fisheye62(const Fisheye62Params& p, double max_theta, double u, double v, Vec3& ray_out);

// Undistort + rotate a raw grayscale buffer upright (cached remap grid per camera id/size).
RectifiedUprightFrame rectify_and_upright(
    const uint8_t* raw_gray,
    int raw_w,
    int raw_h,
    const QuestProCameraCalib& calib
);

} // namespace ts
