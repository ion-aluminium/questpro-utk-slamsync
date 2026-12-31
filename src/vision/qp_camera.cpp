#include "vision/qp_camera.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include <nlohmann/json.hpp>

namespace ts {
namespace {

Mat3 rot_new_old(UprightRotation rot) {
    Mat3 r;
    switch (rot) {
        case UprightRotation::Deg0:
            r.m = {1, 0, 0, 0, 1, 0, 0, 0, 1};
            break;
        case UprightRotation::Deg90CW:
            r.m = {0, -1, 0, 1, 0, 0, 0, 0, 1};
            break;
        case UprightRotation::Deg90CCW:
            r.m = {0, 1, 0, -1, 0, 0, 0, 0, 1};
            break;
        case UprightRotation::Deg180:
            r.m = {-1, 0, 0, 0, -1, 0, 0, 0, 1};
            break;
    }
    return r;
}

double theta_d(double th, const double k[6]) {
    double th2 = th * th;
    double poly = 1.0 + th2 * (k[0] + th2 * (k[1] + th2 * (k[2] + th2 * (k[3] + th2 * (k[4] + th2 * k[5])))));
    return th * poly;
}

double theta_d_deriv(double th, const double k[6]) {
    double th2 = th * th;
    return 1.0 + th2 * (3.0 * k[0] + th2 * (5.0 * k[1] + th2 * (7.0 * k[2] + th2 * (9.0 * k[3] + th2 * (11.0 * k[4] + th2 * 13.0 * k[5])))));
}

double compute_max_valid_theta(const double k[6]) {
    constexpr int N = 2000;
    const double th_max = kPi * 0.99 * 0.5;
    for (int i = 0; i < N; ++i) {
        double th = th_max * static_cast<double>(i) / static_cast<double>(N - 1);
        if (theta_d_deriv(th, k) <= 1e-4) {
            return i <= 1 ? 0.0 : (th_max * static_cast<double>(i - 1) / static_cast<double>(N - 1));
        }
    }
    return th_max;
}

std::vector<uint8_t> base64_decode(const std::string& in) {
    static const int8_t tbl[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    std::vector<uint8_t> out;
    out.reserve((in.size() * 3) / 4);
    int val = 0, valb = -8;
    for (unsigned char c : in) {
        if (c == '=') break;
        int d = tbl[c];
        if (d == -1) continue;
        val = (val << 6) + d;
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

std::pair<double, double> eval_lut_bilinear(const Fisheye62Params& p, double u, double v, bool clamp_border = false) {
    if (!p.has_lut || p.lut_w < 2 || p.lut_h < 2 || p.lut_spacing_px <= 0.0) return {0.0, 0.0};
    if (!std::isfinite(u) || !std::isfinite(v)) return {0.0, 0.0};
    const size_t req_len = static_cast<size_t>(p.lut_w) * static_cast<size_t>(p.lut_h) * 2u;
    if (p.lut_dx_dy.size() < req_len) return {0.0, 0.0};

    double gx = u / p.lut_spacing_px;
    double gy = v / p.lut_spacing_px;
    const double max_gx = static_cast<double>(p.lut_w - 1);
    const double max_gy = static_cast<double>(p.lut_h - 1);
    if (!clamp_border) {
        if (!(gx >= 0.0 && gx <= max_gx && gy >= 0.0 && gy <= max_gy)) return {0.0, 0.0};
    } else {
        // Allow slight extrapolation up to 1.5 grid cells outside LUT border without discontinuous jump to (0,0)
        if (!(gx >= -1.5 && gx <= max_gx + 1.5 && gy >= -1.5 && gy <= max_gy + 1.5)) return {0.0, 0.0};
    }
    gx = std::clamp(gx, 0.0, max_gx - 1e-12);
    gy = std::clamp(gy, 0.0, max_gy - 1e-12);
    int x0 = static_cast<int>(std::floor(gx));
    int y0 = static_cast<int>(std::floor(gy));
    int x1 = std::min(x0 + 1, p.lut_w - 1);
    int y1 = std::min(y0 + 1, p.lut_h - 1);
    double fx = gx - x0;
    double fy = gy - y0;
    auto sample = [&](int y, int x) -> std::pair<double, double> {
        // Quest Pro online_calibration.json LookupTableData is column-major: (x * lut_h + y) * 2
        size_t idx = static_cast<size_t>((x * p.lut_h + y) * 2);
        return {static_cast<double>(p.lut_dx_dy[idx]), static_cast<double>(p.lut_dx_dy[idx + 1])};
    };
    auto v00 = sample(y0, x0);
    auto v10 = sample(y0, x1);
    auto v01 = sample(y1, x0);
    auto v11 = sample(y1, x1);
    double dx = (1 - fx) * (1 - fy) * v00.first + fx * (1 - fy) * v10.first + (1 - fx) * fy * v01.first + fx * fy * v11.first;
    double dy = (1 - fx) * (1 - fy) * v00.second + fx * (1 - fy) * v10.second + (1 - fx) * fy * v01.second + fx * fy * v11.second;
    return {dx, dy};
}

uint64_t hash_lut_payload(const Fisheye62Params& p) {
    uint64_t h = 14695981039346656037ull;
    if (!p.has_lut || p.lut_dx_dy.empty()) return h;
    const auto* bytes = reinterpret_cast<const uint8_t*>(p.lut_dx_dy.data());
    const size_t n = p.lut_dx_dy.size() * sizeof(float);
    for (size_t i = 0; i < n; ++i) {
        h ^= bytes[i];
        h *= 1099511628211ull;
    }
    return h;
}

struct CachedRemap {
    int out_w = 0;
    int out_h = 0;
    Mat3 K_rect = Mat3::identity();
    Mat3 K_upright = Mat3::identity();
    std::vector<float> map_x;
    std::vector<float> map_y;
};

struct RemapCacheKey {
    std::string camera_id;
    int raw_w = 0;
    int raw_h = 0;
    int mounting_rot = 0;
    double f = 0.0;
    double cx = 0.0;
    double cy = 0.0;
    std::array<double, 6> k{};
    std::array<double, 2> p{};
    bool has_lut = false;
    double lut_spacing_px = 0.0;
    double max_valid_theta_rad = 0.0;
    uint64_t lut_hash = 0;

    bool operator<(const RemapCacheKey& o) const {
        return std::tie(camera_id, raw_w, raw_h, mounting_rot, f, cx, cy, k, p, has_lut, lut_spacing_px, max_valid_theta_rad, lut_hash)
             < std::tie(o.camera_id, o.raw_w, o.raw_h, o.mounting_rot, o.f, o.cx, o.cy, o.k, o.p, o.has_lut, o.lut_spacing_px, o.max_valid_theta_rad, o.lut_hash);
    }
};

std::mutex g_remap_mtx;
std::map<RemapCacheKey, std::shared_ptr<const CachedRemap>> g_remap_cache;

} // namespace

UprightRotation detect_upright_rotation(const RigidTransform& T_hmd_cam) {
    Mat3 R = T_hmd_cam.R();
    const Vec3 hmd_down{0.0, -1.0, 0.0};
    UprightRotation best = UprightRotation::Deg0;
    double best_dot = -2.0;
    const UprightRotation cands[] = {
        UprightRotation::Deg0,
        UprightRotation::Deg90CW,
        UprightRotation::Deg90CCW,
        UprightRotation::Deg180,
    };
    for (UprightRotation rot : cands) {
        Mat3 R_old_new = rot_new_old(rot).transpose();
        Vec3 new_y_in_hmd = R * (R_old_new * Vec3{0.0, 1.0, 0.0});
        double d = new_y_in_hmd.dot(hmd_down);
        if (d > best_dot) {
            best_dot = d;
            best = rot;
        }
    }
    return best;
}

std::map<std::string, QuestProCameraCalib> parse_quest_pro_calibrations_json(const std::string& json_text) {
    auto doc = nlohmann::json::parse(json_text);
    std::map<std::string, QuestProCameraCalib> result;
    auto entries = doc.value("CameraCalibration", nlohmann::json::array());
    for (const auto& entry : entries) {
        QuestProCameraCalib c;
        c.camera_id = entry.at("Id").is_string()
            ? entry.at("Id").get<std::string>()
            : std::to_string(entry.at("Id").get<int>());
        c.sensor_type = entry.value("SensorType", "unknown");
        c.width = entry.at("ImageSize").at(0).get<int>();
        c.height = entry.at("ImageSize").at(1).get<int>();

        const auto& proj = entry.at("Projection");
        if (proj.value("Model", "") != "PinholeSymmetric") {
            throw std::runtime_error("Unsupported projection model for cam " + c.camera_id);
        }
        const auto& pc = proj.at("Coefficients");
        c.params.f = pc.at(0).get<double>();
        c.params.cx = pc.at(1).get<double>();
        c.params.cy = pc.at(2).get<double>();

        const auto& dist = entry.at("Distortion");
        c.params.model = dist.value("Model", "");
        if (c.params.model != "Fisheye62" && c.params.model != "Fisheye62Lut") {
            throw std::runtime_error("Unsupported distortion model for cam " + c.camera_id);
        }
        const auto& dc = dist.at("Coefficients");
        if (dc.size() != 8) {
            throw std::runtime_error("Expected 8 Fisheye62 coeffs for cam " + c.camera_id);
        }
        for (int i = 0; i < 6; ++i) c.params.k[i] = dc.at(i).get<double>();
        c.params.p[0] = dc.at(6).get<double>();
        c.params.p[1] = dc.at(7).get<double>();

        if (dist.contains("LookupTableData") && dist.contains("LookupTableSpacingPx") && dist["LookupTableData"].is_string()) {
            double sp = dist["LookupTableSpacingPx"].get<double>();
            auto bytes = base64_decode(dist["LookupTableData"].get<std::string>());
            int gw = static_cast<int>(std::floor(c.width / sp)) + 1;
            int gh = static_cast<int>(std::floor(c.height / sp)) + 1;
            size_t expected = static_cast<size_t>(gw * gh * 2);
            if (sp > 0.0 && bytes.size() == expected * sizeof(float)) {
                c.params.has_lut = true;
                c.params.lut_spacing_px = sp;
                c.params.lut_w = gw;
                c.params.lut_h = gh;
                c.params.lut_dx_dy.resize(expected);
                std::memcpy(c.params.lut_dx_dy.data(), bytes.data(), bytes.size());
            }
        }

        const auto& tm = entry.at("DeviceFromCamera");
        Mat3 R;
        Vec3 t;
        if (tm.size() == 16) {
            for (int r = 0; r < 3; ++r)
                for (int col = 0; col < 3; ++col)
                    R(r, col) = tm.at(r * 4 + col).get<double>();
            t = {tm.at(3).get<double>(), tm.at(7).get<double>(), tm.at(11).get<double>()};
        } else if (tm.size() == 4 && tm.at(0).is_array()) {
            for (int r = 0; r < 3; ++r)
                for (int col = 0; col < 3; ++col)
                    R(r, col) = tm.at(r).at(col).get<double>();
            t = {tm.at(0).at(3).get<double>(), tm.at(1).at(3).get<double>(), tm.at(2).at(3).get<double>()};
        } else {
            throw std::runtime_error("Unsupported DeviceFromCamera matrix shape for cam " + c.camera_id);
        }

        c.T_hmd_cam = RigidTransform::from_Rt("H", "C" + c.camera_id, R, t);
        c.mounting_rotation = detect_upright_rotation(c.T_hmd_cam);
        c.max_valid_theta_rad = compute_max_valid_theta(c.params.k);
        result[c.camera_id] = std::move(c);
    }
    return result;
}

std::map<std::string, QuestProCameraCalib> load_quest_pro_calibrations(const std::string& json_path) {
    std::ifstream ifs(json_path);
    if (!ifs) {
        throw std::runtime_error("Cannot open Quest Pro calibration JSON: " + json_path);
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return parse_quest_pro_calibrations_json(oss.str());
}

bool invert_fisheye62_lut(const Fisheye62Params& p, double u_raw, double v_raw, double& u_base_out, double& v_base_out) {
    if (!std::isfinite(u_raw) || !std::isfinite(v_raw)) return false;
    if (!p.has_lut || p.lut_w < 2 || p.lut_h < 2 || p.lut_spacing_px <= 0.0) {
        u_base_out = u_raw;
        v_base_out = v_raw;
        return true;
    }
    double bu = u_raw, bv = v_raw;
    double prev_res = 1e18;
    double best_res = 1e18;
    double best_u = u_raw, best_v = v_raw;
    for (int it = 0; it < 32; ++it) {
        auto [dx, dy] = eval_lut_bilinear(p, bu, bv, true);
        double ru = (bu + dx) - u_raw;
        double rv = (bv + dy) - v_raw;
        double res = std::max(std::abs(ru), std::abs(rv));
        if (res < best_res) {
            best_res = res;
            best_u = bu;
            best_v = bv;
        }
        if (res < 1e-9) {
            u_base_out = bu;
            v_base_out = bv;
            return true;
        }
        double alpha = (res >= prev_res * 0.95) ? 0.5 : 1.0;
        bu -= alpha * ru;
        bv -= alpha * rv;
        prev_res = res;
    }
    u_base_out = best_u;
    v_base_out = best_v;
    return std::isfinite(best_u) && std::isfinite(best_v) && best_res < 1e-4;
}

bool project_fisheye62_base_with_jacobian(
    const Fisheye62Params& p,
    double max_theta,
    const Vec3& pt_cam,
    double& u_base_out,
    double& v_base_out,
    double J_out[2][3]
) {
    double nxy = std::hypot(pt_cam.x, pt_cam.y);
    double rho2 = nxy * nxy + pt_cam.z * pt_cam.z;
    double nxyz = std::sqrt(rho2);
    if (nxyz < 1e-12) return false;
    if (nxy <= 1e-12 && pt_cam.z <= 0.0) return false;
    double th = std::atan2(nxy, pt_cam.z);
    if (max_theta > 0.0 && th > max_theta) return false;

    double td = theta_d(th, p.k);
    double tdp = theta_d_deriv(th, p.k);
    double ur = 0.0, vr = 0.0;
    double J_ur[2][3] = {};

    if (nxy > 1e-7 * std::abs(pt_cam.z)) {
        double sigma = td / nxy;
        double inv_r2 = 1.0 / (nxy * nxy);
        double alpha = inv_r2 * ((tdp * pt_cam.z) / rho2 - sigma);
        ur = sigma * pt_cam.x;
        vr = sigma * pt_cam.y;
        J_ur[0][0] = sigma + alpha * pt_cam.x * pt_cam.x;
        J_ur[0][1] = alpha * pt_cam.x * pt_cam.y;
        J_ur[0][2] = -(tdp / rho2) * pt_cam.x;
        J_ur[1][0] = alpha * pt_cam.x * pt_cam.y;
        J_ur[1][1] = sigma + alpha * pt_cam.y * pt_cam.y;
        J_ur[1][2] = -(tdp / rho2) * pt_cam.y;
    } else {
        if (pt_cam.z <= 1e-12) return false;
        double inv_z = 1.0 / pt_cam.z;
        double inv_z2 = inv_z * inv_z;
        ur = pt_cam.x * inv_z;
        vr = pt_cam.y * inv_z;
        J_ur[0][0] = inv_z;
        J_ur[0][1] = 0.0;
        J_ur[0][2] = -pt_cam.x * inv_z2;
        J_ur[1][0] = 0.0;
        J_ur[1][1] = inv_z;
        J_ur[1][2] = -pt_cam.y * inv_z2;
    }

    double r2 = ur * ur + vr * vr;
    double xd = ur + (2.0 * ur * ur + r2) * p.p[0] + 2.0 * ur * vr * p.p[1];
    double yd = vr + (2.0 * vr * vr + r2) * p.p[1] + 2.0 * ur * vr * p.p[0];
    u_base_out = p.f * xd + p.cx;
    v_base_out = p.f * yd + p.cy;

    double j00 = p.f * (1.0 + 6.0 * ur * p.p[0] + 2.0 * vr * p.p[1]);
    double j01 = p.f * (2.0 * vr * p.p[0] + 2.0 * ur * p.p[1]);
    double j10 = j01;
    double j11 = p.f * (1.0 + 2.0 * ur * p.p[0] + 6.0 * vr * p.p[1]);
    for (int col = 0; col < 3; ++col) {
        J_out[0][col] = j00 * J_ur[0][col] + j01 * J_ur[1][col];
        J_out[1][col] = j10 * J_ur[0][col] + j11 * J_ur[1][col];
    }
    return std::isfinite(u_base_out) && std::isfinite(v_base_out);
}

bool project_fisheye62(const Fisheye62Params& p, double max_theta, const Vec3& pt_cam, double& u_out, double& v_out) {
    double nxy = std::hypot(pt_cam.x, pt_cam.y);
    double nxyz = std::hypot(nxy, pt_cam.z);
    if (nxyz < 1e-12) return false;
    if (nxy <= 1e-12 && pt_cam.z <= 0.0) return false;
    double th = std::atan2(nxy, pt_cam.z);
    if (max_theta > 0.0 && th > max_theta) return false;
    double td = theta_d(th, p.k);
    double scale = (nxy > 1e-12) ? (td / nxy) : (1.0 / std::max(pt_cam.z, 1e-12));
    double ur = pt_cam.x * scale;
    double vr = pt_cam.y * scale;
    double r2 = ur * ur + vr * vr;
    double xd = ur + (2.0 * ur * ur + r2) * p.p[0] + 2.0 * ur * vr * p.p[1];
    double yd = vr + (2.0 * vr * vr + r2) * p.p[1] + 2.0 * ur * vr * p.p[0];
    u_out = p.f * xd + p.cx;
    v_out = p.f * yd + p.cy;
    if (p.has_lut) {
        auto [dx, dy] = eval_lut_bilinear(p, u_out, v_out);
        u_out += dx;
        v_out += dy;
    }
    return std::isfinite(u_out) && std::isfinite(v_out);
}

bool unproject_fisheye62(const Fisheye62Params& p, double max_theta, double u_in, double v_in, Vec3& ray_out) {
    double u = u_in, v = v_in;
    if (p.has_lut) {
        if (!invert_fisheye62_lut(p, u_in, v_in, u, v)) {
            return false;
        }
    }
    double xd = (u - p.cx) / p.f;
    double yd = (v - p.cy) / p.f;

    // Invert tangential distortion via 2D Newton
    double ur = xd, vr = yd;
    if (std::abs(p.p[0]) > 1e-15 || std::abs(p.p[1]) > 1e-15) {
        for (int it = 0; it < 12; ++it) {
            double r2 = ur * ur + vr * vr;
            double fu = ur + (2.0 * ur * ur + r2) * p.p[0] + 2.0 * ur * vr * p.p[1] - xd;
            double fv = vr + (2.0 * vr * vr + r2) * p.p[1] + 2.0 * ur * vr * p.p[0] - yd;
            if (std::max(std::abs(fu), std::abs(fv)) < 1e-12) break;
            double j00 = 1.0 + 6.0 * ur * p.p[0] + 2.0 * vr * p.p[1];
            double j01 = 2.0 * vr * p.p[0] + 2.0 * ur * p.p[1];
            double j10 = 2.0 * ur * p.p[1] + 2.0 * vr * p.p[0];
            double j11 = 1.0 + 6.0 * vr * p.p[1] + 2.0 * ur * p.p[0];
            double det = j00 * j11 - j01 * j10;
            if (std::abs(det) < 1e-12) return false;
            ur -= (j11 * fu - j01 * fv) / det;
            vr -= (-j10 * fu + j00 * fv) / det;
        }
    }

    double target_td = std::hypot(ur, vr);
    if (target_td < 1e-12) {
        ray_out = {0.0, 0.0, 1.0};
        return true;
    }
    double max_td = theta_d(max_theta, p.k);
    if (target_td > max_td) return false;

    double th = std::min(target_td, max_theta * 0.99);
    for (int it = 0; it < 20; ++it) {
        double f = theta_d(th, p.k) - target_td;
        if (std::abs(f) < 1e-12) break;
        double d = theta_d_deriv(th, p.k);
        if (d <= 1e-6) return false;
        th = std::clamp(th - f / d, 0.0, max_theta);
    }
    if (std::abs(theta_d(th, p.k) - target_td) > 1e-7) return false;
    double sth = std::sin(th);
    double cth = std::cos(th);
    ray_out = {sth * (ur / target_td), sth * (vr / target_td), cth};
    return true;
}

RectifiedUprightFrame rectify_and_upright(
    const uint8_t* raw_gray,
    int raw_w,
    int raw_h,
    const QuestProCameraCalib& calib
) {
    RemapCacheKey key;
    key.camera_id = calib.camera_id;
    key.raw_w = raw_w;
    key.raw_h = raw_h;
    key.mounting_rot = static_cast<int>(calib.mounting_rotation);
    key.f = calib.params.f;
    key.cx = calib.params.cx;
    key.cy = calib.params.cy;
    for (int i = 0; i < 6; ++i) key.k[static_cast<size_t>(i)] = calib.params.k[i];
    key.p[0] = calib.params.p[0];
    key.p[1] = calib.params.p[1];
    key.has_lut = calib.params.has_lut;
    key.lut_spacing_px = calib.params.lut_spacing_px;
    key.max_valid_theta_rad = calib.max_valid_theta_rad;
    key.lut_hash = hash_lut_payload(calib.params);

    std::shared_ptr<const CachedRemap> remap;
    {
        std::lock_guard<std::mutex> lock(g_remap_mtx);
        auto it = g_remap_cache.find(key);
        if (it == g_remap_cache.end()) {
            // Compute upright pinhole K matching the unrotated camera focal length & principal point
            auto built = std::make_shared<CachedRemap>();
            built->out_w = raw_w;
            built->out_h = raw_h;
            built->K_rect.m = {
                calib.params.f, 0.0, (raw_w - 1) * 0.5,
                0.0, calib.params.f, (raw_h - 1) * 0.5,
                0.0, 0.0, 1.0,
            };
            built->K_upright = built->K_rect;
            if (calib.mounting_rotation == UprightRotation::Deg90CW || calib.mounting_rotation == UprightRotation::Deg90CCW) {
                built->out_w = raw_h;
                built->out_h = raw_w;
                built->K_upright.m = {
                    calib.params.f, 0.0, (built->out_w - 1) * 0.5,
                    0.0, calib.params.f, (built->out_h - 1) * 0.5,
                    0.0, 0.0, 1.0,
                };
            }
            built->map_x.assign(static_cast<size_t>(built->out_w * built->out_h), -1.0f);
            built->map_y.assign(static_cast<size_t>(built->out_w * built->out_h), -1.0f);

            Mat3 R_old_new = rot_new_old(calib.mounting_rotation).transpose();
            double f = calib.params.f;
            double cx_out = (built->out_w - 1) * 0.5;
            double cy_out = (built->out_h - 1) * 0.5;
            for (int y = 0; y < built->out_h; ++y) {
                double yn = (y - cy_out) / f;
                for (int x = 0; x < built->out_w; ++x) {
                    double xn = (x - cx_out) / f;
                    Vec3 p_old = R_old_new * Vec3{xn, yn, 1.0};
                    double su = 0.0, sv = 0.0;
                    if (p_old.z > 1e-6 && project_fisheye62(calib.params, calib.max_valid_theta_rad, p_old, su, sv)) {
                        if (su >= 0.0 && su <= raw_w - 1.0 && sv >= 0.0 && sv <= raw_h - 1.0) {
                            size_t idx = static_cast<size_t>(y * built->out_w + x);
                            built->map_x[idx] = static_cast<float>(su);
                            built->map_y[idx] = static_cast<float>(sv);
                        }
                    }
                }
            }
            it = g_remap_cache.emplace(std::move(key), std::move(built)).first;
        }
        remap = it->second;
    }

    RectifiedUprightFrame out;
    out.width = remap->out_w;
    out.height = remap->out_h;
    out.K_upright = remap->K_upright;
    out.rotation = calib.mounting_rotation;
    Mat3 R_hmd_new = calib.T_hmd_cam.R() * rot_new_old(calib.mounting_rotation).transpose();
    out.T_hmd_cam_upright = RigidTransform::from_Rt(calib.T_hmd_cam.dst_frame, calib.T_hmd_cam.src_frame + "_up", R_hmd_new, calib.T_hmd_cam.t);

    out.image.assign(static_cast<size_t>(out.width * out.height), 0);
    for (size_t i = 0; i < out.image.size(); ++i) {
        float sx = remap->map_x[i];
        if (sx < 0.0f) continue;
        float sy = remap->map_y[i];
        int x0 = static_cast<int>(sx);
        int y0 = static_cast<int>(sy);
        int x1 = std::min(x0 + 1, raw_w - 1);
        int y1 = std::min(y0 + 1, raw_h - 1);
        float fx = sx - x0;
        float fy = sy - y0;
        float p00 = static_cast<float>(raw_gray[y0 * raw_w + x0]);
        float p10 = static_cast<float>(raw_gray[y0 * raw_w + x1]);
        float p01 = static_cast<float>(raw_gray[y1 * raw_w + x0]);
        float p11 = static_cast<float>(raw_gray[y1 * raw_w + x1]);
        float val = (1 - fx) * (1 - fy) * p00 + fx * (1 - fy) * p10 + (1 - fx) * fy * p01 + fx * fy * p11;
        out.image[i] = static_cast<uint8_t>(std::clamp(std::lround(val), 0l, 255l));
    }
    return out;
}

} // namespace ts
