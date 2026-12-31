#pragma once

#include "geo.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace gt2 {

// Self-contained, table-free equal-area banded ring codec in base-94 printable ASCII.
// Code length uniquely encodes precision tier (0 bytes of decoder tables):
//   L=4 -> <= 10000 m  (exact info-theoretic min in base-94)
//   L=5 -> <=   500 m
//   L=6 -> <=   100 m  (exact info-theoretic min in base-94)
//   L=7 -> <=     3 m  (exact info-theoretic min in base-94)
//   L=8 -> <=  0.35 m
//   L=9 -> <= 0.036 m
namespace codec {

constexpr int BASE = 94;
constexpr char BASE_CHAR = '!';  // ASCII 33 .. 126
constexpr uint64_t NUM_BANDS = 128;

struct TierSpec {
    int length;
    double nominal_err_m;
    double safe_err_m;
};

constexpr TierSpec TIERS[] = {
    {4, 10000.0, 9995.0},
    {5, 500.0,   499.5},
    {6, 100.0,   99.95},
    {7, 3.0,     2.998},
    {8, 0.35,    0.349},
    {9, 0.036,   0.0359},
};
constexpr int NUM_TIERS = static_cast<int>(sizeof(TIERS) / sizeof(TIERS[0]));

struct RingParams {
    uint64_t M;
    double dphi;
    double h_lon;
    uint64_t B;
};

inline RingParams compute_ring_params(double safe_err_m) {
    double s_max = std::sin(safe_err_m / (2.0 * EARTH_RADIUS_M));
    double h_max = s_max * s_max;
    double dphi_init = 4.0 * std::asin(std::sqrt(0.5 * h_max));
    uint64_t M = static_cast<uint64_t>(std::ceil(PI / dphi_init));
    if (M < 2) M = 2;
    double dphi = PI / static_cast<double>(M);
    double s_lat = std::sin(dphi * 0.25);
    double h_lat = s_lat * s_lat;
    double h_lon = h_max - h_lat;
    if (h_lon < 1e-18) h_lon = 1e-18;
    uint64_t B = std::min(M, NUM_BANDS);
    return {M, dphi, h_lon, B};
}

inline uint64_t band_cols(const RingParams& p, uint64_t b, uint64_t& r0, uint64_t& r1) {
    r0 = (b * p.M) / p.B;
    r1 = ((b + 1) * p.M) / p.B;
    double phi_min = -0.5 * PI + static_cast<double>(r0) * p.dphi;
    double phi_max = -0.5 * PI + static_cast<double>(r1) * p.dphi;
    double max_cos = 1.0;
    if (phi_max < 0.0) {
        max_cos = std::cos(phi_max);
    } else if (phi_min > 0.0) {
        max_cos = std::cos(phi_min);
    }
    if (max_cos < 1e-12) return 1;
    double s = std::sqrt(p.h_lon) / max_cos;
    if (s >= 1.0) return 1;
    uint64_t nb = static_cast<uint64_t>(std::ceil(PI / (2.0 * std::asin(s))));
    return nb < 1 ? 1 : nb;
}

inline std::string encode(double lat, double lon, double max_err_m) {
    canonicalize_latlon(lat, lon);
    // Select coarsest tier with nominal_err_m <= max_err_m
    const TierSpec* chosen = &TIERS[NUM_TIERS - 1];
    for (int i = 0; i < NUM_TIERS; ++i) {
        if (TIERS[i].nominal_err_m <= max_err_m) {
            chosen = &TIERS[i];
            break;
        }
    }

    RingParams p = compute_ring_params(chosen->safe_err_m);
    double norm_lat = (lat + 90.0) / 180.0;
    int64_t ring_i = static_cast<int64_t>(std::floor(norm_lat * static_cast<double>(p.M)));
    if (ring_i < 0) ring_i = 0;
    if (static_cast<uint64_t>(ring_i) >= p.M) ring_i = static_cast<int64_t>(p.M - 1);
    uint64_t ring = static_cast<uint64_t>(ring_i);

    uint64_t offset = 0;
    uint64_t cell_id = 0;
    for (uint64_t b = 0; b < p.B; ++b) {
        uint64_t r0 = 0, r1 = 0;
        uint64_t nb = band_cols(p, b, r0, r1);
        if (ring >= r0 && ring < r1) {
            double norm_lon = (lon + 180.0) / 360.0;
            int64_t col_i = static_cast<int64_t>(std::floor(norm_lon * static_cast<double>(nb)));
            col_i %= static_cast<int64_t>(nb);
            if (col_i < 0) col_i += static_cast<int64_t>(nb);
            cell_id = offset + (ring - r0) * nb + static_cast<uint64_t>(col_i);
            break;
        }
        offset += (r1 - r0) * nb;
    }

    std::string out(chosen->length, BASE_CHAR);
    uint64_t v = cell_id;
    for (int i = chosen->length - 1; i >= 0; --i) {
        out[i] = static_cast<char>(BASE_CHAR + (v % BASE));
        v /= BASE;
    }
    return out;
}

inline void decode(const std::string& code, double& lat, double& lon) {
    int len = static_cast<int>(code.size());
    const TierSpec* chosen = nullptr;
    for (int i = 0; i < NUM_TIERS; ++i) {
        if (TIERS[i].length == len) {
            chosen = &TIERS[i];
            break;
        }
    }
    if (!chosen) {
        throw std::runtime_error("Invalid code length: " + std::to_string(len));
    }

    uint64_t cell_id = 0;
    for (char c : code) {
        int d = static_cast<unsigned char>(c) - static_cast<unsigned char>(BASE_CHAR);
        if (d < 0 || d >= BASE) {
            throw std::runtime_error("Invalid character in code");
        }
        cell_id = cell_id * BASE + static_cast<uint64_t>(d);
    }

    RingParams p = compute_ring_params(chosen->safe_err_m);
    for (uint64_t b = 0; b < p.B; ++b) {
        uint64_t r0 = 0, r1 = 0;
        uint64_t nb = band_cols(p, b, r0, r1);
        uint64_t band_cells = (r1 - r0) * nb;
        if (cell_id < band_cells) {
            uint64_t ring = r0 + (cell_id / nb);
            uint64_t col = cell_id % nb;
            lat = -90.0 + (static_cast<double>(ring) + 0.5) * (180.0 / static_cast<double>(p.M));
            lon = -180.0 + (static_cast<double>(col) + 0.5) * (360.0 / static_cast<double>(nb));
            canonicalize_latlon(lat, lon);
            return;
        }
        cell_id -= band_cells;
    }
    throw std::runtime_error("Code value out of range");
}

}  // namespace codec
}  // namespace gt2
