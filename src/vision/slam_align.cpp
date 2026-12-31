#include "vision/slam_align.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <utility>

namespace ts {
namespace {

inline uint16_t rd_u16_le(const uint8_t* p) {
    uint16_t v = 0;
    std::memcpy(&v, p, 2);
    return v;
}
inline uint32_t rd_u32_le(const uint8_t* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return v;
}
inline int32_t rd_i32_le(const uint8_t* p) {
    int32_t v = 0;
    std::memcpy(&v, p, 4);
    return v;
}
inline float rd_f32_le(const uint8_t* p) {
    float v = 0.0f;
    std::memcpy(&v, p, 4);
    return v;
}
inline uint16_t rd_u16_be(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}
inline uint32_t rd_u32_be(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}
inline uint64_t rd_u64_be(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | p[i];
    return v;
}
inline float rd_f32_be(const uint8_t* p) {
    uint32_t u = rd_u32_be(p);
    float f = 0.0f;
    std::memcpy(&f, &u, 4);
    return f;
}
inline double rd_f64_be(const uint8_t* p) {
    uint64_t u = rd_u64_be(p);
    double d = 0.0;
    std::memcpy(&d, &u, 8);
    return d;
}

double wrap_angle(double a) {
    while (a > kPi) a -= 2.0 * kPi;
    while (a < -kPi) a += 2.0 * kPi;
    return a;
}

bool solve_4x4(double A[4][4], double b[4], double x[4]) {
    double M[4][5];
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) M[r][c] = A[r][c];
        M[r][4] = b[r];
    }
    for (int col = 0; col < 4; ++col) {
        int piv = col;
        for (int r = col + 1; r < 4; ++r) {
            if (std::abs(M[r][col]) > std::abs(M[piv][col])) piv = r;
        }
        if (std::abs(M[piv][col]) < 1e-12) return false;
        if (piv != col) {
            for (int c = col; c < 5; ++c) std::swap(M[col][c], M[piv][c]);
        }
        for (int r = col + 1; r < 4; ++r) {
            double f = M[r][col] / M[col][col];
            for (int c = col; c < 5; ++c) M[r][c] -= f * M[col][c];
        }
    }
    for (int r = 3; r >= 0; --r) {
        double s = M[r][4];
        for (int c = r + 1; c < 4; ++c) s -= M[r][c] * x[c];
        x[r] = s / M[r][r];
    }
    return true;
}

// ============================================================================
// Minimal zero-dependency read-only SQLite3 B-tree table reader
// ============================================================================

struct SqliteValue {
    enum class Kind { Null, Int, Real, Text, Blob } kind = Kind::Null;
    int64_t i = 0;
    double d = 0.0;
    std::string text;
    std::vector<uint8_t> blob;
};

struct SqliteReader {
    std::vector<uint8_t> buf;
    uint32_t page_size = 0;
    uint32_t usable_size = 0;

    bool open(const std::string& path, std::string& err) {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) {
            err = "Cannot open SQLite database: " + path;
            return false;
        }
        buf.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
        if (buf.size() < 100 || std::memcmp(buf.data(), "SQLite format 3\0", 16) != 0) {
            err = "Not a valid SQLite3 database: " + path;
            return false;
        }
        uint16_t raw_ps = rd_u16_be(&buf[16]);
        page_size = (raw_ps == 1) ? 65536u : static_cast<uint32_t>(raw_ps);
        uint8_t reserved = buf[20];
        if (page_size < 512 || (page_size & (page_size - 1)) != 0 || reserved >= page_size) {
            err = "Invalid SQLite3 page size";
            return false;
        }
        usable_size = page_size - reserved;
        return true;
    }

    static bool read_varint(const uint8_t* p, size_t end, size_t& pos, uint64_t& out) {
        out = 0;
        for (int i = 0; i < 9; ++i) {
            if (pos >= end) return false;
            uint8_t b = p[pos++];
            if (i == 8) {
                out = (out << 8) | b;
                return true;
            }
            out = (out << 7) | (b & 0x7Fu);
            if ((b & 0x80u) == 0) return true;
        }
        return true;
    }

    bool parse_record(const uint8_t* payload, size_t len, std::vector<SqliteValue>& cols) const {
        cols.clear();
        size_t pos = 0;
        uint64_t hdr_len = 0;
        if (!read_varint(payload, len, pos, hdr_len) || hdr_len > len || hdr_len < pos) return false;
        std::vector<uint64_t> stypes;
        while (pos < hdr_len) {
            uint64_t st = 0;
            if (!read_varint(payload, hdr_len, pos, st)) return false;
            stypes.push_back(st);
        }
        size_t body = static_cast<size_t>(hdr_len);
        cols.reserve(stypes.size());
        for (uint64_t st : stypes) {
            SqliteValue v;
            if (st == 0) {
                v.kind = SqliteValue::Kind::Null;
            } else if (st == 8) {
                v.kind = SqliteValue::Kind::Int;
                v.i = 0;
            } else if (st == 9) {
                v.kind = SqliteValue::Kind::Int;
                v.i = 1;
            } else if (st >= 1 && st <= 6) {
                static const size_t kBytes[7] = {0, 1, 2, 3, 4, 6, 8};
                size_t nb = kBytes[st];
                if (body + nb > len) return false;
                uint64_t u = 0;
                for (size_t k = 0; k < nb; ++k) u = (u << 8) | payload[body + k];
                // Sign extend
                if (nb < 8 && (u & (1ull << (nb * 8 - 1)))) {
                    u |= (~0ull << (nb * 8));
                }
                v.kind = SqliteValue::Kind::Int;
                v.i = static_cast<int64_t>(u);
                body += nb;
            } else if (st == 7) {
                if (body + 8 > len) return false;
                v.kind = SqliteValue::Kind::Real;
                v.d = rd_f64_be(payload + body);
                body += 8;
            } else if (st >= 12) {
                size_t nb = static_cast<size_t>((st - 12) / 2);
                if (body + nb > len) return false;
                if ((st & 1u) == 0) {
                    v.kind = SqliteValue::Kind::Blob;
                    v.blob.assign(payload + body, payload + body + nb);
                } else {
                    v.kind = SqliteValue::Kind::Text;
                    v.text.assign(reinterpret_cast<const char*>(payload + body), nb);
                }
                body += nb;
            }
            cols.push_back(std::move(v));
        }
        return true;
    }

    template <typename Fn>
    void scan_table_page(uint32_t page_num, Fn&& on_row, int depth = 0) const {
        if (page_num == 0 || depth > 16) return;
        size_t page_off = static_cast<size_t>(page_num - 1u) * page_size;
        if (page_off + page_size > buf.size()) return;
        size_t hdr_off = (page_num == 1u) ? 100u : 0u;
        if (hdr_off + 12u > usable_size) return;

        const uint8_t* pg = buf.data() + page_off;
        uint8_t ptype = pg[hdr_off];
        uint16_t n_cells = rd_u16_be(pg + hdr_off + 3);

        if (ptype == 0x05) {
            // Interior table B-tree
            uint32_t right_child = rd_u32_be(pg + hdr_off + 8);
            size_t ptr_off = hdr_off + 12;
            for (uint16_t i = 0; i < n_cells; ++i) {
                if (ptr_off + static_cast<size_t>(i) * 2u + 2u > usable_size) break;
                uint16_t coff = rd_u16_be(pg + ptr_off + static_cast<size_t>(i) * 2u);
                if (static_cast<uint32_t>(coff) + 4u > usable_size) continue;
                uint32_t child = rd_u32_be(pg + coff);
                scan_table_page(child, on_row, depth + 1);
            }
            scan_table_page(right_child, on_row, depth + 1);
        } else if (ptype == 0x0d) {
            // Leaf table B-tree
            size_t ptr_off = hdr_off + 8;
            const uint32_t U = usable_size;
            const uint32_t X = U - 35;
            const uint32_t M = ((U - 12) * 32 / 255) - 23;
            std::vector<uint8_t> assembled;
            std::vector<SqliteValue> cols;

            for (uint16_t i = 0; i < n_cells; ++i) {
                if (ptr_off + static_cast<size_t>(i) * 2u + 2u > usable_size) break;
                uint16_t coff = rd_u16_be(pg + ptr_off + static_cast<size_t>(i) * 2u);
                if (static_cast<uint32_t>(coff) >= usable_size) continue;
                size_t pos = coff;
                uint64_t payload_sz = 0, rowid = 0;
                if (!read_varint(pg, usable_size, pos, payload_sz)) continue;
                if (!read_varint(pg, usable_size, pos, rowid)) continue;
                if (payload_sz > 64ull * 1024ull * 1024ull) continue;

                const uint8_t* rec_ptr = nullptr;
                size_t rec_len = static_cast<size_t>(payload_sz);
                if (payload_sz <= X) {
                    if (pos + rec_len > usable_size) continue;
                    rec_ptr = pg + pos;
                } else {
                    uint32_t K = M + static_cast<uint32_t>((payload_sz - M) % (U - 4));
                    uint32_t inline_n = (K <= X) ? K : M;
                    if (pos + inline_n + 4 > usable_size) continue;
                    assembled.clear();
                    assembled.reserve(rec_len);
                    assembled.insert(assembled.end(), pg + pos, pg + pos + inline_n);
                    uint32_t ov = rd_u32_be(pg + pos + inline_n);
                    int ov_guard = 0;
                    while (assembled.size() < rec_len && ov != 0 && ov_guard++ < 4096) {
                        size_t ov_off = static_cast<size_t>(ov - 1u) * page_size;
                        if (ov_off + usable_size > buf.size()) break;
                        const uint8_t* opg = buf.data() + ov_off;
                        ov = rd_u32_be(opg);
                        size_t take = std::min<size_t>(rec_len - assembled.size(), U - 4);
                        assembled.insert(assembled.end(), opg + 4, opg + 4 + take);
                    }
                    if (assembled.size() != rec_len) continue;
                    rec_ptr = assembled.data();
                }

                if (parse_record(rec_ptr, rec_len, cols)) {
                    on_row(static_cast<int64_t>(rowid), cols);
                }
            }
        }
    }
};

// Extract ordered column names from SQLite CREATE TABLE (...) DDL
std::map<std::string, int> parse_create_table_columns(const std::string& sql) {
    std::map<std::string, int> out;
    auto lp = sql.find('(');
    auto rp = sql.rfind(')');
    if (lp == std::string::npos || rp == std::string::npos || rp <= lp + 1) return out;
    std::string body = sql.substr(lp + 1, rp - lp - 1);
    int idx = 0;
    size_t i = 0;
    while (i < body.size()) {
        int paren = 0;
        size_t start = i;
        while (i < body.size() && !(body[i] == ',' && paren == 0)) {
            if (body[i] == '(') paren++;
            else if (body[i] == ')') paren = std::max(0, paren - 1);
            i++;
        }
        std::string item = body.substr(start, i - start);
        if (i < body.size() && body[i] == ',') i++;
        // Trim leading whitespace
        size_t s = 0;
        while (s < item.size() && (item[s] == ' ' || item[s] == '\t' || item[s] == '\n' || item[s] == '\r')) s++;
        if (s >= item.size()) continue;
        // Skip table constraints like PRIMARY KEY(...)
        std::string head = item.substr(s, 11);
        for (char& ch : head) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        if (head.rfind("PRIMARY ", 0) == 0 || head.rfind("UNIQUE", 0) == 0 || head.rfind("FOREIGN", 0) == 0 || head.rfind("CONSTRAINT", 0) == 0) {
            continue;
        }
        size_t e = s;
        if (item[s] == '`' || item[s] == '"' || item[s] == '[') {
            char close = (item[s] == '[') ? ']' : item[s];
            s++;
            e = item.find(close, s);
            if (e == std::string::npos) e = item.size();
        } else {
            while (e < item.size() && item[e] != ' ' && item[e] != '\t' && item[e] != '\n' && item[e] != '\r') e++;
        }
        std::string cname = item.substr(s, e - s);
        if (!cname.empty()) out[cname] = idx++;
    }
    return out;
}

// Minimal rotation aligning unit vector a -> unit vector b
Mat3 rot_from_to(Vec3 a, Vec3 b) {
    a = a.normalized();
    b = b.normalized();
    double c = a.dot(b);
    if (c > 0.999999) return Mat3::identity();
    if (c < -0.999999) return Mat3::from_quat(Quat::from_axis_angle({0.0, 0.0, 1.0}, kPi));
    Vec3 axis = a.cross(b);
    double ang = std::acos(std::clamp(c, -1.0, 1.0));
    return Mat3::from_quat(Quat::from_axis_angle(axis, ang));
}

// Smallest eigenvector of a symmetric 3x3 matrix via Jacobi rotations
int jacobi_smallest_eig(double C[3][3], Vec3& eigvec_out, double& planarity_out) {
    double V[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int it = 0; it < 20; ++it) {
        int p = 0, q = 1;
        double mx = std::abs(C[0][1]);
        if (std::abs(C[0][2]) > mx) { p = 0; q = 2; mx = std::abs(C[0][2]); }
        if (std::abs(C[1][2]) > mx) { p = 1; q = 2; mx = std::abs(C[1][2]); }
        if (mx < 1e-12) break;
        double tau = (C[q][q] - C[p][p]) / (2.0 * C[p][q]);
        double t = (tau >= 0.0 ? 1.0 : -1.0) / (std::abs(tau) + std::sqrt(1.0 + tau * tau));
        double c = 1.0 / std::sqrt(1.0 + t * t);
        double s = t * c;
        double app = C[p][p] - t * C[p][q];
        double aqq = C[q][q] + t * C[p][q];
        C[p][p] = app;
        C[q][q] = aqq;
        C[p][q] = C[q][p] = 0.0;
        for (int r = 0; r < 3; ++r) {
            if (r != p && r != q) {
                double arp = C[r][p], arq = C[r][q];
                C[r][p] = C[p][r] = c * arp - s * arq;
                C[r][q] = C[q][r] = s * arp + c * arq;
            }
            double vrp = V[r][p], vrq = V[r][q];
            V[r][p] = c * vrp - s * vrq;
            V[r][q] = s * vrp + c * vrq;
        }
    }
    int mi = 0;
    if (C[1][1] < C[mi][mi]) mi = 1;
    if (C[2][2] < C[mi][mi]) mi = 2;
    double tr = C[0][0] + C[1][1] + C[2][2];
    planarity_out = (tr > 1e-12) ? (C[mi][mi] / tr) : 1.0;
    eigvec_out = Vec3{V[0][mi], V[1][mi], V[2][mi]}.normalized();
    return mi;
}

Vec3 refine_up_from_walls(const std::vector<Vec3>& norms, Vec3 rough_up) {
    rough_up = rough_up.normalized();
    double C[3][3] = {};
    int cnt = 0;
    for (const auto& n : norms) {
        if (n.norm2() < 0.5) continue;
        if (std::abs(n.dot(rough_up)) < 0.35) {
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c)
                    C[r][c] += n[static_cast<size_t>(r)] * n[static_cast<size_t>(c)];
            cnt++;
        }
    }
    if (cnt < 20) return rough_up;
    Vec3 up{};
    double pl = 0.0;
    jacobi_smallest_eig(C, up, pl);
    if (up.dot(rough_up) < 0.0) up = up * -1.0;
    return up.normalized();
}

float sample_bilinear_u8(const uint8_t* img, int w, int h, double u, double v) {
    int x0 = static_cast<int>(std::floor(u));
    int y0 = static_cast<int>(std::floor(v));
    if (x0 < 0 || y0 < 0 || x0 >= w - 1 || y0 >= h - 1) return -1.0f;
    float fx = static_cast<float>(u - x0);
    float fy = static_cast<float>(v - y0);
    return (1.0f - fx) * (1.0f - fy) * img[y0 * w + x0]
         + fx * (1.0f - fy) * img[y0 * w + x0 + 1]
         + (1.0f - fx) * fy * img[(y0 + 1) * w + x0]
         + fx * fy * img[(y0 + 1) * w + x0 + 1];
}

// Compute Chamfer distance transform from strong edges & Harris corners in a grayscale image
std::vector<float> compute_edge_corner_dt(const uint8_t* img, int w, int h) {
    std::vector<float> ix(static_cast<size_t>(w * h), 0.0f);
    std::vector<float> iy(static_cast<size_t>(w * h), 0.0f);
    for (int y = 1; y < h - 1; ++y) {
        for (int x = 1; x < w - 1; ++x) {
            size_t idx = static_cast<size_t>(y * w + x);
            ix[idx] = 0.5f * (static_cast<float>(img[idx + 1]) - static_cast<float>(img[idx - 1]));
            iy[idx] = 0.5f * (static_cast<float>(img[idx + w]) - static_cast<float>(img[idx - w]));
        }
    }
    std::vector<float> dt(static_cast<size_t>(w * h), 1e5f);
    for (int y = 2; y < h - 2; ++y) {
        for (int x = 2; x < w - 2; ++x) {
            size_t idx = static_cast<size_t>(y * w + x);
            float gmag = std::hypot(ix[idx], iy[idx]);
            if (gmag < 26.0f) continue;
            if (gmag >= 48.0f) {
                dt[idx] = 0.0f;
                continue;
            }
            float sxx = 0.0f, syy = 0.0f, sxy = 0.0f;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    size_t nidx = static_cast<size_t>((y + dy) * w + (x + dx));
                    sxx += ix[nidx] * ix[nidx];
                    syy += iy[nidx] * iy[nidx];
                    sxy += ix[nidx] * iy[nidx];
                }
            }
            float tr = sxx + syy;
            float det = sxx * syy - sxy * sxy;
            if (det - 0.04f * tr * tr > 3500.0f) {
                dt[idx] = 0.0f;
            }
        }
    }
    for (int y = 1; y < h; ++y) {
        for (int x = 1; x < w - 1; ++x) {
            size_t idx = static_cast<size_t>(y * w + x);
            dt[idx] = std::min({
                dt[idx],
                dt[idx - w] + 1.0f,
                dt[idx - 1] + 1.0f,
                dt[idx - w - 1] + 1.414f,
                dt[idx - w + 1] + 1.414f
            });
        }
    }
    for (int y = h - 2; y >= 0; --y) {
        for (int x = w - 2; x >= 1; --x) {
            size_t idx = static_cast<size_t>(y * w + x);
            dt[idx] = std::min({
                dt[idx],
                dt[idx + w] + 1.0f,
                dt[idx + 1] + 1.0f,
                dt[idx + w + 1] + 1.414f,
                dt[idx + w - 1] + 1.414f
            });
        }
    }
    return dt;
}

// Separable box-blur approximation of Gaussian smoothing for coarse-to-fine DT pyramid
std::vector<float> smooth_field(const std::vector<float>& src, int w, int h, int radius) {
    if (radius <= 0) return src;
    std::vector<float> tmp(src.size(), 0.0f);
    std::vector<float> dst(src.size(), 0.0f);
    const float inv = 1.0f / static_cast<float>(2 * radius + 1);
    for (int y = 0; y < h; ++y) {
        float acc = 0.0f;
        for (int k = -radius; k <= radius; ++k) acc += std::min(src[static_cast<size_t>(y * w + std::clamp(k, 0, w - 1))], 40.0f);
        for (int x = 0; x < w; ++x) {
            tmp[static_cast<size_t>(y * w + x)] = acc * inv;
            int x_rem = std::clamp(x - radius, 0, w - 1);
            int x_add = std::clamp(x + radius + 1, 0, w - 1);
            acc += std::min(src[static_cast<size_t>(y * w + x_add)], 40.0f)
                 - std::min(src[static_cast<size_t>(y * w + x_rem)], 40.0f);
        }
    }
    for (int x = 0; x < w; ++x) {
        float acc = 0.0f;
        for (int k = -radius; k <= radius; ++k) acc += tmp[static_cast<size_t>(std::clamp(k, 0, h - 1) * w + x)];
        for (int y = 0; y < h; ++y) {
            dst[static_cast<size_t>(y * w + x)] = acc * inv;
            int y_rem = std::clamp(y - radius, 0, h - 1);
            int y_add = std::clamp(y + radius + 1, 0, h - 1);
            acc += tmp[static_cast<size_t>(y_add * w + x)] - tmp[static_cast<size_t>(y_rem * w + x)];
        }
    }
    return dst;
}

bool sample_dt_grad(const std::vector<float>& dt, int w, int h, double u, double v, double& val, double& du, double& dv) {
    int x0 = static_cast<int>(std::floor(u));
    int y0 = static_cast<int>(std::floor(v));
    if (x0 < 2 || y0 < 2 || x0 >= w - 3 || y0 >= h - 3) return false;
    double fx = u - x0, fy = v - y0;
    auto at = [&](int y, int x) -> double { return static_cast<double>(dt[static_cast<size_t>(y * w + x)]); };
    double v00 = at(y0, x0), v10 = at(y0, x0 + 1), v01 = at(y0 + 1, x0), v11 = at(y0 + 1, x0 + 1);
    val = (1.0 - fx) * (1.0 - fy) * v00 + fx * (1.0 - fy) * v10 + (1.0 - fx) * fy * v01 + fx * fy * v11;
    du = (1.0 - fy) * (v10 - v00) + fy * (v11 - v01);
    dv = (1.0 - fx) * (v01 - v00) + fx * (v11 - v10);
    return true;
}

// Compute 2D XZ bounding-box overlap ratio on occupied 0.25m cells
double compute_xz_overlap_ratio(const std::vector<Vec3>& a_pts, const std::vector<Vec3>& b_pts_in_a) {
    const double cell = 0.25;
    std::set<std::pair<int, int>> ca, cb;
    for (const auto& p : a_pts) {
        ca.insert({static_cast<int>(std::floor(p.x / cell)), static_cast<int>(std::floor(p.z / cell))});
    }
    for (const auto& p : b_pts_in_a) {
        cb.insert({static_cast<int>(std::floor(p.x / cell)), static_cast<int>(std::floor(p.z / cell))});
    }
    if (ca.empty() || cb.empty()) return 0.0;
    int inter = 0;
    for (const auto& k : cb) {
        bool hit = false;
        for (int dx = -1; dx <= 1 && !hit; ++dx)
            for (int dz = -1; dz <= 1 && !hit; ++dz)
                if (ca.count({k.first + dx, k.second + dz})) hit = true;
        if (hit) inter++;
    }
    return static_cast<double>(inter) / static_cast<double>(std::min(ca.size(), cb.size()));
}

} // namespace

bool load_vut_slam_map(const std::string& db_path, VutSlamMap& out, std::string& err_out) {
    out = {};
    out.source_path = db_path;
    SqliteReader reader;
    if (!reader.open(db_path, err_out)) return false;

    uint32_t root_mp_main = 0, root_mp_mat = 0, root_kf_cont = 0;
    std::map<std::string, int> cols_mp_main, cols_mp_mat, cols_kf_cont;

    reader.scan_table_page(1, [&](int64_t, const std::vector<SqliteValue>& cols) {
        if (cols.size() < 5) return;
        if (cols[0].text != "table") return;
        uint32_t rpage = static_cast<uint32_t>(cols[3].i);
        if (cols[1].text == "MapPoint_main") {
            root_mp_main = rpage;
            cols_mp_main = parse_create_table_columns(cols[4].text);
        } else if (cols[1].text == "MapPoint_mat") {
            root_mp_mat = rpage;
            cols_mp_mat = parse_create_table_columns(cols[4].text);
        } else if (cols[1].text == "KeyFrame_container") {
            root_kf_cont = rpage;
            cols_kf_cont = parse_create_table_columns(cols[4].text);
        }
    });

    if (root_mp_main == 0 || root_mp_mat == 0) {
        err_out = "Missing MapPoint_main or MapPoint_mat tables in " + db_path;
        return false;
    }

    auto col_idx = [](const std::map<std::string, int>& m, const std::string& name, int fallback) {
        auto it = m.find(name);
        return (it != m.end()) ? it->second : fallback;
    };

    const int i_mm_dev = col_idx(cols_mp_main, "deviceId", 0);
    const int i_mm_bad = col_idx(cols_mp_main, "mbBad", 6);
    const int i_mm_maxd = col_idx(cols_mp_main, "mfMaxDistance", 10);
    const int i_mm_mind = col_idx(cols_mp_main, "mfMinDistance", 11);
    const int i_mm_id = col_idx(cols_mp_main, "mnId", 16);

    struct MpMeta {
        double min_d = 0.0;
        double max_d = 10.0;
        bool has_pos = false;
        Vec3 pos{};
        Vec3 norm{};
    };
    std::map<std::pair<int64_t, int64_t>, MpMeta> mp_map;

    reader.scan_table_page(root_mp_main, [&](int64_t, const std::vector<SqliteValue>& c) {
        int need = std::max({i_mm_dev, i_mm_bad, i_mm_maxd, i_mm_mind, i_mm_id});
        if (static_cast<int>(c.size()) <= need) return;
        if (c[static_cast<size_t>(i_mm_bad)].i != 0) return;
        MpMeta m;
        m.min_d = (c[static_cast<size_t>(i_mm_mind)].kind == SqliteValue::Kind::Real) ? c[static_cast<size_t>(i_mm_mind)].d : 0.0;
        m.max_d = (c[static_cast<size_t>(i_mm_maxd)].kind == SqliteValue::Kind::Real) ? c[static_cast<size_t>(i_mm_maxd)].d : 10.0;
        mp_map[{c[static_cast<size_t>(i_mm_dev)].i, c[static_cast<size_t>(i_mm_id)].i}] = m;
    });

    const int i_mt_data = col_idx(cols_mp_mat, "data", 1);
    const int i_mt_dev = col_idx(cols_mp_mat, "deviceId", 2);
    const int i_mt_id = col_idx(cols_mp_mat, "mnId", 3);
    const int i_mt_name = col_idx(cols_mp_mat, "name", 4);

    reader.scan_table_page(root_mp_mat, [&](int64_t, const std::vector<SqliteValue>& c) {
        int need = std::max({i_mt_data, i_mt_dev, i_mt_id, i_mt_name});
        if (static_cast<int>(c.size()) <= need) return;
        auto it = mp_map.find({c[static_cast<size_t>(i_mt_dev)].i, c[static_cast<size_t>(i_mt_id)].i});
        if (it == mp_map.end()) return;
        const auto& blob = c[static_cast<size_t>(i_mt_data)].blob;
        if (blob.size() != 12) return;
        Vec3 v{rd_f32_le(blob.data()), rd_f32_le(blob.data() + 4), rd_f32_le(blob.data() + 8)};
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return;
        const std::string& nm = c[static_cast<size_t>(i_mt_name)].text;
        if (nm == "mWorldPos") {
            it->second.pos = v;
            it->second.has_pos = true;
        } else if (nm == "mNormalVector") {
            it->second.norm = v.normalized();
        }
    });

    out.points.reserve(mp_map.size());
    for (const auto& [key, meta] : mp_map) {
        if (!meta.has_pos) continue;
        if (meta.pos.norm() > 8.0) continue;
        out.points.push_back({key.second, meta.pos, meta.norm, meta.min_d, meta.max_d});
    }

    if (root_kf_cont != 0) {
        const int i_kc_data = col_idx(cols_kf_cont, "data", 0);
        const int i_kc_name = col_idx(cols_kf_cont, "name", 4);
        reader.scan_table_page(root_kf_cont, [&](int64_t, const std::vector<SqliteValue>& c) {
            int need = std::max(i_kc_data, i_kc_name);
            if (static_cast<int>(c.size()) <= need) return;
            if (c[static_cast<size_t>(i_kc_name)].text != "mTcw_0") return;
            const auto& blob = c[static_cast<size_t>(i_kc_data)].blob;
            if (blob.size() != 28) return;
            double qx = rd_f32_le(blob.data()), qy = rd_f32_le(blob.data() + 4),
                   qz = rd_f32_le(blob.data() + 8), qw = rd_f32_le(blob.data() + 12);
            Vec3 t{rd_f32_le(blob.data() + 16), rd_f32_le(blob.data() + 20), rd_f32_le(blob.data() + 24)};
            Quat q = Quat::canonicalize(qx, qy, qz, qw);
            Vec3 center = q.conjugate().rotate(t * -1.0);
            if (std::isfinite(center.x) && center.norm() < 12.0) {
                out.kf_centers_V.push_back(center);
            }
        });
    }

    if (out.points.empty()) {
        err_out = "No valid 3D MapPoints found in " + db_path;
        return false;
    }
    return true;
}

bool load_quest_pro_mapdb(const std::string& mapdb_dir, QuestProSlamMap& out, std::string& err_out) {
    namespace fs = std::filesystem;
    out = {};
    out.source_dir = mapdb_dir;
    if (!fs::is_directory(mapdb_dir)) {
        err_out = "Quest Pro mapdb directory not found: " + mapdb_dir;
        return false;
    }

    std::vector<Vec3> raw_pts, raw_kfs;
    Vec3 down_acc{};
    int submaps = 0;

    for (const auto& ent : fs::directory_iterator(mapdb_dir)) {
        std::string name = ent.path().filename().string();
        if (name.rfind("nd_", 0) != 0 || name.size() < 12 || name.substr(name.size() - 11) != "_16.mapdata") continue;
        std::string p16 = ent.path().string();
        std::string p3 = p16.substr(0, p16.size() - 11) + "_3.mapdata";
        std::string p1 = p16.substr(0, p16.size() - 11) + "_1.mapdata";
        if (!fs::is_regular_file(p3)) continue;

        std::ifstream f3(p3, std::ios::binary);
        std::vector<uint8_t> b3((std::istreambuf_iterator<char>(f3)), {});
        int idx = -1;
        for (size_t i = 0; i + 30 <= b3.size(); ++i) {
            if (b3[i] == 0x19 && b3[i + 1] == 0x7d) {
                idx = static_cast<int>(i);
                break;
            }
        }
        if (idx < 0) continue;
        RigidTransform T_node{"QP", "NODE",
            {rd_f32_be(&b3[static_cast<size_t>(idx + 18)]),
             rd_f32_be(&b3[static_cast<size_t>(idx + 22)]),
             rd_f32_be(&b3[static_cast<size_t>(idx + 26)])},
            Quat::canonicalize(
                rd_f32_be(&b3[static_cast<size_t>(idx + 2)]),
                rd_f32_be(&b3[static_cast<size_t>(idx + 6)]),
                rd_f32_be(&b3[static_cast<size_t>(idx + 10)]),
                rd_f32_be(&b3[static_cast<size_t>(idx + 14)]))};
        Mat3 Rn = T_node.R();

        if (fs::is_regular_file(p1)) {
            std::ifstream f1(p1, std::ios::binary);
            std::vector<uint8_t> b1((std::istreambuf_iterator<char>(f1)), {});
            for (size_t i = 0; i + 30 <= b1.size();) {
                if (b1[i] == 0x19 && b1[i + 1] == 0x7d) {
                    double qx = rd_f32_be(&b1[i + 2]), qy = rd_f32_be(&b1[i + 6]),
                           qz = rd_f32_be(&b1[i + 10]), qw = rd_f32_be(&b1[i + 14]);
                    double tx = rd_f32_be(&b1[i + 18]), ty = rd_f32_be(&b1[i + 22]), tz = rd_f32_be(&b1[i + 26]);
                    double qn2 = qx * qx + qy * qy + qz * qz + qw * qw;
                    if (std::abs(qn2 - 1.0) < 0.02 && std::abs(tx) < 10.0 && std::abs(ty) < 10.0 && std::abs(tz) < 10.0) {
                        Mat3 Rk = Mat3::from_quat(Quat::canonicalize(qx, qy, qz, qw));
                        down_acc = down_acc + (Rn * Rk).col(0);
                        raw_kfs.push_back(T_node.apply({tx, ty, tz}));
                        i += 30;
                        continue;
                    }
                }
                i++;
            }
        }

        std::ifstream f16(p16, std::ios::binary);
        std::vector<uint8_t> buf((std::istreambuf_iterator<char>(f16)), {});
        if (buf.size() < 64) continue;
        uint32_t root = rd_u32_le(&buf[0]);
        if (root + 4 > buf.size()) continue;
        int64_t vt_off_i = static_cast<int64_t>(root) - rd_i32_le(&buf[root]);
        if (vt_off_i < 0 || static_cast<size_t>(vt_off_i + 12) > buf.size()) continue;
        uint32_t vt_off = static_cast<uint32_t>(vt_off_i);
        uint16_t vt_len = rd_u16_le(&buf[vt_off]);
        if (vt_len < 12) continue;
        uint16_t f3_off = rd_u16_le(&buf[vt_off + 4 + 3 * 2]);
        if (f3_off == 0) continue;
        uint32_t pos3 = root + f3_off;
        if (pos3 + 4 > buf.size()) continue;
        uint32_t tgt3 = pos3 + rd_u32_le(&buf[pos3]);
        if (tgt3 + 4 > buf.size()) continue;
        uint32_t n3 = rd_u32_le(&buf[tgt3]);
        for (uint32_t k = 0; k < n3; ++k) {
            size_t off = tgt3 + 4 + static_cast<size_t>(k) * 80;
            if (off + 12 > buf.size()) break;
            Vec3 p{rd_f32_le(&buf[off]), rd_f32_le(&buf[off + 4]), rd_f32_le(&buf[off + 8])};
            if (std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && p.norm() < 6.5) {
                raw_pts.push_back(T_node.apply(p));
            }
        }
        submaps++;
    }

    if (raw_pts.empty()) {
        err_out = "No valid Quest Pro mapdb landmarks found in " + mapdb_dir;
        return false;
    }

    Vec3 rough_up = (down_acc.norm() > 1e-6) ? (down_acc * -1.0).normalized() : Vec3{0.0, 1.0, 0.0};
    auto raw_norms = estimate_point_cloud_normals(raw_pts, 0.40, 0.09);
    Vec3 refined_up = refine_up_from_walls(raw_norms, rough_up);
    Mat3 R_level = rot_from_to(refined_up, Vec3{0.0, 1.0, 0.0});

    out.submap_count = submaps;
    out.estimated_up_raw = refined_up;
    out.points_leveled.reserve(raw_pts.size());
    for (const auto& p : raw_pts) out.points_leveled.push_back(R_level * p);
    out.kf_centers_leveled.reserve(raw_kfs.size());
    for (const auto& k : raw_kfs) out.kf_centers_leveled.push_back(R_level * k);
    return true;
}

std::vector<Vec3> extract_headset_stereo_room_points(
    const uint8_t* raw0,
    const uint8_t* raw1,
    int w,
    int h,
    const QuestProCameraCalib& cam0,
    const QuestProCameraCalib& cam1,
    const StereoRoomOptions& opts
) {
    if (!raw0 || !raw1 || w < 32 || h < 32) return {};

    // 1. Harris corner extraction with grid NMS on full raw fisheye FOV
    std::vector<float> ix(static_cast<size_t>(w * h), 0.0f);
    std::vector<float> iy(static_cast<size_t>(w * h), 0.0f);
    for (int y = 1; y < h - 1; ++y) {
        for (int x = 1; x < w - 1; ++x) {
            size_t idx = static_cast<size_t>(y * w + x);
            ix[idx] = 0.5f * (static_cast<float>(raw0[idx + 1]) - static_cast<float>(raw0[idx - 1]));
            iy[idx] = 0.5f * (static_cast<float>(raw0[idx + w]) - static_cast<float>(raw0[idx - w]));
        }
    }

    struct Kp { int x, y; float score; };
    std::vector<Kp> kps;
    const int cell = std::max(8, opts.cell_size_px);
    for (int cy = 16; cy < h - 16; cy += cell) {
        for (int cx = 16; cx < w - 16; cx += cell) {
            float best = 0.0f;
            int bx = -1, by = -1;
            int y1 = std::min(cy + cell, h - 16);
            int x1 = std::min(cx + cell, w - 16);
            for (int y = cy; y < y1; y += 2) {
                for (int x = cx; x < x1; x += 2) {
                    float sxx = 0.0f, syy = 0.0f, sxy = 0.0f;
                    for (int dy = -2; dy <= 2; ++dy) {
                        for (int dx = -2; dx <= 2; ++dx) {
                            size_t nidx = static_cast<size_t>((y + dy) * w + (x + dx));
                            float gx = ix[nidx], gy = iy[nidx];
                            sxx += gx * gx;
                            syy += gy * gy;
                            sxy += gx * gy;
                        }
                    }
                    float tr = sxx + syy;
                    float det = sxx * syy - sxy * sxy;
                    float harris = det - 0.04f * tr * tr;
                    if (harris > best) {
                        best = harris;
                        bx = x;
                        by = y;
                    }
                }
            }
            if (best > 4e4f && bx >= 0) kps.push_back({bx, by, best});
        }
    }
    std::sort(kps.begin(), kps.end(), [](const Kp& a, const Kp& b) { return a.score > b.score; });
    if (static_cast<int>(kps.size()) > opts.max_keypoints) {
        kps.resize(static_cast<size_t>(opts.max_keypoints));
    }

    // 2. Epipolar ZNCC stereo triangulation directly in Fisheye62Lut space
    const RigidTransform T_c1_c0 = cam1.T_hmd_cam.inverse().compose(cam0.T_hmd_cam);
    const Mat3 R10 = T_c1_c0.R();
    const Vec3 t10 = T_c1_c0.t;
    const Mat3 R0_h = cam0.T_hmd_cam.R();
    const Vec3 t0_h = cam0.T_hmd_cam.t;

    const int half = 4; // 9x9 patch
    const int P = (2 * half + 1) * (2 * half + 1);
    const int n_steps = std::clamp(opts.depth_steps, 24, 160);
    const double inv_min = 1.0 / std::max(opts.max_range_m, opts.min_range_m + 0.2);
    const double inv_max = 1.0 / std::max(0.25, opts.min_range_m);

    std::vector<Vec3> pts_hmd;
    pts_hmd.reserve(kps.size() / 2);
    std::vector<float> scores(static_cast<size_t>(n_steps), -1.0f);

    for (const auto& kp : kps) {
        Vec3 ray0{};
        if (!unproject_fisheye62(cam0.params, cam0.max_valid_theta_rad, kp.x, kp.y, ray0)) continue;

        float ref[81];
        float mean0 = 0.0f;
        for (int dy = -half; dy <= half; ++dy) {
            for (int dx = -half; dx <= half; ++dx) {
                float v = static_cast<float>(raw0[(kp.y + dy) * w + (kp.x + dx)]);
                ref[(dy + half) * 9 + (dx + half)] = v;
                mean0 += v;
            }
        }
        mean0 /= static_cast<float>(P);
        float var0 = 0.0f;
        for (int i = 0; i < P; ++i) {
            ref[i] -= mean0;
            var0 += ref[i] * ref[i];
        }
        if (var0 < 2000.0f) continue;
        float inv_std0 = 1.0f / std::sqrt(var0);

        std::fill(scores.begin(), scores.end(), -1.0f);
        float best_zncc = -1.0f;
        int best_s = -1;

        for (int s = 0; s < n_steps; ++s) {
            double inv_d = inv_min + (inv_max - inv_min) * static_cast<double>(s) / static_cast<double>(n_steps - 1);
            double range = 1.0 / inv_d;
            Vec3 pc1 = R10 * (ray0 * range) + t10;
            double u1 = 0.0, v1 = 0.0;
            if (!project_fisheye62(cam1.params, cam1.max_valid_theta_rad, pc1, u1, v1)) continue;
            if (u1 < half + 1 || u1 >= w - half - 2 || v1 < half + 1 || v1 >= h - half - 2) continue;

            float pat[81];
            float mean1 = 0.0f;
            for (int dy = -half; dy <= half; ++dy) {
                for (int dx = -half; dx <= half; ++dx) {
                    float v = sample_bilinear_u8(raw1, w, h, u1 + dx, v1 + dy);
                    pat[(dy + half) * 9 + (dx + half)] = v;
                    mean1 += v;
                }
            }
            mean1 /= static_cast<float>(P);
            float var1 = 0.0f, dot = 0.0f;
            for (int i = 0; i < P; ++i) {
                float d1 = pat[i] - mean1;
                var1 += d1 * d1;
                dot += ref[i] * d1;
            }
            if (var1 < 1200.0f) continue;
            float zncc = dot * inv_std0 / std::sqrt(var1);
            scores[static_cast<size_t>(s)] = zncc;
            if (zncc > best_zncc) {
                best_zncc = zncc;
                best_s = s;
            }
        }

        if (best_s <= 0 || best_s >= n_steps - 1 || best_zncc < opts.min_zncc) continue;
        float second_zncc = -1.0f;
        for (int s = 0; s < n_steps; ++s) {
            if (std::abs(s - best_s) > 3 && scores[static_cast<size_t>(s)] > second_zncc) {
                second_zncc = scores[static_cast<size_t>(s)];
            }
        }
        if (best_zncc - second_zncc < opts.min_uniqueness) continue;

        float sm = scores[static_cast<size_t>(best_s - 1)];
        float s0 = scores[static_cast<size_t>(best_s)];
        float sp = scores[static_cast<size_t>(best_s + 1)];
        double delta = 0.0;
        double denom = static_cast<double>(sm - 2.0f * s0 + sp);
        if (std::abs(denom) > 1e-6) delta = std::clamp(0.5 * static_cast<double>(sm - sp) / denom, -0.5, 0.5);
        double inv_d = inv_min + (inv_max - inv_min) * (static_cast<double>(best_s) + delta) / static_cast<double>(n_steps - 1);
        Vec3 pc0 = ray0 * (1.0 / inv_d);
        pts_hmd.push_back(R0_h * pc0 + t0_h);
    }
    return pts_hmd;
}

std::vector<Vec3> estimate_point_cloud_normals(
    const std::vector<Vec3>& pts,
    double max_radius_m,
    double max_planarity
) {
    std::vector<Vec3> norms(pts.size(), Vec3{0.0, 0.0, 0.0});
    const double r2_max = max_radius_m * max_radius_m;
    std::vector<std::pair<double, size_t>> nn;
    nn.reserve(64);

    for (size_t i = 0; i < pts.size(); ++i) {
        nn.clear();
        for (size_t j = 0; j < pts.size(); ++j) {
            if (i == j) continue;
            double d2 = (pts[j] - pts[i]).norm2();
            if (d2 < r2_max) nn.push_back({d2, j});
        }
        if (nn.size() < 6) continue;
        size_t K = std::min<size_t>(nn.size(), 15);
        std::nth_element(nn.begin(), nn.begin() + static_cast<std::ptrdiff_t>(K), nn.end());
        Vec3 mean{};
        for (size_t k = 0; k < K; ++k) mean = mean + pts[nn[k].second];
        mean = mean / static_cast<double>(K);

        double C[3][3] = {};
        for (size_t k = 0; k < K; ++k) {
            Vec3 d = pts[nn[k].second] - mean;
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c)
                    C[r][c] += d[static_cast<size_t>(r)] * d[static_cast<size_t>(c)];
        }
        Vec3 eig{};
        double planarity = 1.0;
        jacobi_smallest_eig(C, eig, planarity);
        if (planarity < max_planarity) {
            norms[i] = eig;
        }
    }
    return norms;
}

bool passes_body_proximity(
    const RigidTransform& T_Q_Vraw,
    const std::vector<BodyProximityAnchor>& anchors,
    double* max_horiz_m_out,
    double* worst_rel_y_m_out
) {
    if (max_horiz_m_out) *max_horiz_m_out = 0.0;
    if (worst_rel_y_m_out) *worst_rel_y_m_out = 0.0;
    bool any = false;
    double worst_h = 0.0;
    double worst_y_viol = 0.0;
    double worst_y_val = 0.0;
    for (const auto& a : anchors) {
        if (!a.valid) continue;
        any = true;
        Vec3 tr_Q = T_Q_Vraw.apply(a.tracker_centroid_V);
        Vec3 d = tr_Q - a.hmd_pos_Q;
        double h = std::hypot(d.x, d.z);
        if (h > worst_h) worst_h = h;
        double y_viol = 0.0;
        if (d.y < a.min_rel_y_m) y_viol = a.min_rel_y_m - d.y;
        else if (d.y > a.max_rel_y_m) y_viol = d.y - a.max_rel_y_m;
        if (y_viol >= worst_y_viol) {
            worst_y_viol = y_viol;
            worst_y_val = d.y;
        }
        if (h > a.max_horiz_m || d.y < a.min_rel_y_m || d.y > a.max_rel_y_m) {
            if (max_horiz_m_out) *max_horiz_m_out = worst_h;
            if (worst_rel_y_m_out) *worst_rel_y_m_out = d.y;
            return false;
        }
    }
    if (max_horiz_m_out) *max_horiz_m_out = any ? worst_h : 0.0;
    if (worst_rel_y_m_out) *worst_rel_y_m_out = any ? worst_y_val : 0.0;
    return true;
}

SlamAlignResult align_room_clouds_4dof(
    const std::vector<Vec3>& src_pts_Q,
    const VutSlamMap& vut_map,
    const RigidTransform* prior_T_Q_Vraw,
    const SlamAlignOptions& opts,
    const std::string& dst_frame,
    const std::string& src_frame
) {
    SlamAlignResult best;
    best.reason = "insufficient_points";
    best.src_point_count = static_cast<int>(src_pts_Q.size());
    best.vut_point_count = static_cast<int>(vut_map.points.size());
    if (src_pts_Q.size() < 40 || vut_map.points.size() < 40) return best;

    // Extract clean VUT point list
    std::vector<Vec3> vut_pts;
    vut_pts.reserve(vut_map.points.size());
    for (const auto& mp : vut_map.points) {
        if (mp.pos_V.norm() <= opts.max_point_radius_m) vut_pts.push_back(mp.pos_V);
    }
    if (vut_pts.size() < 40) return best;

    // Estimate planar surface normals on both clouds
    auto src_norms = estimate_point_cloud_normals(src_pts_Q, 0.40, 0.09);
    auto vut_norms = estimate_point_cloud_normals(vut_pts, 0.40, 0.09);

    // Compute aggregate physical body-proximity anchor (if worn VUT trackers were observed in Vraw)
    bool has_body_anchor = false;
    Vec3 mean_hmd_Q{}, mean_trk_V{};
    int n_body = 0;
    for (const auto& a : opts.body_anchors) {
        if (!a.valid) continue;
        mean_hmd_Q = mean_hmd_Q + a.hmd_pos_Q;
        mean_trk_V = mean_trk_V + a.tracker_centroid_V;
        n_body++;
    }
    if (n_body > 0) {
        has_body_anchor = true;
        mean_hmd_Q = mean_hmd_Q / static_cast<double>(n_body);
        mean_trk_V = mean_trk_V / static_cast<double>(n_body);
    }

    // Helper: refine a 4DoF seed via GNC-TLS Point-to-Plane + Point-to-Point ICP and score it
    auto refine_and_score = [&](double yaw_init, Vec3 t_init, bool do_y_hist) -> SlamAlignResult {
        double yaw = wrap_angle(yaw_init);
        Vec3 t = t_init;

        if (do_y_hist) {
            Mat3 R = Mat3::from_yaw_y(yaw);
            std::vector<double> dys;
            dys.reserve(vut_pts.size());
            for (const auto& vp : vut_pts) {
                Vec3 p = R * vp + Vec3{t.x, 0.0, t.z};
                double bd = 0.22 * 0.22;
                int bi = -1;
                for (size_t qi = 0; qi < src_pts_Q.size(); ++qi) {
                    double dx = p.x - src_pts_Q[qi].x;
                    double dz = p.z - src_pts_Q[qi].z;
                    double d2 = dx * dx + dz * dz;
                    if (d2 < bd) { bd = d2; bi = static_cast<int>(qi); }
                }
                if (bi >= 0) dys.push_back(src_pts_Q[static_cast<size_t>(bi)].y - vp.y);
            }
            double y_lo = -2.5, y_hi = 2.5;
            if (has_body_anchor) {
                double base_ty = mean_hmd_Q.y - mean_trk_V.y;
                y_lo = base_ty - 2.00;
                y_hi = base_ty + 0.22;
                t.y = std::clamp(t.y, y_lo, y_hi);
            }
            if (dys.size() >= 10) {
                double best_sc = -1.0, best_ty = t.y;
                for (double cty = y_lo; cty <= y_hi + 1e-6; cty += 0.04) {
                    double sc = 0.0;
                    for (double dy : dys) {
                        double e = std::abs(dy - cty);
                        if (e < 0.14) sc += 1.0 - e / 0.14;
                    }
                    if (sc > best_sc) { best_sc = sc; best_ty = cty; }
                }
                t.y = best_ty;
            }
        }

        // GNC-TLS 4DoF ICP (graduated Cauchy scale)
        for (double scale : {0.35, 0.18, 0.10, 0.05}) {
            const double gate2 = (scale * 3.0) * (scale * 3.0);
            for (int it = 0; it < 12; ++it) {
                Mat3 R = Mat3::from_yaw_y(yaw);
                double cy = std::cos(yaw), sy = std::sin(yaw);
                double H[4][4] = {}, g[4] = {};
                int used = 0;

                for (size_t vi = 0; vi < vut_pts.size(); ++vi) {
                    Vec3 p = R * vut_pts[vi] + t;
                    double bd = gate2;
                    int bi = -1;
                    for (size_t qi = 0; qi < src_pts_Q.size(); ++qi) {
                        double d2 = (p - src_pts_Q[qi]).norm2();
                        if (d2 < bd) { bd = d2; bi = static_cast<int>(qi); }
                    }
                    if (bi < 0) continue;
                    Vec3 diff = p - src_pts_Q[static_cast<size_t>(bi)];
                    Vec3 dp{-sy * vut_pts[vi].x + cy * vut_pts[vi].z, 0.0, -cy * vut_pts[vi].x - sy * vut_pts[vi].z};
                    const Vec3& n_src = src_norms[static_cast<size_t>(bi)];
                    if (n_src.norm2() > 0.5) {
                        double r = diff.dot(n_src);
                        double w = 1.0 / (1.0 + (r / scale) * (r / scale));
                        double J[4] = {dp.dot(n_src), n_src.x, n_src.y, n_src.z};
                        for (int a = 0; a < 4; ++a) {
                            g[a] -= w * J[a] * r;
                            for (int b = 0; b < 4; ++b) H[a][b] += w * J[a] * J[b];
                        }
                        // Light isotropic point-to-point stabilizer along tangent plane
                        double w_iso = 0.15 / (1.0 + (diff.norm() / scale) * (diff.norm() / scale));
                        double J3[3][4] = {{dp.x, 1, 0, 0}, {0, 0, 1, 0}, {dp.z, 0, 0, 1}};
                        double rv[3] = {diff.x, diff.y, diff.z};
                        for (int row = 0; row < 3; ++row)
                            for (int a = 0; a < 4; ++a) {
                                g[a] -= w_iso * J3[row][a] * rv[row];
                                for (int b = 0; b < 4; ++b) H[a][b] += w_iso * J3[row][a] * J3[row][b];
                            }
                        used++;
                    } else {
                        double r = diff.norm();
                        double w = 0.35 / (1.0 + (r / scale) * (r / scale));
                        double J3[3][4] = {{dp.x, 1, 0, 0}, {0, 0, 1, 0}, {dp.z, 0, 0, 1}};
                        double rv[3] = {diff.x, diff.y, diff.z};
                        for (int row = 0; row < 3; ++row)
                            for (int a = 0; a < 4; ++a) {
                                g[a] -= w * J3[row][a] * rv[row];
                                for (int b = 0; b < 4; ++b) H[a][b] += w * J3[row][a] * J3[row][b];
                            }
                        used++;
                    }
                }
                if (used < 15) break;
                for (int a = 0; a < 4; ++a) H[a][a] += 1e-3 * std::max(H[a][a], 1.0);
                double step[4] = {};
                if (!solve_4x4(H, g, step)) break;
                yaw = wrap_angle(yaw + std::clamp(step[0], -0.20, 0.20));
                t = t + Vec3{std::clamp(step[1], -0.25, 0.25), std::clamp(step[2], -0.25, 0.25), std::clamp(step[3], -0.25, 0.25)};
                if (std::abs(step[0]) < 1e-5 && Vec3{step[1], step[2], step[3]}.norm() < 1e-4) break;
            }
        }

        // Evaluate quality metrics + free-space violations
        SlamAlignResult res;
        res.src_point_count = static_cast<int>(src_pts_Q.size());
        res.vut_point_count = static_cast<int>(vut_pts.size());
        res.yaw_rad = yaw;
        res.T_Q_Vraw = RigidTransform::from_yaw_translation(dst_frame, src_frame, yaw, t);
        Mat3 R = Mat3::from_yaw_y(yaw);

        int p2pl_in = 0, p2pl_cand = 0, p2p_10 = 0;
        std::vector<double> p2pl_errs;
        std::vector<Vec3> vut_in_Q;
        vut_in_Q.reserve(vut_pts.size());

        for (size_t vi = 0; vi < vut_pts.size(); ++vi) {
            Vec3 p = R * vut_pts[vi] + t;
            vut_in_Q.push_back(p);
            double bd = 1e9;
            int bi = -1;
            for (size_t qi = 0; qi < src_pts_Q.size(); ++qi) {
                double d2 = (p - src_pts_Q[qi]).norm2();
                if (d2 < bd) { bd = d2; bi = static_cast<int>(qi); }
            }
            if (bi < 0) continue;
            double d = std::sqrt(bd);
            if (d < 0.10) p2p_10++;
            if (src_norms[static_cast<size_t>(bi)].norm2() > 0.5 && d < 0.35) {
                double ep = std::abs((p - src_pts_Q[static_cast<size_t>(bi)]).dot(src_norms[static_cast<size_t>(bi)]));
                p2pl_errs.push_back(ep);
                p2pl_cand++;
                if (ep <= opts.p2plane_inlier_thresh_m) p2pl_in++;
            } else if (d <= opts.p2plane_inlier_thresh_m) {
                p2pl_errs.push_back(d);
                p2pl_cand++;
                p2pl_in++;
            }
        }

        // Free-space check: VUT KeyFrame camera centers should not sit inside dense Quest wall points (< 0.15 m)
        int fs_viol = 0;
        if (opts.use_free_space_scoring && !vut_map.kf_centers_V.empty()) {
            for (const auto& kf : vut_map.kf_centers_V) {
                Vec3 kq = R * kf + t;
                int near_wall = 0;
                for (size_t qi = 0; qi < src_pts_Q.size(); ++qi) {
                    if ((kq - src_pts_Q[qi]).norm2() < 0.15 * 0.15) near_wall++;
                }
                if (near_wall >= 3) fs_viol++;
            }
        }

        std::sort(p2pl_errs.begin(), p2pl_errs.end());
        res.median_p2plane_m = p2pl_errs.empty() ? 9.9 : p2pl_errs[p2pl_errs.size() / 2];
        double local_inlier_ratio = (p2pl_cand > 0) ? (static_cast<double>(p2pl_in) / static_cast<double>(p2pl_cand)) : 0.0;
        double global_cov_ratio = static_cast<double>(p2pl_in) /
            static_cast<double>(std::max<size_t>(1, std::min(src_pts_Q.size(), vut_pts.size())));
        res.p2plane_inlier_ratio = 0.5 * local_inlier_ratio + 0.5 * std::min(1.0, global_cov_ratio);
        res.p2p_10cm_ratio = static_cast<double>(p2p_10) / static_cast<double>(vut_pts.size());
        res.matched_landmarks = p2pl_in;
        res.free_space_violations = fs_viol;
        res.overlap_ratio = compute_xz_overlap_ratio(src_pts_Q, vut_in_Q);
        double fs_pen = (vut_map.kf_centers_V.empty())
            ? 1.0
            : std::clamp(1.0 - static_cast<double>(fs_viol) / static_cast<double>(vut_map.kf_centers_V.size()), 0.2, 1.0);
        double body_bonus = 1.0;
        bool body_ok = true;
        if (has_body_anchor) {
            double max_h = 0.0, rel_y = 0.0;
            body_ok = passes_body_proximity(res.T_Q_Vraw, opts.body_anchors, &max_h, &rel_y);
            body_bonus = std::exp(-(max_h * max_h) / (2.0 * 0.55 * 0.55));
        }
        res.visual_confidence = std::clamp(
            (0.5 * res.p2plane_inlier_ratio + 0.5 * std::min(1.0, res.p2p_10cm_ratio * 2.5)) * fs_pen * (0.75 + 0.25 * body_bonus),
            0.0, 1.0);
        res.success = body_ok && (p2pl_in >= 25 && res.median_p2plane_m <= 0.12);
        res.reason = !body_ok ? "violates_body_proximity" : (res.success ? "aligned" : "low_geometric_overlap");
        return res;
    };

    // 1. If a prior is provided, validate & refine it first
    if (prior_T_Q_Vraw != nullptr) {
        auto r_prior = refine_and_score(prior_T_Q_Vraw->yaw_rad(), prior_T_Q_Vraw->t, false);
        if (r_prior.success && r_prior.p2plane_inlier_ratio >= 0.45 && r_prior.median_p2plane_m <= 0.06) {
            return r_prior;
        }
        if (r_prior.success) best = r_prior;
    }

    // 2. Global 360-deg 2D-XZ Wall Distance-Field Search
    const double cell = std::max(0.04, opts.wall_grid_cell_m);
    double min_x = 1e9, max_x = -1e9, min_z = 1e9, max_z = -1e9;
    for (const auto& p : src_pts_Q) {
        min_x = std::min(min_x, p.x); max_x = std::max(max_x, p.x);
        min_z = std::min(min_z, p.z); max_z = std::max(max_z, p.z);
    }
    const double pad = 1.5;
    min_x -= pad; max_x += pad; min_z -= pad; max_z += pad;
    const int gx_n = std::clamp(static_cast<int>(std::ceil((max_x - min_x) / cell)), 32, 260);
    const int gz_n = std::clamp(static_cast<int>(std::ceil((max_z - min_z) / cell)), 32, 260);

    std::vector<float> dt_xz(static_cast<size_t>(gx_n * gz_n), 100.0f);
    int src_wall_cnt = 0;
    for (size_t i = 0; i < src_pts_Q.size(); ++i) {
        if (src_norms[i].norm2() > 0.5 && std::abs(src_norms[i].y) < 0.30) {
            int gx = static_cast<int>(std::floor((src_pts_Q[i].x - min_x) / cell));
            int gz = static_cast<int>(std::floor((src_pts_Q[i].z - min_z) / cell));
            if (gx >= 0 && gx < gx_n && gz >= 0 && gz < gz_n) {
                dt_xz[static_cast<size_t>(gz * gx_n + gx)] = 0.0f;
                src_wall_cnt++;
            }
        }
    }
    if (src_wall_cnt < 30) {
        for (const auto& p : src_pts_Q) {
            int gx = static_cast<int>(std::floor((p.x - min_x) / cell));
            int gz = static_cast<int>(std::floor((p.z - min_z) / cell));
            if (gx >= 0 && gx < gx_n && gz >= 0 && gz < gz_n) dt_xz[static_cast<size_t>(gz * gx_n + gx)] = 0.0f;
        }
    }
    for (int z = 1; z < gz_n; ++z) {
        for (int x = 1; x < gx_n - 1; ++x) {
            size_t idx = static_cast<size_t>(z * gx_n + x);
            dt_xz[idx] = std::min({
                dt_xz[idx],
                dt_xz[idx - gx_n] + static_cast<float>(cell),
                dt_xz[idx - 1] + static_cast<float>(cell),
                dt_xz[idx - gx_n - 1] + static_cast<float>(cell * 1.414),
                dt_xz[idx - gx_n + 1] + static_cast<float>(cell * 1.414)
            });
        }
    }
    for (int z = gz_n - 2; z >= 0; --z) {
        for (int x = gx_n - 2; x >= 1; --x) {
            size_t idx = static_cast<size_t>(z * gx_n + x);
            dt_xz[idx] = std::min({
                dt_xz[idx],
                dt_xz[idx + gx_n] + static_cast<float>(cell),
                dt_xz[idx + 1] + static_cast<float>(cell),
                dt_xz[idx + gx_n + 1] + static_cast<float>(cell * 1.414),
                dt_xz[idx + gx_n - 1] + static_cast<float>(cell * 1.414)
            });
        }
    }

    std::vector<Vec3> vut_wall;
    for (size_t i = 0; i < vut_pts.size(); ++i) {
        if (vut_norms[i].norm2() > 0.5 && std::abs(vut_norms[i].y) < 0.30) vut_wall.push_back(vut_pts[i]);
    }
    if (vut_wall.size() < 40) vut_wall = vut_pts;

    Vec3 src_c{}, vut_c{};
    for (const auto& p : src_pts_Q) src_c = src_c + p;
    src_c = src_c / static_cast<double>(src_pts_Q.size());
    for (const auto& p : vut_pts) vut_c = vut_c + p;
    vut_c = vut_c / static_cast<double>(vut_pts.size());

    struct Cand { double score; double ydeg; double tx; double ty; double tz; };
    std::vector<Cand> cands;
    const int ystep = std::clamp(opts.yaw_step_deg, 1, 10);
    // When worn tracker body anchors are available, anchor the 2D-XZ translation sweep directly
    // around (mean_hmd_Q - R_y(yaw) * mean_trk_V) within the physical human-body envelope (+/-0.90 m, 0.09 m grid).
    // This eliminates false multi-meter room shifts when the user looks mostly at one wall/corner!
    const double sweep_span = has_body_anchor ? 0.90 : 2.20;
    const double sweep_step = has_body_anchor ? 0.09 : 0.18;
    const double default_ty = has_body_anchor
        ? std::clamp(src_c.y - vut_c.y, mean_hmd_Q.y - mean_trk_V.y - 1.95, mean_hmd_Q.y - mean_trk_V.y + 0.20)
        : (src_c.y - vut_c.y);

    for (int yd = 0; yd < 360; yd += ystep) {
        double y = yd * kDegToRad;
        double c = std::cos(y), s = std::sin(y);
        double tx0 = has_body_anchor
            ? (mean_hmd_Q.x - (c * mean_trk_V.x + s * mean_trk_V.z))
            : (src_c.x - (c * vut_c.x + s * vut_c.z));
        double tz0 = has_body_anchor
            ? (mean_hmd_Q.z - (-s * mean_trk_V.x + c * mean_trk_V.z))
            : (src_c.z - (-s * vut_c.x + c * vut_c.z));
        double bsc = -1.0, btx = tx0, btz = tz0;
        for (double dx = -sweep_span; dx <= sweep_span + 1e-4; dx += sweep_step) {
            for (double dz = -sweep_span; dz <= sweep_span + 1e-4; dz += sweep_step) {
                double sc = 0.0, tx = tx0 + dx, tz = tz0 + dz;
                for (size_t i = 0; i < vut_wall.size(); ++i) {
                    double px = c * vut_wall[i].x + s * vut_wall[i].z + tx;
                    double pz = -s * vut_wall[i].x + c * vut_wall[i].z + tz;
                    int gx = static_cast<int>(std::floor((px - min_x) / cell));
                    int gz = static_cast<int>(std::floor((pz - min_z) / cell));
                    if (gx >= 0 && gx < gx_n && gz >= 0 && gz < gz_n) {
                        float d = dt_xz[static_cast<size_t>(gz * gx_n + gx)];
                        if (d < 0.22f) sc += 1.0 / (1.0 + (d / cell) * (d / cell));
                    }
                }
                if (has_body_anchor) {
                    double r2 = dx * dx + dz * dz;
                    sc *= (0.85 + 0.15 * std::exp(-r2 / (2.0 * 0.55 * 0.55)));
                }
                if (sc > bsc) { bsc = sc; btx = tx; btz = tz; }
            }
        }
        cands.push_back({bsc, static_cast<double>(yd), btx, default_ty, btz});
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });

    std::vector<Cand> peaks;
    for (const auto& cd : cands) {
        bool sep = true;
        for (const auto& pk : peaks) {
            double dy = std::abs(cd.ydeg - pk.ydeg);
            if (dy > 180.0) dy = 360.0 - dy;
            if (dy < 15.0) { sep = false; break; }
        }
        if (sep) peaks.push_back(cd);
        if (static_cast<int>(peaks.size()) >= opts.max_hypotheses) break;
    }

    auto score_result = [](const SlamAlignResult& r) {
        if (!r.success) return -1e9;
        return r.visual_confidence * 100.0 + r.p2p_10cm_ratio * 30.0 - r.median_p2plane_m * 50.0;
    };
    double best_composite = best.success ? score_result(best) : -1e9;
    for (const auto& pk : peaks) {
        auto r = refine_and_score(pk.ydeg * kDegToRad, {pk.tx, pk.ty, pk.tz}, true);
        if (!r.success) continue;
        double sc = score_result(r);
        if (sc > best_composite) {
            best_composite = sc;
            best = std::move(r);
        }
    }
    return best;
}

SlamAlignResult refine_with_headset_images_4dof(
    const std::vector<HeadsetImageFrame>& frames,
    const QuestProCameraCalib& cam0,
    const QuestProCameraCalib& cam1,
    const VutSlamMap& vut_map,
    const RigidTransform& init_T_Q_Vraw,
    const SlamAlignOptions& opts,
    const std::string& dst_frame,
    const std::string& src_frame
) {
    // Pool all stereo room 3D points across headset frames
    std::vector<Vec3> room_pts_Q;
    for (const auto& f : frames) {
        room_pts_Q.insert(room_pts_Q.end(), f.stereo_room_pts_Q.begin(), f.stereo_room_pts_Q.end());
    }
    auto room_norms = estimate_point_cloud_normals(room_pts_Q, 0.40, 0.09);

    // Precompute base edge/corner DT for every headset frame that has valid raw images
    struct FrameDT {
        const HeadsetImageFrame* f = nullptr;
        RigidTransform T_c0_Q;
        RigidTransform T_c1_Q;
        Vec3 cam0_Q{};
        Vec3 cam1_Q{};
        std::vector<float> dt0_base, dt1_base;
        std::vector<float> dt0_cur, dt1_cur;
    };
    std::vector<FrameDT> fdts;
    for (const auto& f : frames) {
        size_t need = static_cast<size_t>(std::max(0, f.width)) * static_cast<size_t>(std::max(0, f.height));
        if (need == 0 || f.cam0.size() < need || f.cam1.size() < need) continue;
        FrameDT fd;
        fd.f = &f;
        fd.T_c0_Q = cam0.T_hmd_cam.inverse().compose(f.raw_hmd.inverse());
        fd.T_c1_Q = cam1.T_hmd_cam.inverse().compose(f.raw_hmd.inverse());
        fd.cam0_Q = f.raw_hmd.apply(cam0.T_hmd_cam.t);
        fd.cam1_Q = f.raw_hmd.apply(cam1.T_hmd_cam.t);
        fd.dt0_base = compute_edge_corner_dt(f.cam0.data(), f.width, f.height);
        fd.dt1_base = compute_edge_corner_dt(f.cam1.data(), f.width, f.height);
        fdts.push_back(std::move(fd));
    }

    double yaw = init_T_Q_Vraw.yaw_rad();
    Vec3 t = init_T_Q_Vraw.t;

    // Multi-scale coarse-to-fine joint 4DoF optimization:
    // blur radius 8px -> 3px -> 0px expands visual lock basin of attraction while 3D walls anchor depth!
    const int blur_levels[3] = {8, 3, 0};
    const double p2pl_scales[3] = {0.16, 0.09, 0.05};
    const double edge_w = std::clamp(opts.edge_dt_weight, 0.0, 2.0);

    for (int lvl = 0; lvl < 3; ++lvl) {
        for (auto& fd : fdts) {
            fd.dt0_cur = smooth_field(fd.dt0_base, fd.f->width, fd.f->height, blur_levels[lvl]);
            fd.dt1_cur = smooth_field(fd.dt1_base, fd.f->width, fd.f->height, blur_levels[lvl]);
        }
        double scale3d = p2pl_scales[lvl];
        double huber_px = (lvl == 0) ? 8.0 : ((lvl == 1) ? 4.5 : 2.5);
        double lambda = 1e-2;

        for (int it = 0; it < 15; ++it) {
            Mat3 R = Mat3::from_yaw_y(yaw);
            double cy = std::cos(yaw), sy = std::sin(yaw);
            RigidTransform T_cur = RigidTransform::from_yaw_translation(dst_frame, src_frame, yaw, t);
            RigidTransform T_cur_inv = T_cur.inverse();

            double H[4][4] = {}, g[4] = {};
            int n_terms = 0;

            // Term 1: 3D stereo room-cloud Point-to-Plane structural anchor
            if (room_pts_Q.size() >= 30) {
                const double gate2 = (scale3d * 3.0) * (scale3d * 3.0);
                for (const auto& mp : vut_map.points) {
                    Vec3 p = R * mp.pos_V + t;
                    double bd = gate2;
                    int bi = -1;
                    for (size_t qi = 0; qi < room_pts_Q.size(); ++qi) {
                        double d2 = (p - room_pts_Q[qi]).norm2();
                        if (d2 < bd) { bd = d2; bi = static_cast<int>(qi); }
                    }
                    if (bi < 0) continue;
                    Vec3 diff = p - room_pts_Q[static_cast<size_t>(bi)];
                    Vec3 dp{-sy * mp.pos_V.x + cy * mp.pos_V.z, 0.0, -cy * mp.pos_V.x - sy * mp.pos_V.z};
                    // Scale meters into roughly comparable dimensionless residual units (1/0.02m = 50)
                    const double s_m = 50.0;
                    const Vec3& n_src = room_norms[static_cast<size_t>(bi)];
                    if (n_src.norm2() > 0.5) {
                        double r = diff.dot(n_src);
                        double w = (s_m * s_m) / (1.0 + (r / scale3d) * (r / scale3d));
                        double J[4] = {dp.dot(n_src), n_src.x, n_src.y, n_src.z};
                        for (int a = 0; a < 4; ++a) {
                            g[a] -= w * J[a] * r;
                            for (int b = 0; b < 4; ++b) H[a][b] += w * J[a] * J[b];
                        }
                        n_terms++;
                    } else {
                        double r = diff.norm();
                        double w = 0.25 * (s_m * s_m) / (1.0 + (r / scale3d) * (r / scale3d));
                        double J3[3][4] = {{dp.x, 1, 0, 0}, {0, 0, 1, 0}, {dp.z, 0, 0, 1}};
                        double rv[3] = {diff.x, diff.y, diff.z};
                        for (int row = 0; row < 3; ++row)
                            for (int a = 0; a < 4; ++a) {
                                g[a] -= w * J3[row][a] * rv[row];
                                for (int b = 0; b < 4; ++b) H[a][b] += w * J3[row][a] * J3[row][b];
                            }
                        n_terms++;
                    }
                }
            }

            // Term 2: Direct 2D multi-camera Edge/Corner DT visual lock
            if (edge_w > 0.0 && !fdts.empty()) {
                for (const auto& fd : fdts) {
                    for (int ci = 0; ci < 2; ++ci) {
                        const auto& cam = (ci == 0) ? cam0 : cam1;
                        const auto& dt = (ci == 0) ? fd.dt0_cur : fd.dt1_cur;
                        const auto& T_cQ = (ci == 0) ? fd.T_c0_Q : fd.T_c1_Q;
                        const Vec3 cam_V = T_cur_inv.apply((ci == 0) ? fd.cam0_Q : fd.cam1_Q);
                        const Mat3 RcQ = T_cQ.R();

                        for (const auto& mp : vut_map.points) {
                            if (mp.normal_V.norm2() > 0.5) {
                                Vec3 vdir = (mp.pos_V - cam_V).normalized();
                                if (vdir.dot(mp.normal_V) < 0.20) continue;
                            }
                            Vec3 pQ = R * mp.pos_V + t;
                            Vec3 pc = T_cQ.apply(pQ);
                            double rng = pc.norm();
                            if (pc.z < 0.30 || rng > 5.0) continue;
                            double ub = 0.0, vb = 0.0, Jp[2][3] = {};
                            if (!project_fisheye62_base_with_jacobian(cam.params, cam.max_valid_theta_rad, pc, ub, vb, Jp)) continue;
                            double u = 0.0, v = 0.0;
                            if (!project_fisheye62(cam.params, cam.max_valid_theta_rad, pc, u, v)) continue;
                            double dval = 0.0, ddu = 0.0, ddv = 0.0;
                            if (!sample_dt_grad(dt, fd.f->width, fd.f->height, u, v, dval, ddu, ddv)) continue;
                            if (dval > 24.0) continue;

                            double hw = (dval <= huber_px) ? 1.0 : (huber_px / std::max(dval, 1e-6));
                            double w = edge_w * hw;
                            Vec3 dpQ{-sy * mp.pos_V.x + cy * mp.pos_V.z, 0.0, -cy * mp.pos_V.x - sy * mp.pos_V.z};
                            Vec3 dpc_y = RcQ * dpQ;
                            double dpc[3][4] = {
                                {dpc_y.x, RcQ(0, 0), RcQ(0, 1), RcQ(0, 2)},
                                {dpc_y.y, RcQ(1, 0), RcQ(1, 1), RcQ(1, 2)},
                                {dpc_y.z, RcQ(2, 0), RcQ(2, 1), RcQ(2, 2)},
                            };
                            double J[4];
                            for (int a = 0; a < 4; ++a) {
                                double du_da = Jp[0][0] * dpc[0][a] + Jp[0][1] * dpc[1][a] + Jp[0][2] * dpc[2][a];
                                double dv_da = Jp[1][0] * dpc[0][a] + Jp[1][1] * dpc[1][a] + Jp[1][2] * dpc[2][a];
                                J[a] = ddu * du_da + ddv * dv_da;
                            }
                            for (int a = 0; a < 4; ++a) {
                                g[a] -= w * J[a] * dval;
                                for (int b = 0; b < 4; ++b) H[a][b] += w * J[a] * J[b];
                            }
                            n_terms++;
                        }
                    }
                }
            }

            if (n_terms < 20) break;
            for (int a = 0; a < 4; ++a) H[a][a] += lambda * std::max(H[a][a], 1.0);
            double step[4] = {};
            if (!solve_4x4(H, g, step)) break;
            yaw = wrap_angle(yaw + std::clamp(step[0], -0.06, 0.06));
            t = t + Vec3{std::clamp(step[1], -0.06, 0.06), std::clamp(step[2], -0.06, 0.06), std::clamp(step[3], -0.06, 0.06)};
            if (std::abs(step[0]) < 1e-5 && Vec3{step[1], step[2], step[3]}.norm() < 1e-4) break;
        }
    }

    // Score refined transform across both 3D room cloud and 2D headset images
    RigidTransform T_final = RigidTransform::from_yaw_translation(dst_frame, src_frame, yaw, t);
    SlamAlignResult out;
    if (room_pts_Q.size() >= 40) {
        out = align_room_clouds_4dof(room_pts_Q, vut_map, &T_final, opts, dst_frame, src_frame);
        // Preserve the image-refined transform if 3D re-evaluation drifted away
        out.T_Q_Vraw = T_final;
        out.yaw_rad = yaw;
    } else {
        out.T_Q_Vraw = T_final;
        out.yaw_rad = yaw;
        out.vut_point_count = static_cast<int>(vut_map.points.size());
    }

    // Compute exact 2D edge hit rate (<= 5 px) on base (unblurred) headset image DTs
    int vis_2d = 0, hit_5px = 0;
    RigidTransform T_inv = T_final.inverse();
    for (const auto& fd : fdts) {
        for (int ci = 0; ci < 2; ++ci) {
            const auto& cam = (ci == 0) ? cam0 : cam1;
            const auto& dt = (ci == 0) ? fd.dt0_base : fd.dt1_base;
            const auto& T_cQ = (ci == 0) ? fd.T_c0_Q : fd.T_c1_Q;
            const Vec3 cam_V = T_inv.apply((ci == 0) ? fd.cam0_Q : fd.cam1_Q);
            for (const auto& mp : vut_map.points) {
                if (mp.normal_V.norm2() > 0.5 && (mp.pos_V - cam_V).normalized().dot(mp.normal_V) < 0.20) continue;
                Vec3 pc = T_cQ.apply(T_final.apply(mp.pos_V));
                if (pc.z < 0.30 || pc.norm() > 5.0) continue;
                double u = 0.0, v = 0.0;
                if (!project_fisheye62(cam.params, cam.max_valid_theta_rad, pc, u, v)) continue;
                double dval = 0.0, ddu = 0.0, ddv = 0.0;
                if (!sample_dt_grad(dt, fd.f->width, fd.f->height, u, v, dval, ddu, ddv)) continue;
                vis_2d++;
                if (dval <= 5.0) hit_5px++;
            }
        }
    }
    out.edge_hit_5px_ratio = (vis_2d > 0) ? (static_cast<double>(hit_5px) / static_cast<double>(vis_2d)) : 0.0;
    if (!opts.body_anchors.empty() && !passes_body_proximity(out.T_Q_Vraw, opts.body_anchors)) {
        out.success = false;
        out.reason = "violates_body_proximity";
        return out;
    }
    if (!fdts.empty() && vis_2d == 0) {
        // Real camera frames exist, yet zero VUT room landmarks fall inside any camera frustum -> wrong room pose!
        out.success = false;
        out.reason = "no_vut_landmarks_in_camera_fov";
        return out;
    }
    if (vis_2d >= 40) {
        out.visual_confidence = std::clamp(0.6 * out.visual_confidence + 0.4 * out.edge_hit_5px_ratio, 0.0, 1.0);
        if (!out.success && out.edge_hit_5px_ratio >= 0.45 && hit_5px >= 30) {
            out.success = true;
            out.matched_landmarks = std::max(out.matched_landmarks, hit_5px);
            out.reason = "image_edge_locked";
        }
    }
    return out;
}

SlamVerifyResult verify_alignment_with_headset_frame(
    const HeadsetImageFrame& frame,
    const QuestProCameraCalib& cam0,
    const QuestProCameraCalib& cam1,
    const VutSlamMap& vut_map,
    const RigidTransform& T_Q_Vraw
) {
    SlamVerifyResult vr;
    if (vut_map.points.empty()) {
        vr.reason = "VUT room map is empty";
        return vr;
    }

    // 1. 3D stereo room-cloud residual against VUT SLAM map
    std::vector<double> p2pl_errs;
    if (frame.stereo_room_pts_Q.size() >= 20) {
        auto vut_pts = std::vector<Vec3>{};
        vut_pts.reserve(vut_map.points.size());
        for (const auto& mp : vut_map.points) vut_pts.push_back(T_Q_Vraw.apply(mp.pos_V));
        auto vut_norms = estimate_point_cloud_normals(vut_pts, 0.40, 0.09);

        for (const auto& q : frame.stereo_room_pts_Q) {
            double bd = 0.35 * 0.35;
            int bi = -1;
            for (size_t vi = 0; vi < vut_pts.size(); ++vi) {
                double d2 = (q - vut_pts[vi]).norm2();
                if (d2 < bd) { bd = d2; bi = static_cast<int>(vi); }
            }
            if (bi < 0) continue;
            if (vut_norms[static_cast<size_t>(bi)].norm2() > 0.5) {
                p2pl_errs.push_back(std::abs((q - vut_pts[static_cast<size_t>(bi)]).dot(vut_norms[static_cast<size_t>(bi)])));
            } else {
                p2pl_errs.push_back(std::sqrt(bd));
            }
        }
    }

    // 2. 2D edge hit rate
    int vis_2d = 0, hit_5px = 0;
    size_t need = static_cast<size_t>(std::max(0, frame.width)) * static_cast<size_t>(std::max(0, frame.height));
    if (need > 0 && frame.cam0.size() >= need && frame.cam1.size() >= need) {
        auto dt0 = compute_edge_corner_dt(frame.cam0.data(), frame.width, frame.height);
        auto dt1 = compute_edge_corner_dt(frame.cam1.data(), frame.width, frame.height);
        RigidTransform T_c0_Q = cam0.T_hmd_cam.inverse().compose(frame.raw_hmd.inverse());
        RigidTransform T_c1_Q = cam1.T_hmd_cam.inverse().compose(frame.raw_hmd.inverse());
        RigidTransform T_inv = T_Q_Vraw.inverse();
        Vec3 cam0_V = T_inv.apply(frame.raw_hmd.apply(cam0.T_hmd_cam.t));
        Vec3 cam1_V = T_inv.apply(frame.raw_hmd.apply(cam1.T_hmd_cam.t));
        for (int ci = 0; ci < 2; ++ci) {
            const auto& cam = (ci == 0) ? cam0 : cam1;
            const auto& dt = (ci == 0) ? dt0 : dt1;
            const auto& T_cQ = (ci == 0) ? T_c0_Q : T_c1_Q;
            const Vec3& cV = (ci == 0) ? cam0_V : cam1_V;
            for (const auto& mp : vut_map.points) {
                if (mp.normal_V.norm2() > 0.5 && (mp.pos_V - cV).normalized().dot(mp.normal_V) < 0.20) continue;
                Vec3 pc = T_cQ.apply(T_Q_Vraw.apply(mp.pos_V));
                if (pc.z < 0.30 || pc.norm() > 5.0) continue;
                double u = 0.0, v = 0.0;
                if (!project_fisheye62(cam.params, cam.max_valid_theta_rad, pc, u, v)) continue;
                double dval = 0.0, ddu = 0.0, ddv = 0.0;
                if (!sample_dt_grad(dt, frame.width, frame.height, u, v, dval, ddu, ddv)) continue;
                vis_2d++;
                if (dval <= 5.0) hit_5px++;
            }
        }
    }

    std::sort(p2pl_errs.begin(), p2pl_errs.end());
    vr.matched_points = static_cast<int>(p2pl_errs.size());
    vr.median_p2plane_mm = p2pl_errs.empty() ? 999.0 : (p2pl_errs[p2pl_errs.size() / 2] * 1000.0);
    vr.edge_hit_5px_ratio = (vis_2d > 0) ? (static_cast<double>(hit_5px) / static_cast<double>(vis_2d)) : 0.0;
    vr.ok = (vr.matched_points >= 15 || vis_2d >= 30);
    vr.needs_realign = (vr.matched_points >= 15 && vr.median_p2plane_mm > 65.0) || (vis_2d >= 30 && vr.edge_hit_5px_ratio < 0.30);
    vr.reason = vr.ok ? "verified" : "insufficient_room_features";
    return vr;
}

RigidTransform compute_permanent_room_offset(
    const RigidTransform& T_Qraw_Vraw,
    const RigidTransform& T_Qraw_QP
) {
    // Lock T_Qraw_QP to pure gravity-aligned 4DoF yaw+t before inverting
    double qp_yaw = T_Qraw_QP.yaw_rad();
    RigidTransform T_Qraw_QP_4dof = RigidTransform::from_yaw_translation("Qraw", "QP_NATIVE", qp_yaw, T_Qraw_QP.t);
    RigidTransform raw = T_Qraw_QP_4dof.inverse().compose(T_Qraw_Vraw);
    return RigidTransform::from_yaw_translation("QP_NATIVE", "Vraw", raw.yaw_rad(), raw.t);
}

SlamAlignResult fuse_dual_slam_with_headset_frames(
    const std::vector<HeadsetImageFrame>& frames,
    const QuestProCameraCalib& cam0,
    const QuestProCameraCalib& cam1,
    const VutSlamMap& vut_map,
    const QuestProSlamMap* qp_map_opt,
    const RigidTransform* prior_T_Q_Vraw,
    const SlamAlignOptions& opts,
    std::vector<Vec3>* qp_map_in_Q_out
) {
    SlamAlignResult best;
    std::vector<Vec3> pooled_room_pts_Q;
    for (const auto& f : frames) {
        pooled_room_pts_Q.insert(
            pooled_room_pts_Q.end(),
            f.stereo_room_pts_Q.begin(),
            f.stereo_room_pts_Q.end()
        );
    }
    if (pooled_room_pts_Q.size() < 20 && (!qp_map_opt || qp_map_opt->points_leveled.size() < 60)) {
        best.reason = "insufficient_room_points";
        return best;
    }

    // Populate physical body-proximity anchors from frame HMD + pre-SpaceCal VUT tracker positions (if not provided)
    SlamAlignOptions vut_opts = opts;
    if (vut_opts.body_anchors.empty()) {
        for (const auto& f : frames) {
            if (f.tracker_positions_Vraw.empty()) continue;
            Vec3 c{};
            int cnt = 0;
            for (const auto& tp : f.tracker_positions_Vraw) {
                if (std::isfinite(tp.x) && std::isfinite(tp.y) && std::isfinite(tp.z)) {
                    c = c + tp;
                    cnt++;
                }
            }
            if (cnt > 0) {
                BodyProximityAnchor a;
                a.valid = true;
                a.hmd_pos_Q = f.raw_hmd.t;
                a.tracker_centroid_V = c / static_cast<double>(cnt);
                vut_opts.body_anchors.push_back(a);
            }
        }
    }

    auto score_result = [](const SlamAlignResult& r) -> double {
        if (!r.success) return -1e9;
        return r.visual_confidence * 1.2 + r.p2plane_inlier_ratio * 0.6 + r.edge_hit_5px_ratio * 0.5
             + r.overlap_ratio * 0.2 - std::min(r.median_p2plane_m, 0.25) * 4.0;
    };

    auto eval_and_refine = [&](const std::vector<Vec3>& src_cloud, const RigidTransform* prior) -> SlamAlignResult {
        auto coarse = align_room_clouds_4dof(src_cloud, vut_map, prior, vut_opts);
        if (!coarse.success) return coarse;
        if (!frames.empty()) {
            auto refined = refine_with_headset_images_4dof(frames, cam0, cam1, vut_map, coarse.T_Q_Vraw, vut_opts);
            if (refined.success && score_result(refined) >= score_result(coarse) - 0.05) {
                return refined;
            }
            if (!refined.success && refined.reason == "no_vut_landmarks_in_camera_fov") {
                return refined;
            }
        }
        return coarse;
    };

    // Hypothesis A: Direct headset stereo 3D room cloud -> VUT SLAM map + multi-scale image refinement
    if (pooled_room_pts_Q.size() >= 20) {
        best = eval_and_refine(pooled_room_pts_Q, prior_T_Q_Vraw);
    }

    // Hypothesis B: Whole-room Quest Pro mapdb bridged into Qraw via live stereo cloud, then fused with stereo
    if (qp_map_opt && qp_map_opt->points_leveled.size() >= 60 && pooled_room_pts_Q.size() >= 30) {
        VutSlamMap qp_as_target;
        qp_as_target.points.reserve(qp_map_opt->points_leveled.size());
        int64_t idx = 0;
        for (const auto& p : qp_map_opt->points_leveled) {
            VutMapPoint mp;
            mp.id = idx++;
            mp.pos_V = p;
            qp_as_target.points.push_back(mp);
        }
        qp_as_target.kf_centers_V = qp_map_opt->kf_centers_leveled;

        // Bridge Qraw <- QP_MAPDB WITHOUT VUT body anchors (different coordinate system!)
        SlamAlignOptions bridge_opts = opts;
        bridge_opts.body_anchors.clear();
        auto bridge = align_room_clouds_4dof(
            pooled_room_pts_Q, qp_as_target, nullptr, bridge_opts, "Qraw", "QP_MAPDB"
        );
        if (bridge.success && bridge.p2p_10cm_ratio >= 0.20 && bridge.median_p2plane_m <= 0.085) {
            std::vector<Vec3> qp_in_Q;
            qp_in_Q.reserve(qp_map_opt->points_leveled.size());
            for (const auto& p : qp_map_opt->points_leveled) {
                qp_in_Q.push_back(bridge.T_Q_Vraw.apply(p));
            }
            if (qp_map_in_Q_out) *qp_map_in_Q_out = qp_in_Q;

            std::vector<Vec3> fused_Q;
            fused_Q.reserve(pooled_room_pts_Q.size() + qp_in_Q.size());
            fused_Q.insert(fused_Q.end(), pooled_room_pts_Q.begin(), pooled_room_pts_Q.end());
            fused_Q.insert(fused_Q.end(), qp_in_Q.begin(), qp_in_Q.end());

            const RigidTransform* hyp_prior = prior_T_Q_Vraw ? prior_T_Q_Vraw : (best.success ? &best.T_Q_Vraw : nullptr);
            auto cand = eval_and_refine(fused_Q, hyp_prior);
            if (cand.success && (!best.success || score_result(cand) > score_result(best))) {
                best = std::move(cand);
            }
        }
    }

    return best;
}

std::vector<Vec3> compute_convex_hull_xz(const std::vector<Vec3>& pts) {
    if (pts.size() < 3) return pts;

    // Trim top 3% radial outliers around centroid so single noisy landmarks do not skew room footprint
    Vec3 c{};
    size_t cnt = 0;
    for (const auto& p : pts) {
        if (!std::isfinite(p.x) || !std::isfinite(p.z)) continue;
        c.x += p.x;
        c.z += p.z;
        cnt++;
    }
    if (cnt < 3) return {};
    c.x /= static_cast<double>(cnt);
    c.z /= static_cast<double>(cnt);

    std::vector<std::pair<double, Vec3>> rad_pts;
    rad_pts.reserve(cnt);
    for (const auto& p : pts) {
        if (!std::isfinite(p.x) || !std::isfinite(p.z)) continue;
        double dx = p.x - c.x;
        double dz = p.z - c.z;
        rad_pts.emplace_back(dx * dx + dz * dz, Vec3{p.x, 0.0, p.z});
    }
    std::sort(rad_pts.begin(), rad_pts.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    size_t keep = std::max<size_t>(3, static_cast<size_t>(std::floor(static_cast<double>(rad_pts.size()) * 0.97)));
    if (keep > rad_pts.size()) keep = rad_pts.size();

    std::vector<Vec3> work;
    work.reserve(keep);
    for (size_t i = 0; i < keep; ++i) work.push_back(rad_pts[i].second);

    std::sort(work.begin(), work.end(), [](const Vec3& a, const Vec3& b) {
        if (a.x != b.x) return a.x < b.x;
        return a.z < b.z;
    });

    auto cross2d = [](const Vec3& O, const Vec3& A, const Vec3& B) -> double {
        return (A.x - O.x) * (B.z - O.z) - (A.z - O.z) * (B.x - O.x);
    };

    std::vector<Vec3> hull;
    hull.reserve(work.size() * 2);
    for (const auto& p : work) {
        while (hull.size() >= 2 && cross2d(hull[hull.size() - 2], hull.back(), p) <= 0.0) {
            hull.pop_back();
        }
        hull.push_back(p);
    }
    size_t lower_sz = hull.size() + 1;
    for (size_t i = work.size(); i-- > 0;) {
        const auto& p = work[i];
        while (hull.size() >= lower_sz && cross2d(hull[hull.size() - 2], hull.back(), p) <= 0.0) {
            hull.pop_back();
        }
        hull.push_back(p);
    }
    if (!hull.empty()) hull.pop_back();
    return hull;
}

std::vector<Vec3> downsample_room_points_xz(const std::vector<Vec3>& pts, size_t max_pts) {
    if (pts.empty() || max_pts == 0) return {};
    const double cell = 0.14;
    std::map<std::pair<int, int>, std::pair<Vec3, int>> buckets;
    for (const auto& p : pts) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) continue;
        int ix = static_cast<int>(std::floor(p.x / cell));
        int iz = static_cast<int>(std::floor(p.z / cell));
        auto& entry = buckets[{ix, iz}];
        entry.first = entry.first + p;
        entry.second += 1;
    }
    std::vector<Vec3> out;
    out.reserve(buckets.size());
    for (const auto& [k, v] : buckets) {
        out.push_back(v.first * (1.0 / static_cast<double>(v.second)));
    }
    if (out.size() <= max_pts) return out;
    std::vector<Vec3> trimmed;
    trimmed.reserve(max_pts);
    for (size_t i = 0; i < max_pts; ++i) {
        size_t idx = (i * out.size()) / max_pts;
        trimmed.push_back(out[idx]);
    }
    return trimmed;
}

std::vector<Vec3> extract_visual_lock_clusters(
    const std::vector<Vec3>& src_pts_Q,
    const VutSlamMap& vut_map,
    const RigidTransform& T_Q_Vraw,
    size_t max_clusters
) {
    if (src_pts_Q.empty() || vut_map.points.empty() || max_clusters == 0) return {};

    // Bucket src_pts_Q in 0.15 m X-Z cells for fast O(N) proximity check
    const double src_cell = 0.15;
    std::map<std::pair<int, int>, std::vector<Vec3>> grid;
    for (const auto& p : src_pts_Q) {
        int ix = static_cast<int>(std::floor(p.x / src_cell));
        int iz = static_cast<int>(std::floor(p.z / src_cell));
        grid[{ix, iz}].push_back(p);
    }

    const double cluster_cell = 0.50;
    std::map<std::pair<int, int>, std::pair<Vec3, int>> clusters;
    for (const auto& mp : vut_map.points) {
        Vec3 q = T_Q_Vraw.apply(mp.pos_V);
        int ix = static_cast<int>(std::floor(q.x / src_cell));
        int iz = static_cast<int>(std::floor(q.z / src_cell));
        bool matched = false;
        for (int dx = -1; dx <= 1 && !matched; ++dx) {
            for (int dz = -1; dz <= 1 && !matched; ++dz) {
                auto it = grid.find({ix + dx, iz + dz});
                if (it == grid.end()) continue;
                for (const auto& sp : it->second) {
                    if ((sp - q).norm2() <= 0.09 * 0.09) {
                        matched = true;
                        break;
                    }
                }
            }
        }
        if (matched) {
            int cx = static_cast<int>(std::floor(q.x / cluster_cell));
            int cz = static_cast<int>(std::floor(q.z / cluster_cell));
            auto& cl = clusters[{cx, cz}];
            cl.first = cl.first + q;
            cl.second += 1;
        }
    }

    std::vector<std::pair<int, Vec3>> ranked;
    ranked.reserve(clusters.size());
    for (const auto& [k, v] : clusters) {
        if (v.second >= 2) {
            ranked.emplace_back(v.second, v.first * (1.0 / static_cast<double>(v.second)));
        }
    }
    std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<Vec3> res;
    size_t n = std::min(max_clusters, ranked.size());
    res.reserve(n);
    for (size_t i = 0; i < n; ++i) res.push_back(ranked[i].second);
    return res;
}

} // namespace ts
