#pragma once
// Shared hierarchical cube-face Morton addressing and cone geometry.
// Designed so both point nearest-neighbor indexing and region spatial indexing
// share the exact same cell keys, face projections, and prefix-trie addressing.
#include "api.h"
#include <arm_neon.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace pneon {

using u8 = uint8_t;
using u32 = uint32_t;
using u64 = uint64_t;

// Minor components on a cube face stay below sqrt(1/2). Scaling keeps [0, 2^32).
constexpr double kCellScale = 0x1p31 * 1.4142135623730951 * (1.0 - 0x1p-30);
alignas(8) constexpr u8 kAxes[3][2] = {{1, 2}, {2, 0}, {0, 1}};

// Cell address: (face in 0..5, depth in 0..64, high `depth` Morton bits in key).
// Can be packed into a single 64-bit token for region/point cross-indexing
// (3 bits face + 6 bits depth + up to 55 bits prefix) or kept unpacked for SIMD.
struct Cell {
    u32 face;
    int depth;
    u64 key;
};

struct Rect {
    double a0, a1, b0, b1;
};

struct LocKey {
    float64x2_t ab;
    float64x2_t m;
    u32 face;
    u64 key;
};

// Phase 1 of locate: compute cube face, Morton key, and raw (ab, m) without
// waiting for the stereographic division. Allows trie lookup to start immediately.
PNEON_INLINE LocKey locateKey(const Point& q) {
    const double* c = &q.x;
    u64 x, y, z;
    memcpy(&x, c, 8);
    memcpy(&y, c + 1, 8);
    memcpy(&z, c + 2, 8);
    u64 ax = x << 1, ay = y << 1, az = z << 1;
    u32 i = ay > ax;
    u64 best = ay > ax ? ay : ax;
    u64 sign = ay > ax ? y : x;
    i = az > best ? 2 : i;
    sign = az > best ? z : sign;

    float64x2_t ab = vcombine_f64(vld1_f64(c + kAxes[i][0]), vld1_f64(c + kAxes[i][1]));
    float64x2_t m = vabsq_f64(vld1q_dup_f64(c + i));
    uint64x2_t g = vcvtq_u64_f64(vfmaq_n_f64(vdupq_n_f64(0x1p31), ab, kCellScale));
    poly64x2_t gp = vreinterpretq_p64_u64(g);
    uint64x2_t lo = vreinterpretq_u64_p128(vmull_p64(vgetq_lane_p64(gp, 0), vgetq_lane_p64(gp, 0)));
    uint64x2_t hi = vreinterpretq_u64_p128(vmull_high_p64(gp, gp));
    u64 key = vgetq_lane_u64(vorrq_u64(vaddq_u64(lo, lo), hi), 0);
    return {ab, m, i * 2 + u32(sign >> 63), key};
}

// Phase 2 of locate: stereographic (s, t) = ab / (1 + m). Overlaps with DRAM fetch.
PNEON_INLINE float64x2_t locateST(const LocKey& lk) {
    return vdivq_f64(lk.ab, vaddq_f64(lk.m, vdupq_n_f64(1.0)));
}

inline Cell halfCell(const Cell& c, int s) {
    return {c.face, c.depth + 1, c.key | (u64(s) << (63 - c.depth))};
}

inline Rect cellRect(const Cell& c) {
    u64 u = 0, v = 0;
    int nu = 0, nv = 0;
    for (int i = 0; i < c.depth; i++) {
        u64 bit = (c.key >> (63 - i)) & 1;
        if (i & 1) { v = v * 2 + bit; nv++; }
        else { u = u * 2 + bit; nu++; }
    }
    auto at = [](u64 k, int bits) {
        return (std::ldexp(double(k), 32 - bits) - 0x1p31) / kCellScale;
    };
    return {at(u, nu), at(u + 1, nu), at(v, nv), at(v + 1, nv)};
}

inline Point liftFace(u32 face, double a, double b, double m) {
    double c[3];
    int axis = face / 2;
    double s = 1.0 / std::sqrt(a * a + b * b + m * m);
    c[axis] = (face & 1) ? -m * s : m * s;
    c[kAxes[axis][0]] = a * s;
    c[kAxes[axis][1]] = b * s;
    return {c[0], c[1], c[2], 0};
}

inline bool cellReachable(const Cell& c) {
    Rect r = cellRect(c);
    double a = std::max(0.0, std::max(r.a0, -r.a1));
    double b = std::max(0.0, std::max(r.b0, -r.b1));
    return a * a + b * b < 0.6666667;
}

// Four unit directions whose convex cone strictly contains the cell.
inline void cellCorners(const Cell& c, Point out[4]) {
    Rect r = cellRect(c);
    constexpr double kSlack = 4e-15;
    double a = std::max(std::fabs(r.a0), std::fabs(r.a1));
    double b = std::max(std::fabs(r.b0), std::fabs(r.b1));
    double rr = a * a + b * b;
    double side = std::max(r.a1 - r.a0, r.b1 - r.b0);
    double q[4][2];
    double m = std::sqrt(std::max(0.1, 1.0 - rr));
    double e = 3.0 * std::sqrt(rr) / (m * m * m * m * m) * side * side / 8.0 + kSlack;
    if (rr < 0.75 && e < 0.12 * side) {
        double p[4][2] = {{r.a0, r.b0}, {r.a1, r.b0}, {r.a1, r.b1}, {r.a0, r.b1}};
        double n[4][2];
        for (auto& v : p) {
            double t = 1.0 / std::sqrt(1.0 - v[0] * v[0] - v[1] * v[1]);
            v[0] *= t; v[1] *= t;
        }
        for (int i = 0; i < 4; i++) {
            double* s = p[i];
            double* t = p[(i + 1) & 3];
            double x = t[1] - s[1], y = s[0] - t[0];
            double l = 1.0 / std::sqrt(x * x + y * y);
            n[i][0] = x * l; n[i][1] = y * l;
        }
        for (int i = 0; i < 4; i++) {
            double* s = n[(i + 3) & 3];
            double* t = n[i];
            double det = s[0] * t[1] - s[1] * t[0];
            q[i][0] = p[i][0] + e * (t[1] - s[1]) / det;
            q[i][1] = p[i][1] + e * (s[0] - t[0]) / det;
        }
    } else {
        auto f = [](double x, double y) {
            double mm = 1.0 - x * x - y * y;
            return mm <= x * x ? (x < 0 ? -1.0 : 1.0) : x / std::sqrt(mm);
        };
        double la = std::max(0.0, std::max(r.a0, -r.a1));
        double lb = std::max(0.0, std::max(r.b0, -r.b1));
        double u0 = f(r.a0, r.a0 < 0 ? b : lb) - kSlack;
        double u1 = f(r.a1, r.a1 > 0 ? b : lb) + kSlack;
        double v0 = f(r.b0, r.b0 < 0 ? a : la) - kSlack;
        double v1 = f(r.b1, r.b1 > 0 ? a : la) + kSlack;
        double box[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
        memcpy(q, box, sizeof q);
    }
    for (int i = 0; i < 4; i++) out[i] = liftFace(c.face, q[i][0], q[i][1], 1.0);
}

} // namespace pneon
