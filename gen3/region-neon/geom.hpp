#pragma once

#include <algorithm>
#include <cstdint>

namespace region_neon {

static constexpr int32_t INF_TIME = 1000001;
static constexpr int32_t NEG_INF_TIME = -1000001;

struct Query {
    int32_t xlo, ylo, zlo, tlo;
    int32_t xhi, yhi, zhi, thi;
};

// Exact closed 2D segment vs closed 2D axis-aligned rectangle intersection.
// All coordinates fit in [-1000000, 1000000], so differences fit in [-2e6, 2e6]
// and cross-products fit in [0, 4e12] << INT64_MAX.
inline bool seg2d_intersects_rect(
    int32_t x0, int32_t y0, int32_t x1, int32_t y1,
    int32_t rx0, int32_t ry0, int32_t rx1, int32_t ry1) noexcept {
    int32_t sxlo = x0 < x1 ? x0 : x1;
    int32_t sxhi = x0 < x1 ? x1 : x0;
    if (sxhi < rx0 || sxlo > rx1) return false;

    int32_t sylo = y0 < y1 ? y0 : y1;
    int32_t syhi = y0 < y1 ? y1 : y0;
    if (syhi < ry0 || sylo > ry1) return false;

    int64_t dx = static_cast<int64_t>(x1) - static_cast<int64_t>(x0);
    int64_t dy = static_cast<int64_t>(y1) - static_cast<int64_t>(y0);
    // Axis-aligned segment whose AABB already overlaps the rectangle.
    if (dx == 0 || dy == 0) return true;

    int64_t nx_lo, nx_hi, Dx;
    if (dx > 0) {
        Dx = dx;
        nx_lo = static_cast<int64_t>(rx0) - x0;
        nx_hi = static_cast<int64_t>(rx1) - x0;
    } else {
        Dx = -dx;
        nx_lo = static_cast<int64_t>(x0) - rx1;
        nx_hi = static_cast<int64_t>(x0) - rx0;
    }
    if (nx_lo < 0) nx_lo = 0;
    if (nx_hi > Dx) nx_hi = Dx;

    int64_t ny_lo, ny_hi, Dy;
    if (dy > 0) {
        Dy = dy;
        ny_lo = static_cast<int64_t>(ry0) - y0;
        ny_hi = static_cast<int64_t>(ry1) - y0;
    } else {
        Dy = -dy;
        ny_lo = static_cast<int64_t>(y0) - ry1;
        ny_hi = static_cast<int64_t>(y0) - ry0;
    }
    if (ny_lo < 0) ny_lo = 0;
    if (ny_hi > Dy) ny_hi = Dy;

    return (nx_lo * Dy <= ny_hi * Dx) && (ny_lo * Dx <= nx_hi * Dy);
}

// Exact closed 3D (x, y, t) trajectory segment vs closed 3D box [rx0,rx1] x [ry0,ry1] x [rt0,rt1].
// Assumes t1 > t0 (strictly increasing times).
inline bool seg3d_intersects_box(
    int32_t x0, int32_t y0, int32_t t0,
    int32_t x1, int32_t y1, int32_t t1,
    int32_t rx0, int32_t ry0, int32_t rt0,
    int32_t rx1, int32_t ry1, int32_t rt1) noexcept {
    if (t1 < rt0 || t0 > rt1) return false;

    int32_t sxlo = x0 < x1 ? x0 : x1;
    int32_t sxhi = x0 < x1 ? x1 : x0;
    if (sxhi < rx0 || sxlo > rx1) return false;

    int32_t sylo = y0 < y1 ? y0 : y1;
    int32_t syhi = y0 < y1 ? y1 : y0;
    if (syhi < ry0 || sylo > ry1) return false;

    int64_t dt = static_cast<int64_t>(t1) - static_cast<int64_t>(t0);
    int64_t nt_lo = static_cast<int64_t>(rt0) - t0;
    int64_t nt_hi = static_cast<int64_t>(rt1) - t0;
    if (nt_lo < 0) nt_lo = 0;
    if (nt_hi > dt) nt_hi = dt;

    int64_t dx = static_cast<int64_t>(x1) - static_cast<int64_t>(x0);
    int64_t nx_lo = 0, nx_hi = 1, Dx = 1;
    if (dx > 0) {
        Dx = dx;
        nx_lo = static_cast<int64_t>(rx0) - x0;
        nx_hi = static_cast<int64_t>(rx1) - x0;
        if (nx_lo < 0) nx_lo = 0;
        if (nx_hi > Dx) nx_hi = Dx;
    } else if (dx < 0) {
        Dx = -dx;
        nx_lo = static_cast<int64_t>(x0) - rx1;
        nx_hi = static_cast<int64_t>(x0) - rx0;
        if (nx_lo < 0) nx_lo = 0;
        if (nx_hi > Dx) nx_hi = Dx;
    }

    int64_t dy = static_cast<int64_t>(y1) - static_cast<int64_t>(y0);
    int64_t ny_lo = 0, ny_hi = 1, Dy = 1;
    if (dy > 0) {
        Dy = dy;
        ny_lo = static_cast<int64_t>(ry0) - y0;
        ny_hi = static_cast<int64_t>(ry1) - y0;
        if (ny_lo < 0) ny_lo = 0;
        if (ny_hi > Dy) ny_hi = Dy;
    } else if (dy < 0) {
        Dy = -dy;
        ny_lo = static_cast<int64_t>(y0) - ry1;
        ny_hi = static_cast<int64_t>(y0) - ry0;
        if (ny_lo < 0) ny_lo = 0;
        if (ny_hi > Dy) ny_hi = Dy;
    }

    // By 1D Helly's theorem, three non-empty closed intervals intersect iff all pairs intersect.
    return (nt_lo * Dx <= nx_hi * dt) && (nx_lo * dt <= nt_hi * Dx) &&
           (nt_lo * Dy <= ny_hi * dt) && (ny_lo * dt <= nt_hi * Dy) &&
           (nx_lo * Dy <= ny_hi * Dx) && (ny_lo * Dx <= nx_hi * Dy);
}

// Exact polyline (count vertices, interleaved x, y) vs closed 2D rectangle.
inline bool polyline_intersects_rect(
    const int32_t* xy, uint32_t count,
    int32_t rx0, int32_t ry0, int32_t rx1, int32_t ry1) noexcept {
    if (count == 0) return false;
    if (count == 1) {
        return xy[0] >= rx0 && xy[0] <= rx1 && xy[1] >= ry0 && xy[1] <= ry1;
    }
    int32_t x0 = xy[0], y0 = xy[1];
    for (uint32_t i = 1; i < count; ++i) {
        int32_t x1 = xy[2 * i];
        int32_t y1 = xy[2 * i + 1];
        if (seg2d_intersects_rect(x0, y0, x1, y1, rx0, ry0, rx1, ry1)) {
            return true;
        }
        x0 = x1;
        y0 = y1;
    }
    return false;
}

// Exact simple filled polygon (count vertices, interleaved x, y, implicit closing edge,
// either winding) vs closed 2D rectangle. Single pass over edges.
inline bool polygon_intersects_rect(
    const int32_t* xy, uint32_t count,
    int32_t rx0, int32_t ry0, int32_t rx1, int32_t ry1) noexcept {
    if (count == 0) return false;
    if (count == 1) {
        return xy[0] >= rx0 && xy[0] <= rx1 && xy[1] >= ry0 && xy[1] <= ry1;
    }
    bool inside = false;
    int32_t x0 = xy[2 * (count - 1)];
    int32_t y0 = xy[2 * (count - 1) + 1];
    for (uint32_t i = 0; i < count; ++i) {
        int32_t x1 = xy[2 * i];
        int32_t y1 = xy[2 * i + 1];
        if (seg2d_intersects_rect(x0, y0, x1, y1, rx0, ry0, rx1, ry1)) {
            return true;
        }
        if ((y0 > ry0) != (y1 > ry0)) {
            int64_t lhs = static_cast<int64_t>(ry0 - y0) * static_cast<int64_t>(x1 - x0);
            int64_t rhs = static_cast<int64_t>(rx0 - x0) * static_cast<int64_t>(y1 - y0);
            if (y1 > y0 ? (lhs > rhs) : (lhs < rhs)) {
                inside = !inside;
            }
        }
        x0 = x1;
        y0 = y1;
    }
    return inside;
}

// Exact piecewise-linear trajectory (count samples, interleaved x, y, t with strictly
// increasing t) vs closed 3D (x, y, t) window.
inline bool trajectory_intersects_window(
    const int32_t* xyt, uint32_t count,
    int32_t rx0, int32_t ry0, int32_t rt0,
    int32_t rx1, int32_t ry1, int32_t rt1) noexcept {
    if (count == 0) return false;
    if (count == 1) {
        return xyt[2] >= rt0 && xyt[2] <= rt1 &&
               xyt[0] >= rx0 && xyt[0] <= rx1 &&
               xyt[1] >= ry0 && xyt[1] <= ry1;
    }
    // Quick whole-trajectory time check.
    if (xyt[3 * (count - 1) + 2] < rt0 || xyt[2] > rt1) return false;

    uint32_t start = 0;
    if (count > 16) {
        // Binary search for first index i in [0, count-2] such that t[i+1] >= rt0.
        uint32_t lo = 0, hi = count - 1;
        while (lo < hi) {
            uint32_t mid = lo + ((hi - lo) >> 1);
            if (xyt[3 * mid + 2] < rt0) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        start = lo > 0 ? lo - 1 : 0;
    }

    for (uint32_t i = start; i + 1 < count; ++i) {
        int32_t t0 = xyt[3 * i + 2];
        if (t0 > rt1) break;
        int32_t t1 = xyt[3 * (i + 1) + 2];
        if (t1 < rt0) continue;
        int32_t x0 = xyt[3 * i];
        int32_t y0 = xyt[3 * i + 1];
        int32_t x1 = xyt[3 * (i + 1)];
        int32_t y1 = xyt[3 * (i + 1) + 1];
        if (seg3d_intersects_box(x0, y0, t0, x1, y1, t1, rx0, ry0, rt0, rx1, ry1, rt1)) {
            return true;
        }
    }
    return false;
}

}  // namespace region_neon
