#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace tree_neon {

constexpr double EARTH_RADIUS_M = 6371000.0;
constexpr double EARTH_DIAMETER_M = 12742000.0;
constexpr double PI = 3.14159265358979323846264338327950288;
constexpr double DEG2RAD = PI / 180.0;

// Exact spherical distance matching arena/judge.py's distance().
static inline double exact_distance(double a, double b, double x, double y) {
    if (b == 180.0) b = -180.0;
    if (y == 180.0) y = -180.0;
    if (a == x) {
        if (std::fabs(a) == 90.0) return 0.0;
        double diff = std::fmod(b - y, 360.0);
        if (diff == 0.0) return 0.0;
    }
    if (std::fabs(a) == 90.0 || std::fabs(x) == 90.0) {
        return EARTH_RADIUS_M * (std::fabs(a - x) * DEG2RAD);
    }
    double dl = std::fmod(y - b + 180.0, 360.0);
    if (dl < 0.0) dl += 360.0;
    dl -= 180.0;
    double d = dl * DEG2RAD;
    double p = a * DEG2RAD;
    double q = x * DEG2RAD;
    double sp = std::sin(0.5 * (p - q));
    double sd = std::sin(0.5 * d);
    double h = sp * sp + std::cos(p) * std::cos(q) * sd * sd;
    if (h > 1.0) h = 1.0;
    if (h < 0.0) h = 0.0;
    return EARTH_DIAMETER_M * std::asin(std::sqrt(h));
}

// Convert (lat, lon) in degrees to 3D unit vector on S^2.
// Canonicalizes poles and date line so identical spherical points map identically.
static inline void latlon_to_xyz(double lat, double lon, double& x, double& y, double& z) {
    if (lat == 90.0) {
        x = 0.0; y = 0.0; z = 1.0;
        return;
    }
    if (lat == -90.0) {
        x = 0.0; y = 0.0; z = -1.0;
        return;
    }
    if (lon == 180.0) lon = -180.0;
    double a = lat * DEG2RAD;
    double b = lon * DEG2RAD;
    double ca = std::cos(a);
    x = ca * std::cos(b);
    y = ca * std::sin(b);
    z = std::sin(a);
}

// Sound upper bound on float32 squared chord distance corresponding to spherical distance d_m.
// Includes a conservative float32 rounding margin (delta = 2e-6 on unit sphere, ~12.7m).
static inline float dist_to_chord2_upper(double d_m) {
    if (d_m >= PI * EARTH_RADIUS_M) return 5.0f;
    if (d_m < 0.0) return 0.0f;
    double c = 2.0 * std::sin(d_m / (2.0 * EARTH_RADIUS_M)) + 2.0e-6;
    return static_cast<float>(c * c);
}

// ---------------------------------------------------------------------------
// Spherical Zonal Hierarchy Codec (Base-94 printable ASCII, chars 33..126)
//
// Zero static lookup tables. Each code length L in [1..9] defines a self-contained
// equal-radius covering of the sphere S^2 with capacity <= 94^L cells, using
// Z = min(256, R_lat) latitude zones with piecewise-constant longitude cell counts.
//
// Information-theoretic optimal lengths:
//   10,000 m -> 4 chars (max error ~1.9 km)
//      100 m -> 6 chars (max error ~20 m)
//        3 m -> 7 chars (max error ~2.0 m)
// ---------------------------------------------------------------------------
class SphericalCodec {
public:
    static constexpr int BASE = 94;
    static constexpr char ASCII_OFFSET = 33; // '!' .. '~' (33..126)
    static constexpr int MIN_LEN = 1;
    static constexpr int MAX_LEN = 9;
    static constexpr int MAX_ZONES = 256;

    struct Level {
        int len = 0;
        uint64_t capacity = 0;       // 94^len
        uint64_t total_cells = 0;    // <= capacity
        uint32_t r_lat = 0;          // total latitude bands
        uint32_t num_zones = 0;      // <= MAX_ZONES
        uint32_t rows_per_zone = 0;  // r_lat / num_zones
        double max_error_m = 0.0;    // proven upper bound on great-circle error (m)
        std::array<uint32_t, MAX_ZONES> cols{};
        std::array<uint64_t, MAX_ZONES + 1> zone_offset{};
    };

    SphericalCodec() {
        uint64_t cap = 1;
        for (int len = MIN_LEN; len <= MAX_LEN; ++len) {
            cap *= static_cast<uint64_t>(BASE);
            levels_[len] = build_level(len, cap);
        }
    }

    std::string encode(double lat, double lon, double max_error_m) const {
        if (lat < -90.0) lat = -90.0;
        if (lat > 90.0) lat = 90.0;
        if (lon == 180.0) lon = -180.0;
        // Wrap lon into [-180, 180)
        lon = std::fmod(lon + 180.0, 360.0);
        if (lon < 0.0) lon += 360.0;
        lon -= 180.0;

        int chosen = MAX_LEN;
        for (int len = MIN_LEN; len <= MAX_LEN; ++len) {
            if (levels_[len].max_error_m <= max_error_m) {
                chosen = len;
                break;
            }
        }
        const Level& lv = levels_[chosen];

        double lat_norm = (lat + 90.0) / 180.0; // [0, 1]
        uint32_t row = static_cast<uint32_t>(std::floor(lat_norm * static_cast<double>(lv.r_lat)));
        if (row >= lv.r_lat) row = lv.r_lat - 1;

        uint32_t zone = row / lv.rows_per_zone;
        uint32_t local_row = row - zone * lv.rows_per_zone;
        uint32_t c = lv.cols[zone];

        double lon_norm = (lon + 180.0) / 360.0; // [0, 1)
        uint32_t col = static_cast<uint32_t>(std::floor(lon_norm * static_cast<double>(c)));
        if (col >= c) col = c - 1;

        uint64_t cell_id = lv.zone_offset[zone]
                         + static_cast<uint64_t>(local_row) * static_cast<uint64_t>(c)
                         + static_cast<uint64_t>(col);

        std::string out(static_cast<size_t>(lv.len), ASCII_OFFSET);
        uint64_t v = cell_id;
        for (int i = lv.len - 1; i >= 0; --i) {
            out[static_cast<size_t>(i)] = static_cast<char>(ASCII_OFFSET + static_cast<int>(v % BASE));
            v /= BASE;
        }
        return out;
    }

    bool decode(const std::string& code, double& lat, double& lon) const {
        int len = static_cast<int>(code.size());
        if (len < MIN_LEN || len > MAX_LEN) return false;
        const Level& lv = levels_[len];

        uint64_t cell_id = 0;
        for (int i = 0; i < len; ++i) {
            int ch = static_cast<unsigned char>(code[static_cast<size_t>(i)]);
            if (ch < ASCII_OFFSET || ch >= ASCII_OFFSET + BASE) return false;
            cell_id = cell_id * BASE + static_cast<uint64_t>(ch - ASCII_OFFSET);
        }
        if (cell_id >= lv.total_cells) return false;

        // Binary search zone_offset[0 .. num_zones]
        uint32_t lo = 0, hi = lv.num_zones;
        while (lo + 1 < hi) {
            uint32_t mid = (lo + hi) >> 1;
            if (lv.zone_offset[mid] <= cell_id) lo = mid;
            else hi = mid;
        }
        uint32_t zone = lo;
        uint64_t rem = cell_id - lv.zone_offset[zone];
        uint32_t c = lv.cols[zone];
        uint32_t local_row = static_cast<uint32_t>(rem / c);
        uint32_t col = static_cast<uint32_t>(rem % c);
        uint32_t row = zone * lv.rows_per_zone + local_row;

        lat = -90.0 + (static_cast<double>(row) + 0.5) * (180.0 / static_cast<double>(lv.r_lat));
        lon = -180.0 + (static_cast<double>(col) + 0.5) * (360.0 / static_cast<double>(c));
        if (lat < -90.0) lat = -90.0;
        if (lat > 90.0) lat = 90.0;
        if (lon < -180.0) lon = -180.0;
        if (lon > 180.0) lon = 180.0;
        return true;
    }

    const Level& level(int len) const { return levels_[len]; }

private:
    static Level build_level(int len, uint64_t cap) {
        // Binary search largest r_lat (multiple of num_zones) whose total_cells <= cap.
        // Approximate total_cells ~ (4/pi) * r_lat^2 ~ 1.273 * r_lat^2.
        uint64_t hi = static_cast<uint64_t>(std::sqrt(static_cast<double>(cap) * 0.85)) + 16;
        uint64_t lo = 2;

        auto eval = [&](uint32_t r_lat_candidate, Level& out) -> bool {
            uint32_t nz = (r_lat_candidate >= MAX_ZONES) ? MAX_ZONES : r_lat_candidate;
            // Round r_lat down to a multiple of nz
            uint32_t rpz = r_lat_candidate / nz;
            if (rpz == 0) return false;
            uint32_t r_lat = rpz * nz;

            double dphi = PI / static_cast<double>(r_lat);
            double dphi_zone = PI / static_cast<double>(nz);

            uint64_t acc = 0;
            out.zone_offset[0] = 0;
            for (uint32_t z = 0; z < nz; ++z) {
                double phi_lo = -0.5 * PI + static_cast<double>(z) * dphi_zone;
                double phi_hi = -0.5 * PI + static_cast<double>(z + 1) * dphi_zone;
                double max_cos = 0.0;
                if (phi_lo <= 0.0 && phi_hi >= 0.0) {
                    max_cos = 1.0;
                } else {
                    max_cos = std::max(std::cos(phi_lo), std::cos(phi_hi));
                }
                double c_real = (2.0 * PI * max_cos) / dphi;
                uint32_t c = static_cast<uint32_t>(std::ceil(c_real));
                if (c < 1) c = 1;
                out.cols[z] = c;
                uint64_t add = static_cast<uint64_t>(rpz) * static_cast<uint64_t>(c);
                if (add > cap || acc > cap - add) return false;
                acc += add;
                out.zone_offset[z + 1] = acc;
            }
            out.len = len;
            out.capacity = cap;
            out.total_cells = acc;
            out.r_lat = r_lat;
            out.num_zones = nz;
            out.rows_per_zone = rpz;
            // Proven upper bound on great-circle distance from cell center to any point in cell:
            // d <= R * dphi / sqrt(2), plus 0.1% safety factor for floating-point rounding.
            out.max_error_m = EARTH_RADIUS_M * (dphi / std::sqrt(2.0)) * 1.001;
            return true;
        };

        Level best{};
        eval(2, best);
        while (lo <= hi) {
            uint64_t mid = lo + ((hi - lo) >> 1);
            if (mid > 0x7FFFFFFFu) { hi = 0x7FFFFFFFu; continue; }
            Level cand{};
            if (eval(static_cast<uint32_t>(mid), cand)) {
                best = cand;
                lo = mid + 1;
            } else {
                if (mid == 0) break;
                hi = mid - 1;
            }
        }
        return best;
    }

    std::array<Level, MAX_LEN + 1> levels_{};
};

} // namespace tree_neon
