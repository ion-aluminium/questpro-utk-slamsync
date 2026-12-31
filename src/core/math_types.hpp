#pragma once
// Core SI-unit SE(3) and quaternion math:
// - Units: meters (m), radians (rad), float64 (double)
// - Active column-vector convention: p_dst = R_dst_src * p_src + t_dst_src
// - Internal quaternion order: xyzw with canonical hemisphere w >= 0
// - OpenVR world: +X right, +Y up, -Z forward
// - OpenCV camera: +X right, +Y down, +Z forward

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

#include <nlohmann/json.hpp>

namespace ts {

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kRadToDeg = 180.0 / kPi;
inline constexpr double kDegToRad = kPi / 180.0;

struct Vec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(double s) const { return {x * s, y * s, z * s}; }
    Vec3 operator/(double s) const { return {x / s, y / s, z / s}; }
    double dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
    Vec3 cross(const Vec3& o) const {
        return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x};
    }
    double norm2() const { return x * x + y * y + z * z; }
    double norm() const { return std::sqrt(norm2()); }
    Vec3 normalized() const {
        double n = norm();
        return n > 1e-15 ? (*this / n) : Vec3{0.0, 0.0, 0.0};
    }
    double& operator[](size_t i) { return i == 0 ? x : (i == 1 ? y : z); }
    double operator[](size_t i) const { return i == 0 ? x : (i == 1 ? y : z); }
};

struct Quat {
    // Internal canonical order: xyzw with w >= 0
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    double w = 1.0;

    static Quat identity() { return {0.0, 0.0, 0.0, 1.0}; }

    static Quat canonicalize(double x, double y, double z, double w) {
        double n = std::sqrt(x * x + y * y + z * z + w * w);
        if (!std::isfinite(n) || n < 1e-15) return identity();
        x /= n;
        y /= n;
        z /= n;
        w /= n;
        if (w < 0.0 || (w == 0.0 && (z < 0.0 || (z == 0.0 && (y < 0.0 || (y == 0.0 && x < 0.0)))))) {
            x = -x;
            y = -y;
            z = -z;
            w = -w;
        }
        return {x, y, z, w};
    }

    static Quat from_wxyz(double w, double x, double y, double z) {
        return canonicalize(x, y, z, w);
    }

    static Quat from_axis_angle(const Vec3& axis, double angle_rad) {
        Vec3 u = axis.normalized();
        double half = 0.5 * angle_rad;
        double s = std::sin(half);
        return canonicalize(u.x * s, u.y * s, u.z * s, std::cos(half));
    }

    static Quat from_yaw_y(double yaw_rad) {
        return from_axis_angle({0.0, 1.0, 0.0}, yaw_rad);
    }

    std::array<double, 4> to_wxyz() const { return {w, x, y, z}; }
    std::array<double, 4> to_xyzw() const { return {x, y, z, w}; }

    Quat conjugate() const { return {-x, -y, -z, w}; }

    // Shortest-arc hemisphere-aligned midpoint (safe near w == 0 / +/-180 deg).
    static Quat midpoint(const Quat& a, const Quat& b) {
        double dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
        double s = (dot < 0.0) ? -1.0 : 1.0;
        return canonicalize(a.x + s * b.x, a.y + s * b.y, a.z + s * b.z, a.w + s * b.w);
    }

    Quat operator*(const Quat& b) const {
        return canonicalize(
            w * b.x + x * b.w + y * b.z - z * b.y,
            w * b.y - x * b.z + y * b.w + z * b.x,
            w * b.z + x * b.y - y * b.x + z * b.w,
            w * b.w - x * b.x - y * b.y - z * b.z
        );
    }

    Vec3 rotate(const Vec3& v) const {
        Vec3 qv{x, y, z};
        Vec3 t = qv.cross(v) * 2.0;
        return v + t * w + qv.cross(t);
    }
};

struct Mat3 {
    // Row-major 3x3
    std::array<double, 9> m = {1, 0, 0, 0, 1, 0, 0, 0, 1};

    static Mat3 identity() { return Mat3{}; }

    static Mat3 diag(double a, double b, double c) {
        Mat3 r;
        r.m = {a, 0, 0, 0, b, 0, 0, 0, c};
        return r;
    }

    static Mat3 from_yaw_y(double yaw_rad) {
        double c = std::cos(yaw_rad);
        double s = std::sin(yaw_rad);
        Mat3 r;
        r.m = {
            c,  0.0, s,
            0.0, 1.0, 0.0,
            -s, 0.0, c,
        };
        return r;
    }

    static Mat3 from_quat(const Quat& q_in) {
        Quat q = Quat::canonicalize(q_in.x, q_in.y, q_in.z, q_in.w);
        double xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
        double xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
        double wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
        Mat3 r;
        r.m = {
            1.0 - 2.0 * (yy + zz), 2.0 * (xy - wz),       2.0 * (xz + wy),
            2.0 * (xy + wz),       1.0 - 2.0 * (xx + zz), 2.0 * (yz - wx),
            2.0 * (xz - wy),       2.0 * (yz + wx),       1.0 - 2.0 * (xx + yy),
        };
        return r;
    }

    double& operator()(int r, int c) { return m[static_cast<size_t>(r * 3 + c)]; }
    double operator()(int r, int c) const { return m[static_cast<size_t>(r * 3 + c)]; }

    Mat3 transpose() const {
        Mat3 r;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                r(i, j) = (*this)(j, i);
        return r;
    }

    Mat3 operator*(const Mat3& o) const {
        Mat3 r;
        r.m.fill(0.0);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                for (int k = 0; k < 3; ++k)
                    r(i, j) += (*this)(i, k) * o(k, j);
        return r;
    }

    Vec3 operator*(const Vec3& v) const {
        return {
            m[0] * v.x + m[1] * v.y + m[2] * v.z,
            m[3] * v.x + m[4] * v.y + m[5] * v.z,
            m[6] * v.x + m[7] * v.y + m[8] * v.z,
        };
    }

    double trace() const { return m[0] + m[4] + m[8]; }

    double det() const {
        return m[0] * (m[4] * m[8] - m[5] * m[7])
             - m[1] * (m[3] * m[8] - m[5] * m[6])
             + m[2] * (m[3] * m[7] - m[4] * m[6]);
    }

    Vec3 col(int c) const { return {(*this)(0, c), (*this)(1, c), (*this)(2, c)}; }

    Quat to_quat() const {
        double tr = trace();
        double x, y, z, w;
        if (tr > 0.0) {
            double s = std::sqrt(tr + 1.0) * 2.0;
            w = 0.25 * s;
            x = ((*this)(2, 1) - (*this)(1, 2)) / s;
            y = ((*this)(0, 2) - (*this)(2, 0)) / s;
            z = ((*this)(1, 0) - (*this)(0, 1)) / s;
        } else if ((*this)(0, 0) > (*this)(1, 1) && (*this)(0, 0) > (*this)(2, 2)) {
            double s = std::sqrt(1.0 + (*this)(0, 0) - (*this)(1, 1) - (*this)(2, 2)) * 2.0;
            w = ((*this)(2, 1) - (*this)(1, 2)) / s;
            x = 0.25 * s;
            y = ((*this)(0, 1) + (*this)(1, 0)) / s;
            z = ((*this)(0, 2) + (*this)(2, 0)) / s;
        } else if ((*this)(1, 1) > (*this)(2, 2)) {
            double s = std::sqrt(1.0 + (*this)(1, 1) - (*this)(0, 0) - (*this)(2, 2)) * 2.0;
            w = ((*this)(0, 2) - (*this)(2, 0)) / s;
            x = ((*this)(0, 1) + (*this)(1, 0)) / s;
            y = 0.25 * s;
            z = ((*this)(1, 2) + (*this)(2, 1)) / s;
        } else {
            double s = std::sqrt(1.0 + (*this)(2, 2) - (*this)(0, 0) - (*this)(1, 1)) * 2.0;
            w = ((*this)(1, 0) - (*this)(0, 1)) / s;
            x = ((*this)(0, 2) + (*this)(2, 0)) / s;
            y = ((*this)(1, 2) + (*this)(2, 1)) / s;
            z = 0.25 * s;
        }
        return Quat::canonicalize(x, y, z, w);
    }

    // Polar decomposition via iterative Higham Newton step to project near-SO(3) matrix to det=+1 SO(3).
    static Mat3 orthonormalize_so3(const Mat3& A) {
        Mat3 X = A;
        for (int iter = 0; iter < 10; ++iter) {
            double d = X.det();
            if (std::abs(d) < 1e-12) return Mat3::identity();
            // Compute adjugate^T / det = (X^-1)^T
            Mat3 invT;
            invT(0, 0) = (X(1, 1) * X(2, 2) - X(1, 2) * X(2, 1)) / d;
            invT(0, 1) = (X(1, 2) * X(2, 0) - X(1, 0) * X(2, 2)) / d;
            invT(0, 2) = (X(1, 0) * X(2, 1) - X(1, 1) * X(2, 0)) / d;
            invT(1, 0) = (X(0, 2) * X(2, 1) - X(0, 1) * X(2, 2)) / d;
            invT(1, 1) = (X(0, 0) * X(2, 2) - X(0, 2) * X(2, 0)) / d;
            invT(1, 2) = (X(0, 1) * X(2, 0) - X(0, 0) * X(2, 1)) / d;
            invT(2, 0) = (X(0, 1) * X(1, 2) - X(0, 2) * X(1, 1)) / d;
            invT(2, 1) = (X(0, 2) * X(1, 0) - X(0, 0) * X(1, 2)) / d;
            invT(2, 2) = (X(0, 0) * X(1, 1) - X(0, 1) * X(1, 0)) / d;
            double max_diff = 0.0;
            for (size_t i = 0; i < 9; ++i) {
                double next = 0.5 * (X.m[i] + invT.m[i]);
                max_diff = std::max(max_diff, std::abs(next - X.m[i]));
                X.m[i] = next;
            }
            if (max_diff < 1e-12) break;
        }
        if (X.det() < 0.0) {
            for (int r = 0; r < 3; ++r) X(r, 2) = -X(r, 2);
        }
        return X;
    }

    double max_ortho_error() const {
        Mat3 E = transpose() * (*this);
        double err = 0.0;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                err = std::max(err, std::abs(E(i, j) - (i == j ? 1.0 : 0.0)));
        return err;
    }
};

// OpenVR = diag(1, -1, -1) * OpenCV (and its own inverse)
inline Mat3 c_openvr_opencv() { return Mat3::diag(1.0, -1.0, -1.0); }

inline double project_rotation_to_yaw_y(const Mat3& R) {
    // Frobenius-optimal pure +Y rotation projection:
    // maximizes tr(R_y(psi)^T * R) = R11 + (R00 + R22)*cos(psi) + (R02 - R20)*sin(psi).
    return std::atan2(R(0, 2) - R(2, 0), R(0, 0) + R(2, 2));
}

inline double rotation_angle_deg(const Mat3& R_a, const Mat3& R_b) {
    Mat3 rel = R_a.transpose() * R_b;
    double c = std::clamp(0.5 * (rel.trace() - 1.0), -1.0, 1.0);
    return std::acos(c) * kRadToDeg;
}

inline double rotation_tilt_deg(const Mat3& R) {
    Vec3 up = R * Vec3{0.0, 1.0, 0.0};
    double c = std::clamp(up.y, -1.0, 1.0);
    return std::acos(c) * kRadToDeg;
}

struct RigidTransform {
    std::string dst_frame = "Qraw";
    std::string src_frame = "Vraw";
    Vec3 t{};
    Quat q = Quat::identity(); // xyzw, w >= 0

    static RigidTransform identity(std::string dst = "Qraw", std::string src = "Vraw") {
        return {std::move(dst), std::move(src), {}, Quat::identity()};
    }

    static RigidTransform from_Rt(std::string dst, std::string src, const Mat3& R, const Vec3& trans) {
        return {std::move(dst), std::move(src), trans, Mat3::orthonormalize_so3(R).to_quat()};
    }

    static RigidTransform from_yaw_translation(std::string dst, std::string src, double yaw_rad, const Vec3& trans) {
        return {std::move(dst), std::move(src), trans, Quat::from_yaw_y(yaw_rad)};
    }

    Mat3 R() const { return Mat3::from_quat(q); }

    Vec3 apply(const Vec3& p_src) const { return q.rotate(p_src) + t; }

    RigidTransform inverse() const {
        Quat qi = q.conjugate();
        Vec3 ti = qi.rotate(t) * -1.0;
        return {src_frame, dst_frame, ti, qi};
    }

    RigidTransform compose(const RigidTransform& T_src_other) const {
        // T_dst_other = T_dst_src * T_src_other
        Quat qc = q * T_src_other.q;
        Vec3 tc = q.rotate(T_src_other.t) + t;
        return {dst_frame, T_src_other.src_frame, tc, qc};
    }

    double yaw_rad() const { return project_rotation_to_yaw_y(R()); }
    double yaw_deg() const { return yaw_rad() * kRadToDeg; }
    double tilt_deg() const { return rotation_tilt_deg(R()); }

    // Compute gravity-locked 4DoF T_dst_src from matching HMD poses in dst and src frames,
    // Recompute translation t_4dof = t_dst_H - R_y(yaw) * t_src_H after +Y projection.
    static RigidTransform from_hmd_pair_4dof(
        const RigidTransform& T_dst_H,
        const RigidTransform& T_src_H,
        double* tilt_deg_out = nullptr
    ) {
        RigidTransform T_6dof = T_dst_H.compose(T_src_H.inverse());
        if (tilt_deg_out) *tilt_deg_out = T_6dof.tilt_deg();
        double yaw = T_6dof.yaw_rad();
        Vec3 t_4dof = T_dst_H.t - Mat3::from_yaw_y(yaw) * T_src_H.t;
        return from_yaw_translation(T_dst_H.dst_frame, T_src_H.dst_frame, yaw, t_4dof);
    }

    nlohmann::json to_json() const {
        return {
            {"dst_frame", dst_frame},
            {"src_frame", src_frame},
            {"translation_m", {t.x, t.y, t.z}},
            {"rotation_xyzw", {q.x, q.y, q.z, q.w}},
        };
    }

    static RigidTransform from_json(const nlohmann::json& j) {
        RigidTransform tf;
        tf.dst_frame = j.value("dst_frame", "");
        tf.src_frame = j.value("src_frame", "");
        auto tv = j.at("translation_m");
        tf.t = {tv.at(0).get<double>(), tv.at(1).get<double>(), tv.at(2).get<double>()};
        auto qv = j.at("rotation_xyzw");
        tf.q = Quat::canonicalize(
            qv.at(0).get<double>(),
            qv.at(1).get<double>(),
            qv.at(2).get<double>(),
            qv.at(3).get<double>()
        );
        return tf;
    }
};

struct HeadStabilityResult {
    bool is_stable = false;
    double ang_vel_deg_s = 0.0;
    double lin_vel_m_s = 0.0;
};

inline HeadStabilityResult check_head_stability(
    const RigidTransform& T_prev,
    const RigidTransform& T_curr,
    double dt_s,
    double max_ang_vel_deg_s = 15.0,
    double max_lin_vel_m_s = 0.12
) {
    double dt = std::max(dt_s, 1e-6);
    double ang_deg = rotation_angle_deg(T_prev.R(), T_curr.R());
    double lin_m = (T_curr.t - T_prev.t).norm();
    double av = ang_deg / dt;
    double lv = lin_m / dt;
    return {av <= max_ang_vel_deg_s && lv <= max_lin_vel_m_s, av, lv};
}

} // namespace ts
