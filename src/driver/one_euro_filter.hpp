#pragma once
// One-Euro adaptive low-pass filter (Casiez et al., CHI 2012)
// for 3D positions and unit quaternions, tailored for VIVE Ultimate Tracker SLAM poses:
// - Attenuates stationary optical micro-jitter without adding latency during fast motion
// - Automatically resets on tracking loss or VUT SLAM relocalization jump (>0.25 m or >25 deg)

#include <algorithm>
#include <cmath>

#include "core/math_types.hpp"

namespace ts::drv {

struct OneEuroConfig {
    double min_cutoff_hz = 6.0;
    double beta = 0.6;
    double d_cutoff_hz = 1.0;
    double jump_reset_m = 0.25;
    double jump_reset_deg = 25.0;
};

class OneEuroPoseFilter {
public:
    void reset() {
        primed_ = false;
        pos_hat_ = {};
        dpos_hat_ = {};
        rot_hat_ = Quat::identity();
        drot_hat_rad_ = 0.0;
    }

    bool is_primed() const { return primed_; }

    // Filter position and orientation given positive frame delta time dt_s.
    // Returns true if an automatic jump reset occurred.
    bool filter(
        Vec3& pos_inout,
        Quat& rot_inout,
        double dt_s,
        const OneEuroConfig& cfg = {}
    ) {
        rot_inout = Quat::canonicalize(rot_inout.x, rot_inout.y, rot_inout.z, rot_inout.w);
        if (!std::isfinite(dt_s) || dt_s <= 1e-5 || dt_s > 0.25) {
            dt_s = 1.0 / 90.0;
        }
        if (!primed_) {
            pos_hat_ = pos_inout;
            dpos_hat_ = {};
            rot_hat_ = rot_inout;
            drot_hat_rad_ = 0.0;
            primed_ = true;
            return false;
        }

        // Detect sudden VUT SLAM relocalization jump and snap immediately instead of rubber-banding
        double pos_jump = (pos_inout - pos_hat_).norm();
        double dot = rot_hat_.x * rot_inout.x + rot_hat_.y * rot_inout.y +
                     rot_hat_.z * rot_inout.z + rot_hat_.w * rot_inout.w;
        double abs_dot = std::clamp(std::abs(dot), 0.0, 1.0);
        double ang_jump_rad = 2.0 * std::acos(abs_dot);
        double ang_jump_deg = ang_jump_rad * kRadToDeg;

        if (pos_jump > cfg.jump_reset_m || ang_jump_deg > cfg.jump_reset_deg) {
            pos_hat_ = pos_inout;
            dpos_hat_ = {};
            rot_hat_ = rot_inout;
            drot_hat_rad_ = 0.0;
            return true;
        }

        const double min_cut = std::max(0.05, cfg.min_cutoff_hz);
        const double beta = std::max(0.0, cfg.beta);
        const double d_cut = std::max(0.05, cfg.d_cutoff_hz);

        // 1. Position One-Euro filter
        Vec3 dpos = (pos_inout - pos_hat_) * (1.0 / dt_s);
        double a_d = alpha(dt_s, d_cut);
        dpos_hat_ = dpos * a_d + dpos_hat_ * (1.0 - a_d);
        double cut_pos = min_cut + beta * dpos_hat_.norm();
        double a_p = alpha(dt_s, cut_pos);
        pos_hat_ = pos_inout * a_p + pos_hat_ * (1.0 - a_p);

        // 2. Orientation One-Euro filter (hemisphere-aligned SLERP)
        double drot = ang_jump_rad / dt_s;
        drot_hat_rad_ = a_d * drot + (1.0 - a_d) * drot_hat_rad_;
        double cut_rot = min_cut + beta * drot_hat_rad_;
        double a_r = alpha(dt_s, cut_rot);
        rot_hat_ = slerp_shortest(rot_hat_, rot_inout, a_r);

        pos_inout = pos_hat_;
        rot_inout = rot_hat_;
        return false;
    }

private:
    static double alpha(double dt_s, double cutoff_hz) {
        double tau = 1.0 / (2.0 * kPi * cutoff_hz);
        return 1.0 / (1.0 + tau / dt_s);
    }

    static Quat slerp_shortest(const Quat& a, const Quat& b_in, double t) {
        double dot = a.x * b_in.x + a.y * b_in.y + a.z * b_in.z + a.w * b_in.w;
        Quat b = (dot < 0.0) ? Quat{-b_in.x, -b_in.y, -b_in.z, -b_in.w} : b_in;
        dot = std::clamp(std::abs(dot), 0.0, 1.0);
        if (dot > 0.9995) {
            return Quat::canonicalize(
                a.x + t * (b.x - a.x),
                a.y + t * (b.y - a.y),
                a.z + t * (b.z - a.z),
                a.w + t * (b.w - a.w)
            );
        }
        double theta = std::acos(dot);
        double sin_t = std::sin(theta);
        double w0 = std::sin((1.0 - t) * theta) / sin_t;
        double w1 = std::sin(t * theta) / sin_t;
        return Quat::canonicalize(
            w0 * a.x + w1 * b.x,
            w0 * a.y + w1 * b.y,
            w0 * a.z + w1 * b.z,
            w0 * a.w + w1 * b.w
        );
    }

    bool primed_ = false;
    Vec3 pos_hat_{};
    Vec3 dpos_hat_{};
    Quat rot_hat_ = Quat::identity();
    double drot_hat_rad_ = 0.0;
};

} // namespace ts::drv
