#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace gt2 {

constexpr double EARTH_RADIUS_M = 6371000.0;
constexpr double EARTH_DIAMETER_M = 12742000.0;
constexpr double DEG_TO_RAD = 3.14159265358979323846264338327950288 / 180.0;
constexpr double PI = 3.14159265358979323846264338327950288;

// Conservative safety margin in unit-sphere chord space (~6.4 meters on Earth)
// to guarantee zero false pruning despite float32 AABB/coord rounding and trig eps.
constexpr double CHORD_EPS = 1e-6;

inline void canonicalize_latlon(double& lat, double& lon) {
    if (lat > 90.0) lat = 90.0;
    if (lat < -90.0) lat = -90.0;
    if (lon == 180.0) lon = -180.0;
    if (std::fabs(lat) == 90.0) lon = 0.0;
}

// Exact Haversine spherical distance matching arena/judge.py.
inline double haversine_distance(double a, double b, double x, double y) {
    if (b == 180.0) b = -180.0;
    if (y == 180.0) y = -180.0;
    double abs_a = std::fabs(a);
    double abs_x = std::fabs(x);
    if (a == x) {
        if (abs_a == 90.0) return 0.0;
        double diff = std::fmod(b - y, 360.0);
        if (diff == 0.0) return 0.0;
    }
    if (abs_a == 90.0 || abs_x == 90.0) {
        return EARTH_RADIUS_M * (std::fabs(a - x) * DEG_TO_RAD);
    }
    double diff = std::fmod(y - b + 180.0, 360.0);
    if (diff < 0.0) diff += 360.0;
    double d = (diff - 180.0) * DEG_TO_RAD;
    double p = a * DEG_TO_RAD;
    double q = x * DEG_TO_RAD;
    double sp = std::sin((p - q) * 0.5);
    double sd = std::sin(d * 0.5);
    double h = sp * sp + std::cos(p) * std::cos(q) * sd * sd;
    if (h > 1.0) h = 1.0;
    if (h < 0.0) h = 0.0;
    return EARTH_DIAMETER_M * std::asin(std::sqrt(h));
}

inline void latlon_to_unit_double(double lat, double lon, double& x, double& y, double& z) {
    double phi = lat * DEG_TO_RAD;
    double lam = lon * DEG_TO_RAD;
    double cphi = std::cos(phi);
    x = cphi * std::cos(lam);
    y = cphi * std::sin(lam);
    z = std::sin(phi);
}

// Convert great-circle distance (meters) to a safe upper bound on squared 3D chord distance.
inline double gc_meters_to_max_chord_sq(double dist_m) {
    if (dist_m < 0.0) return 4.0 + 1e-3;
    double theta = dist_m / EARTH_RADIUS_M;
    if (theta >= PI) return 4.0 + 1e-3;
    double chord = 2.0 * std::sin(theta * 0.5) + CHORD_EPS;
    return chord * chord;
}

struct AABB {
    float min_x, min_y, min_z;
    float max_x, max_y, max_z;

    static AABB empty() {
        float inf = std::numeric_limits<float>::infinity();
        return {inf, inf, inf, -inf, -inf, -inf};
    }

    // Expand box to strictly contain double coordinates (outward rounding).
    void expand_double(double x, double y, double z) {
        float lx = std::nextafter(static_cast<float>(x), -std::numeric_limits<float>::infinity());
        float ly = std::nextafter(static_cast<float>(y), -std::numeric_limits<float>::infinity());
        float lz = std::nextafter(static_cast<float>(z), -std::numeric_limits<float>::infinity());
        float ux = std::nextafter(static_cast<float>(x), std::numeric_limits<float>::infinity());
        float uy = std::nextafter(static_cast<float>(y), std::numeric_limits<float>::infinity());
        float uz = std::nextafter(static_cast<float>(z), std::numeric_limits<float>::infinity());
        if (lx < min_x) min_x = lx;
        if (ly < min_y) min_y = ly;
        if (lz < min_z) min_z = lz;
        if (ux > max_x) max_x = ux;
        if (uy > max_y) max_y = uy;
        if (uz > max_z) max_z = uz;
    }

    void expand_box(const AABB& o) {
        if (o.min_x < min_x) min_x = o.min_x;
        if (o.min_y < min_y) min_y = o.min_y;
        if (o.min_z < min_z) min_z = o.min_z;
        if (o.max_x > max_x) max_x = o.max_x;
        if (o.max_y > max_y) max_y = o.max_y;
        if (o.max_z > max_z) max_z = o.max_z;
    }

    double min_dist_sq(double qx, double qy, double qz) const {
        double dx = 0.0;
        if (qx < static_cast<double>(min_x)) dx = static_cast<double>(min_x) - qx;
        else if (qx > static_cast<double>(max_x)) dx = qx - static_cast<double>(max_x);

        double dy = 0.0;
        if (qy < static_cast<double>(min_y)) dy = static_cast<double>(min_y) - qy;
        else if (qy > static_cast<double>(max_y)) dy = qy - static_cast<double>(max_y);

        double dz = 0.0;
        if (qz < static_cast<double>(min_z)) dz = static_cast<double>(min_z) - qz;
        else if (qz > static_cast<double>(max_z)) dz = qz - static_cast<double>(max_z);

        return dx * dx + dy * dy + dz * dz;
    }
};

}  // namespace gt2
