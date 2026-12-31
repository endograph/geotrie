#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace geotrie {

constexpr double EARTH_RADIUS_M = 6371000.0;
constexpr double EARTH_DIAMETER_M = 12742000.0;
constexpr double PI = 3.14159265358979323846;
constexpr double DEG2RAD = PI / 180.0;
constexpr double RAD2DEG = 180.0 / PI;
constexpr double MAX_EARTH_DIST_M = PI * EARTH_RADIUS_M;

struct Vec3f {
    float x, y, z;
};

struct Vec3d {
    double x, y, z;
};

inline void canonicalize_latlon(double& lat, double& lon) noexcept {
    if (lat > 90.0) lat = 90.0;
    if (lat < -90.0) lat = -90.0;
    if (lon == 180.0) lon = -180.0;
    if (std::abs(lat) == 90.0) lon = 0.0;
}

inline Vec3d latlon_to_unit_d(double lat, double lon) noexcept {
    if (lon == 180.0) lon = -180.0;
    if (std::abs(lat) == 90.0) {
        return {0.0, 0.0, lat > 0.0 ? 1.0 : -1.0};
    }
    double p = lat * DEG2RAD;
    double l = lon * DEG2RAD;
    double cp = std::cos(p);
    return {cp * std::cos(l), cp * std::sin(l), std::sin(p)};
}

inline Vec3f latlon_to_unit_f(double lat, double lon) noexcept {
    Vec3d v = latlon_to_unit_d(lat, lon);
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}

// Exact spherical haversine distance matching arena/judge.py semantics.
inline double exact_distance(double a, double b, double x, double y) noexcept {
    if (b == 180.0) b = -180.0;
    if (y == 180.0) y = -180.0;
    if (a == x) {
        if (std::abs(a) == 90.0) return 0.0;
        double db = std::fmod(b - y, 360.0);
        if (db == 0.0) return 0.0;
    }
    if (std::abs(a) == 90.0 || std::abs(x) == 90.0) {
        return EARTH_RADIUS_M * (std::abs(a - x) * DEG2RAD);
    }
    double diff = std::fmod(y - b + 180.0, 360.0);
    if (diff < 0.0) diff += 360.0;
    double d = (diff - 180.0) * DEG2RAD;
    double p = a * DEG2RAD;
    double q = x * DEG2RAD;
    double sp = std::sin((p - q) * 0.5);
    double sd = std::sin(d * 0.5);
    double h = sp * sp + std::cos(p) * std::cos(q) * sd * sd;
    if (h > 1.0) h = 1.0;
    if (h < 0.0) h = 0.0;
    return EARTH_DIAMETER_M * std::asin(std::sqrt(h));
}

// Conservative upper bound on float32 squared chord distance for a given great-circle distance (m).
// Any point with exact_distance <= dist_m is guaranteed to have float32 squared chord <= result.
inline float dist_m_to_chord2_upper(double dist_m) noexcept {
    if (dist_m < 0.0) return 5.0f;
    if (dist_m >= MAX_EARTH_DIST_M) return 5.0f;
    double c = 2.0 * std::sin(dist_m / EARTH_DIAMETER_M);
    // Pad linearly in chord length by 1e-5 (~63.7 m) to safely absorb all float32 quantization.
    double cp = c + 1e-5;
    return static_cast<float>(cp * cp);
}

struct AABB3f {
    float min_x, min_y, min_z;
    float max_x, max_y, max_z;

    static AABB3f empty() noexcept {
        constexpr float inf = std::numeric_limits<float>::infinity();
        return {inf, inf, inf, -inf, -inf, -inf};
    }

    inline void expand(float x, float y, float z) noexcept {
        if (x < min_x) min_x = x;
        if (y < min_y) min_y = y;
        if (z < min_z) min_z = z;
        if (x > max_x) max_x = x;
        if (y > max_y) max_y = y;
        if (z > max_z) max_z = z;
    }

    inline void expand(const AABB3f& o) noexcept {
        if (o.min_x < min_x) min_x = o.min_x;
        if (o.min_y < min_y) min_y = o.min_y;
        if (o.min_z < min_z) min_z = o.min_z;
        if (o.max_x > max_x) max_x = o.max_x;
        if (o.max_y > max_y) max_y = o.max_y;
        if (o.max_z > max_z) max_z = o.max_z;
    }

    inline void pad_outward(float eps = 2e-6f) noexcept {
        min_x -= eps;
        min_y -= eps;
        min_z -= eps;
        max_x += eps;
        max_y += eps;
        max_z += eps;
    }

    inline float surface_area() const noexcept {
        float dx = max_x - min_x;
        float dy = max_y - min_y;
        float dz = max_z - min_z;
        if (dx < 0.0f) return 0.0f;
        return 2.0f * (dx * dy + dy * dz + dz * dx);
    }

    inline float min_dist2(float qx, float qy, float qz) const noexcept {
        float dx = 0.0f;
        if (qx < min_x) dx = min_x - qx;
        else if (qx > max_x) dx = qx - max_x;

        float dy = 0.0f;
        if (qy < min_y) dy = min_y - qy;
        else if (qy > max_y) dy = qy - max_y;

        float dz = 0.0f;
        if (qz < min_z) dz = min_z - qz;
        else if (qz > max_z) dz = qz - max_z;

        return dx * dx + dy * dy + dz * dz;
    }
};

}  // namespace geotrie
