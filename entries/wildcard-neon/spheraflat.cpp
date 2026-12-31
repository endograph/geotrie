#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#define SPHERA_NEON 1
#else
#define SPHERA_NEON 0
#endif

namespace sphera {

static constexpr double EARTH_R = 6371000.0;
static constexpr double TWO_EARTH_R = 12742000.0;
static constexpr double DEG2RAD = 3.14159265358979323846264338327950288 / 180.0;
static constexpr double RAD2DEG = 180.0 / 3.14159265358979323846264338327950288;
static constexpr double PI_VAL = 3.14159265358979323846264338327950288;

static constexpr uint64_t FILE_MAGIC = 0x535048464C415431ULL; // "SPHFLAT1"
static constexpr uint32_t FILE_VERSION = 1;
static constexpr uint32_t LEAF_SIZE = 64;
static constexpr uint32_t SMALL_TOKEN_LIMIT = 256;
static constexpr uint32_t LEAF_BIT = 0x80000000u;
static constexpr uint32_t INVALID_CHILD = 0xFFFFFFFFu;
static constexpr float CAP_PAD = 1e-5f;
static constexpr float POINT_PAD = 1e-5f;

// ============================================================================
// Exact spherical distance (matches arena/judge.py semantics & canonicalization)
// ============================================================================

static inline double exact_distance(double a, double b, double x, double y) {
    if (b == 180.0) b = -180.0;
    if (y == 180.0) y = -180.0;
    double dlon_raw = b - y;
    double dlon_mod = dlon_raw - 360.0 * std::floor(dlon_raw / 360.0);
    if (a == x && (std::fabs(a) == 90.0 || dlon_mod == 0.0)) {
        return 0.0;
    }
    if (std::fabs(a) == 90.0 || std::fabs(x) == 90.0) {
        return EARTH_R * (std::fabs(a - x) * DEG2RAD);
    }
    double diff = y - b + 180.0;
    diff = diff - 360.0 * std::floor(diff / 360.0) - 180.0;
    double d = diff * DEG2RAD;
    double p = a * DEG2RAD;
    double q = x * DEG2RAD;
    double sp = std::sin((p - q) * 0.5);
    double sd = std::sin(d * 0.5);
    double h = sp * sp + std::cos(p) * std::cos(q) * sd * sd;
    if (h > 1.0) h = 1.0;
    if (h < 0.0) h = 0.0;
    return TWO_EARTH_R * std::asin(std::sqrt(h));
}

static inline void latlon_to_unit_f64(double lat, double lon, double& x, double& y, double& z) {
    if (lat >= 90.0) {
        x = 0.0; y = 0.0; z = 1.0;
        return;
    }
    if (lat <= -90.0) {
        x = 0.0; y = 0.0; z = -1.0;
        return;
    }
    if (lon == 180.0) lon = -180.0;
    double phi = lat * DEG2RAD;
    double lam = lon * DEG2RAD;
    double cphi = std::cos(phi);
    x = cphi * std::cos(lam);
    y = cphi * std::sin(lam);
    z = std::sin(phi);
}

static inline void latlon_to_unit_f32(double lat, double lon, float& x, float& y, float& z) {
    double dx, dy, dz;
    latlon_to_unit_f64(lat, lon, dx, dy, dz);
    x = static_cast<float>(dx);
    y = static_cast<float>(dy);
    z = static_cast<float>(dz);
}

static inline float meters_to_chord_bound(double meters) {
    if (meters < 0.0) return 3.0f;
    if (meters >= PI_VAL * EARTH_R) return 3.0f;
    double c = 2.0 * std::sin(meters / TWO_EARTH_R);
    return static_cast<float>(c) + POINT_PAD;
}

static inline uint64_t fnv1a_64(const char* s, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint8_t>(s[i]);
        h *= 1099511628211ULL;
    }
    return h | 1ULL; // reserve 0 for empty hash slot
}

static inline size_t align64(size_t v) {
    return (v + 63u) & ~size_t(63u);
}

static inline uint32_t align4(uint32_t v) {
    return (v + 3u) & ~uint32_t(3u);
}

// ============================================================================
// Base-94 Quadratic-Cube Spherical Codec (Zero Lookup Tables, Optimal Length)
// ============================================================================

// K[L] = floor(sqrt(94^L / 6)) for L = 1..10
static constexpr uint64_t CODEC_K[11] = {
    0ULL,
    3ULL,          // L=1:  worst_err <= 2,589,304 m
    38ULL,         // L=2:  worst_err <= 204,419 m
    372ULL,        // L=3:  worst_err <= 20,882 m
    3607ULL,       // L=4:  worst_err <= 2,154 m   (<= 10,000 m)
    34973ULL,      // L=5:  worst_err <= 223 m
    339084ULL,     // L=6:  worst_err <= 23 m      (<= 100 m)
    3287546ULL,    // L=7:  worst_err <= 2.37 m    (<= 3 m)
    31873942ULL,   // L=8:  worst_err <= 0.25 m
    309029341ULL,  // L=9:  worst_err <= 0.026 m
    2996150625ULL  // L=10: worst_err <= 0.0026 m
};

// Conservative guaranteed upper bounds in meters for each length L=1..10
static constexpr double CODEC_MAX_ERR[11] = {
    1e30,
    2700000.0,
    205000.0,
    21000.0,
    2160.0,
    224.0,
    23.1,
    2.40,
    0.25,
    0.026,
    0.0027
};

static inline double uv_to_st(double u) {
    if (u >= 0.0) return 0.5 * std::sqrt(1.0 + 3.0 * u);
    return 1.0 - 0.5 * std::sqrt(1.0 - 3.0 * u);
}

static inline double st_to_uv(double s) {
    if (s >= 0.5) return (4.0 * s * s - 1.0) / 3.0;
    return (1.0 - 4.0 * (1.0 - s) * (1.0 - s)) / 3.0;
}

static inline void xyz_to_face_uv(double x, double y, double z, int& face, double& u, double& v) {
    double ax = std::fabs(x);
    double ay = std::fabs(y);
    double az = std::fabs(z);
    if (ax >= ay && ax >= az) {
        if (x >= 0.0) { face = 0; u = y / x; v = z / x; }
        else          { face = 3; u = z / x; v = y / x; }
    } else if (ay >= ax && ay >= az) {
        if (y >= 0.0) { face = 1; u = -x / y; v = z / y; }
        else          { face = 4; u = z / y;  v = -x / y; }
    } else {
        if (z >= 0.0) { face = 2; u = -x / z; v = -y / z; }
        else          { face = 5; u = -y / z; v = -x / z; }
    }
    if (u < -1.0) u = -1.0; else if (u > 1.0) u = 1.0;
    if (v < -1.0) v = -1.0; else if (v > 1.0) v = 1.0;
}

static inline void face_uv_to_xyz(int face, double u, double v, double& x, double& y, double& z) {
    switch (face) {
        case 0: x =  1.0; y =  u;   z =  v;   break;
        case 1: x = -u;   y =  1.0; z =  v;   break;
        case 2: x = -u;   y = -v;   z =  1.0; break;
        case 3: x = -1.0; y = -v;   z = -u;   break;
        case 4: x =  v;   y = -1.0; z = -u;   break;
        default:x =  v;   y =  u;   z = -1.0; break;
    }
    double inv_n = 1.0 / std::sqrt(x * x + y * y + z * z);
    x *= inv_n; y *= inv_n; z *= inv_n;
}

static std::string encode_point(double lat, double lon, double max_err_m) {
    int L = 10;
    for (int i = 1; i <= 10; ++i) {
        if (CODEC_MAX_ERR[i] <= max_err_m) {
            L = i;
            break;
        }
    }
    double x, y, z;
    latlon_to_unit_f64(lat, lon, x, y, z);
    int face = 0;
    double u = 0.0, v = 0.0;
    xyz_to_face_uv(x, y, z, face, u, v);
    double s = uv_to_st(u);
    double t = uv_to_st(v);
    uint64_t K = CODEC_K[L];
    uint64_t is = static_cast<uint64_t>(std::floor(s * static_cast<double>(K)));
    uint64_t it = static_cast<uint64_t>(std::floor(t * static_cast<double>(K)));
    if (is >= K) is = K - 1;
    if (it >= K) it = K - 1;

    unsigned __int128 val = (static_cast<unsigned __int128>(face) * K + is) * K + it;
    std::string out(static_cast<size_t>(L), '!');
    for (int i = L - 1; i >= 0; --i) {
        uint32_t rem = static_cast<uint32_t>(val % 94u);
        val /= 94u;
        out[static_cast<size_t>(i)] = static_cast<char>(33u + rem);
    }
    return out;
}

static bool decode_point(const char* code, size_t len, double& lat, double& lon) {
    if (len < 1 || len > 10) return false;
    unsigned __int128 val = 0;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(code[i]);
        if (c < 33u || c > 126u) return false;
        val = val * 94u + static_cast<unsigned __int128>(c - 33u);
    }
    uint64_t K = CODEC_K[len];
    uint64_t it = static_cast<uint64_t>(val % K);
    val /= K;
    uint64_t is = static_cast<uint64_t>(val % K);
    val /= K;
    int face = static_cast<int>(val);
    if (face < 0 || face > 5) return false;

    double s = (static_cast<double>(is) + 0.5) / static_cast<double>(K);
    double t = (static_cast<double>(it) + 0.5) / static_cast<double>(K);
    double u = st_to_uv(s);
    double v = st_to_uv(t);
    double x, y, z;
    face_uv_to_xyz(face, u, v, x, y, z);

    double clamped_z = std::max(-1.0, std::min(1.0, z));
    lat = std::asin(clamped_z) * RAD2DEG;
    lon = std::atan2(y, x) * RAD2DEG;
    if (lat > 90.0) lat = 90.0;
    if (lat < -90.0) lat = -90.0;
    if (lon > 180.0) lon = 180.0;
    if (lon < -180.0) lon = -180.0;
    return true;
}

// ============================================================================
// Persistent Binary Format Structures (Zero-Copy mmap Layout)
// ============================================================================

struct alignas(64) FileHeader {
    uint64_t magic;
    uint32_t version;
    uint32_t flags;
    uint32_t num_points;
    uint32_t num_tokens;
    uint32_t token_hash_cap;
    uint32_t reserved0;
    uint64_t off_cold_records;
    uint64_t off_global_index;
    uint64_t off_token_table;
    uint64_t off_token_strings;
};
static_assert(sizeof(FileHeader) == 64, "FileHeader must be 64 bytes");

struct ColdRecord {
    uint64_t id;
    double lat;
    double lon;
};
static_assert(sizeof(ColdRecord) == 24, "ColdRecord must be 24 bytes");

struct alignas(64) CapBounds {
    float cx[4];
    float cy[4];
    float cz[4];
    float rc[4];
};
static_assert(sizeof(CapBounds) == 64, "CapBounds must be 64 bytes");

struct CapChildren {
    uint32_t child[4];
};
static_assert(sizeof(CapChildren) == 16, "CapChildren must be 16 bytes");

struct LeafMeta {
    uint32_t data_byte_off; // byte offset from start of leaf_data blob
    uint32_t point_offset;  // global point offset (used when is_global == 1)
    uint32_t count;         // number of actual points in leaf (<= 64)
};
static_assert(sizeof(LeafMeta) == 12, "LeafMeta must be 12 bytes");

struct alignas(64) SpatialIndexHeader {
    uint32_t num_points;
    uint32_t num_nodes;
    uint32_t num_leaves;
    uint32_t is_global;
    uint64_t off_cap_bounds;   // relative to start of this SpatialIndexHeader
    uint64_t off_cap_children; // relative to start of this SpatialIndexHeader
    uint64_t off_leaf_meta;    // relative to start of this SpatialIndexHeader
    uint64_t off_leaf_data;    // relative to start of this SpatialIndexHeader
    uint64_t total_bytes;
    uint64_t pad0;
};
static_assert(sizeof(SpatialIndexHeader) == 64, "SpatialIndexHeader must be 64 bytes");

struct TokenHashEntry {
    uint64_t hash;        // 0 = empty slot
    uint32_t str_offset;  // offset from off_token_strings
    uint32_t str_len;
    uint32_t count;
    uint32_t mode;        // 0 = flat slab, 1 = SpatialIndex, 2 = alias global
    uint64_t data_offset; // absolute file offset (for mode 0 or 1)
};
static_assert(sizeof(TokenHashEntry) == 32, "TokenHashEntry must be 32 bytes");

// ============================================================================
// Builder
// ============================================================================

struct BuildPoint {
    float x, y, z;
    uint32_t orig_idx; // index into raw records (or gidx for token indexes)
};

struct RawRecord {
    uint64_t id;
    double lat;
    double lon;
    uint32_t token_id;
};

struct BuiltCap {
    float cx, cy, cz, rc;
};

static BuiltCap compute_exact_cap(const BuildPoint* pts, uint32_t lo, uint32_t hi) {
    double sx = 0.0, sy = 0.0, sz = 0.0;
    float minx = pts[lo].x, maxx = pts[lo].x;
    float miny = pts[lo].y, maxy = pts[lo].y;
    float minz = pts[lo].z, maxz = pts[lo].z;
    for (uint32_t i = lo; i < hi; ++i) {
        float px = pts[i].x, py = pts[i].y, pz = pts[i].z;
        sx += px; sy += py; sz += pz;
        if (px < minx) minx = px; else if (px > maxx) maxx = px;
        if (py < miny) miny = py; else if (py > maxy) maxy = py;
        if (pz < minz) minz = pz; else if (pz > maxz) maxz = pz;
    }

    auto eval_center = [&](double mx, double my, double mz) -> BuiltCap {
        double n = std::sqrt(mx * mx + my * my + mz * mz);
        float cx, cy, cz;
        if (n > 1e-12) {
            cx = static_cast<float>(mx / n);
            cy = static_cast<float>(my / n);
            cz = static_cast<float>(mz / n);
        } else {
            cx = 0.0f; cy = 0.0f; cz = 1.0f;
        }
        float max_d2 = 0.0f;
        for (uint32_t i = lo; i < hi; ++i) {
            float dx = pts[i].x - cx;
            float dy = pts[i].y - cy;
            float dz = pts[i].z - cz;
            float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 > max_d2) max_d2 = d2;
        }
        return {cx, cy, cz, std::sqrt(max_d2) + CAP_PAD};
    };

    BuiltCap cap_mean = eval_center(sx, sy, sz);
    BuiltCap cap_mid = eval_center(
        0.5 * (static_cast<double>(minx) + maxx),
        0.5 * (static_cast<double>(miny) + maxy),
        0.5 * (static_cast<double>(minz) + maxz)
    );
    return (cap_mid.rc < cap_mean.rc) ? cap_mid : cap_mean;
}

static uint32_t split_longest_axis(BuildPoint* pts, uint32_t lo, uint32_t hi) {
    float minx = pts[lo].x, maxx = pts[lo].x;
    float miny = pts[lo].y, maxy = pts[lo].y;
    float minz = pts[lo].z, maxz = pts[lo].z;
    for (uint32_t i = lo + 1; i < hi; ++i) {
        float px = pts[i].x, py = pts[i].y, pz = pts[i].z;
        if (px < minx) minx = px; else if (px > maxx) maxx = px;
        if (py < miny) miny = py; else if (py > maxy) maxy = py;
        if (pz < minz) minz = pz; else if (pz > maxz) maxz = pz;
    }
    float rx = maxx - minx;
    float ry = maxy - miny;
    float rz = maxz - minz;
    uint32_t mid = lo + (hi - lo) / 2;
    if (rx >= ry && rx >= rz) {
        std::nth_element(pts + lo, pts + mid, pts + hi,
                         [](const BuildPoint& a, const BuildPoint& b) { return a.x < b.x; });
    } else if (ry >= rx && ry >= rz) {
        std::nth_element(pts + lo, pts + mid, pts + hi,
                         [](const BuildPoint& a, const BuildPoint& b) { return a.y < b.y; });
    } else {
        std::nth_element(pts + lo, pts + mid, pts + hi,
                         [](const BuildPoint& a, const BuildPoint& b) { return a.z < b.z; });
    }
    return mid;
}

struct BuiltSpatialIndex {
    std::vector<CapBounds> cap_bounds;
    std::vector<CapChildren> cap_children;
    std::vector<LeafMeta> leaf_meta;
    std::vector<uint8_t> leaf_data;
    uint32_t num_points = 0;
    uint32_t is_global = 0;

    uint32_t build_recursive(BuildPoint* pts, uint32_t lo, uint32_t hi) {
        uint32_t cnt = hi - lo;
        if (cnt <= LEAF_SIZE) {
            uint32_t leaf_idx = static_cast<uint32_t>(leaf_meta.size());
            uint32_t cnt4 = align4(cnt);
            // Align leaf_data offset to 16 bytes for NEON
            size_t off = (leaf_data.size() + 15u) & ~size_t(15u);
            leaf_data.resize(off);
            size_t floats_bytes = static_cast<size_t>(cnt4) * sizeof(float);
            size_t gidx_bytes = is_global ? 0 : static_cast<size_t>(cnt4) * sizeof(uint32_t);
            leaf_data.resize(off + 3 * floats_bytes + gidx_bytes);

            float* px = reinterpret_cast<float*>(leaf_data.data() + off);
            float* py = reinterpret_cast<float*>(leaf_data.data() + off + floats_bytes);
            float* pz = reinterpret_cast<float*>(leaf_data.data() + off + 2 * floats_bytes);
            uint32_t* pg = is_global ? nullptr
                                     : reinterpret_cast<uint32_t*>(leaf_data.data() + off + 3 * floats_bytes);

            for (uint32_t i = 0; i < cnt; ++i) {
                px[i] = pts[lo + i].x;
                py[i] = pts[lo + i].y;
                pz[i] = pts[lo + i].z;
                if (pg) pg[i] = pts[lo + i].orig_idx;
            }
            // Pad tail lanes with sentinel far away from unit sphere so SIMD never matches them
            for (uint32_t i = cnt; i < cnt4; ++i) {
                px[i] = 100.0f;
                py[i] = 100.0f;
                pz[i] = 100.0f;
                if (pg) pg[i] = 0;
            }

            leaf_meta.push_back({static_cast<uint32_t>(off), lo, cnt});
            return leaf_idx | LEAF_BIT;
        }

        // Split into 2, then up to 4 children
        uint32_t mid = split_longest_axis(pts, lo, hi);
        uint32_t c_lo[4], c_hi[4];
        int n_children = 0;

        auto add_half = [&](uint32_t h_lo, uint32_t h_hi) {
            if (h_hi - h_lo <= LEAF_SIZE) {
                c_lo[n_children] = h_lo;
                c_hi[n_children] = h_hi;
                ++n_children;
            } else {
                uint32_t q = split_longest_axis(pts, h_lo, h_hi);
                c_lo[n_children] = h_lo;
                c_hi[n_children] = q;
                ++n_children;
                c_lo[n_children] = q;
                c_hi[n_children] = h_hi;
                ++n_children;
            }
        };
        add_half(lo, mid);
        add_half(mid, hi);

        uint32_t node_idx = static_cast<uint32_t>(cap_bounds.size());
        cap_bounds.emplace_back();
        cap_children.emplace_back();

        CapBounds cb{};
        CapChildren cc{};
        for (int c = 0; c < 4; ++c) {
            if (c < n_children) {
                BuiltCap cap = compute_exact_cap(pts, c_lo[c], c_hi[c]);
                cb.cx[c] = cap.cx;
                cb.cy[c] = cap.cy;
                cb.cz[c] = cap.cz;
                cb.rc[c] = cap.rc;
                cc.child[c] = build_recursive(pts, c_lo[c], c_hi[c]);
            } else {
                cb.cx[c] = 100.0f;
                cb.cy[c] = 100.0f;
                cb.cz[c] = 100.0f;
                cb.rc[c] = -1.0f;
                cc.child[c] = INVALID_CHILD;
            }
        }
        cap_bounds[node_idx] = cb;
        cap_children[node_idx] = cc;
        return node_idx;
    }

    void build(std::vector<BuildPoint>& pts, bool global_flag) {
        num_points = static_cast<uint32_t>(pts.size());
        is_global = global_flag ? 1u : 0u;
        cap_bounds.clear();
        cap_children.clear();
        leaf_meta.clear();
        leaf_data.clear();
        if (num_points == 0) return;
        leaf_meta.reserve(num_points / 32 + 16);
        cap_bounds.reserve(num_points / 128 + 16);
        cap_children.reserve(num_points / 128 + 16);
        leaf_data.reserve(static_cast<size_t>(num_points) * (is_global ? 13 : 17));
        build_recursive(pts.data(), 0, num_points);
    }

    void serialize(std::vector<uint8_t>& buf) const {
        size_t start = align64(buf.size());
        buf.resize(start, 0);

        size_t off_cb = sizeof(SpatialIndexHeader);
        size_t sz_cb = cap_bounds.size() * sizeof(CapBounds);
        size_t off_cc = align64(off_cb + sz_cb);
        size_t sz_cc = cap_children.size() * sizeof(CapChildren);
        size_t off_lm = align64(off_cc + sz_cc);
        size_t sz_lm = leaf_meta.size() * sizeof(LeafMeta);
        size_t off_ld = align64(off_lm + sz_lm);
        size_t sz_ld = leaf_data.size();
        size_t total = align64(off_ld + sz_ld);

        buf.resize(start + total, 0);
        SpatialIndexHeader hdr{};
        hdr.num_points = num_points;
        hdr.num_nodes = static_cast<uint32_t>(cap_bounds.size());
        hdr.num_leaves = static_cast<uint32_t>(leaf_meta.size());
        hdr.is_global = is_global;
        hdr.off_cap_bounds = off_cb;
        hdr.off_cap_children = off_cc;
        hdr.off_leaf_meta = off_lm;
        hdr.off_leaf_data = off_ld;
        hdr.total_bytes = total;

        std::memcpy(buf.data() + start, &hdr, sizeof(hdr));
        if (sz_cb) std::memcpy(buf.data() + start + off_cb, cap_bounds.data(), sz_cb);
        if (sz_cc) std::memcpy(buf.data() + start + off_cc, cap_children.data(), sz_cc);
        if (sz_lm) std::memcpy(buf.data() + start + off_lm, leaf_meta.data(), sz_lm);
        if (sz_ld) std::memcpy(buf.data() + start + off_ld, leaf_data.data(), sz_ld);
    }
};

static int cmd_build(const char* points_path, const char* index_path) {
    FILE* fp = std::fopen(points_path, "rb");
    if (!fp) {
        std::fprintf(stderr, "error: cannot open points file: %s\n", points_path);
        return 1;
    }

    // Read entire file into memory for fastest parsing
    std::fseek(fp, 0, SEEK_END);
    long fsize = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);
    std::vector<char> raw_buf(static_cast<size_t>(std::max<long>(0, fsize)) + 1, '\0');
    if (fsize > 0) {
        size_t nread = std::fread(raw_buf.data(), 1, static_cast<size_t>(fsize), fp);
        raw_buf[nread] = '\0';
    }
    std::fclose(fp);

    std::vector<RawRecord> raw;
    raw.reserve(static_cast<size_t>(fsize / 32) + 16);

    std::unordered_map<std::string, uint32_t> token_map;
    std::vector<std::string> token_names;

    const char* p = raw_buf.data();
    const char* end = raw_buf.data() + fsize;
    while (p < end) {
        while (p < end && (*p == '\n' || *p == '\r')) ++p;
        if (p >= end) break;

        char* next = nullptr;
        uint64_t id = std::strtoull(p, &next, 10);
        if (next == p) break;
        p = next;
        if (*p == '\t') ++p;

        double lat = std::strtod(p, &next);
        p = next;
        if (*p == '\t') ++p;

        double lon = std::strtod(p, &next);
        p = next;
        if (*p == '\t') ++p;

        const char* tok_start = p;
        while (p < end && *p != '\n' && *p != '\r' && *p != '\t') ++p;
        size_t tok_len = static_cast<size_t>(p - tok_start);
        while (p < end && *p != '\n') ++p;

        std::string tok(tok_start, tok_len);
        auto it = token_map.find(tok);
        uint32_t tid;
        if (it == token_map.end()) {
            tid = static_cast<uint32_t>(token_names.size());
            token_map.emplace(tok, tid);
            token_names.push_back(std::move(tok));
        } else {
            tid = it->second;
        }
        raw.push_back({id, lat, lon, tid});
    }
    raw_buf.clear();
    raw_buf.shrink_to_fit();

    uint32_t N = static_cast<uint32_t>(raw.size());
    uint32_t T = static_cast<uint32_t>(token_names.size());

    // Build global BuildPoints
    std::vector<BuildPoint> global_pts(N);
    for (uint32_t i = 0; i < N; ++i) {
        latlon_to_unit_f32(raw[i].lat, raw[i].lon, global_pts[i].x, global_pts[i].y, global_pts[i].z);
        global_pts[i].orig_idx = i;
    }

    BuiltSpatialIndex global_idx;
    global_idx.build(global_pts, true);

    // Reorder ColdRecords into Global Spatial Order so gidx == global leaf position!
    std::vector<ColdRecord> cold(N);
    std::vector<std::vector<BuildPoint>> token_pts(T);
    if (T > 1) {
        std::vector<uint32_t> counts(T, 0);
        for (uint32_t i = 0; i < N; ++i) counts[raw[i].token_id]++;
        for (uint32_t t = 0; t < T; ++t) token_pts[t].reserve(counts[t]);
    }

    for (uint32_t gidx = 0; gidx < N; ++gidx) {
        uint32_t orig = global_pts[gidx].orig_idx;
        const RawRecord& r = raw[orig];
        cold[gidx] = {r.id, r.lat, r.lon};
        if (T > 1) {
            token_pts[r.token_id].push_back({global_pts[gidx].x, global_pts[gidx].y, global_pts[gidx].z, gidx});
        }
    }
    global_pts.clear();
    global_pts.shrink_to_fit();
    raw.clear();
    raw.shrink_to_fit();

    // Prepare output buffer
    std::vector<uint8_t> out;
    out.reserve(static_cast<size_t>(N) * 60 + 4096);
    out.resize(sizeof(FileHeader), 0);

    // 1. Cold records
    uint64_t off_cold = align64(out.size());
    out.resize(off_cold, 0);
    if (N > 0) {
        size_t cold_bytes = static_cast<size_t>(N) * sizeof(ColdRecord);
        out.resize(off_cold + cold_bytes);
        std::memcpy(out.data() + off_cold, cold.data(), cold_bytes);
    }
    cold.clear();
    cold.shrink_to_fit();

    // 2. Global spatial index
    uint64_t off_global = align64(out.size());
    global_idx.serialize(out);

    // 3. Token strings
    uint64_t off_tok_strings = align64(out.size());
    out.resize(off_tok_strings, 0);
    std::vector<uint32_t> tok_str_off(T);
    for (uint32_t t = 0; t < T; ++t) {
        tok_str_off[t] = static_cast<uint32_t>(out.size() - off_tok_strings);
        out.insert(out.end(), token_names[t].begin(), token_names[t].end());
        out.push_back('\0');
    }

    // 4. Token hash table placeholder
    uint32_t hash_cap = 1;
    while (hash_cap < std::max<uint32_t>(4, T * 2)) hash_cap <<= 1;
    uint64_t off_tok_table = align64(out.size());
    out.resize(off_tok_table + static_cast<size_t>(hash_cap) * sizeof(TokenHashEntry), 0);

    std::vector<TokenHashEntry> htable(hash_cap);
    std::memset(htable.data(), 0, htable.size() * sizeof(TokenHashEntry));

    // 5. Per-token slabs / spatial indexes
    for (uint32_t t = 0; t < T; ++t) {
        TokenHashEntry e{};
        e.hash = fnv1a_64(token_names[t].data(), token_names[t].size());
        e.str_offset = tok_str_off[t];
        e.str_len = static_cast<uint32_t>(token_names[t].size());

        if (T == 1) {
            e.count = N;
            e.mode = 2; // alias global
            e.data_offset = off_global;
        } else {
            uint32_t cnt = static_cast<uint32_t>(token_pts[t].size());
            e.count = cnt;
            if (cnt <= SMALL_TOKEN_LIMIT) {
                e.mode = 0; // flat AoSoA SIMD slab
                uint64_t slab_off = align64(out.size());
                uint32_t cnt4 = align4(cnt);
                size_t fbytes = static_cast<size_t>(cnt4) * sizeof(float);
                size_t gbytes = static_cast<size_t>(cnt4) * sizeof(uint32_t);
                out.resize(slab_off + 3 * fbytes + gbytes, 0);

                float* px = reinterpret_cast<float*>(out.data() + slab_off);
                float* py = reinterpret_cast<float*>(out.data() + slab_off + fbytes);
                float* pz = reinterpret_cast<float*>(out.data() + slab_off + 2 * fbytes);
                uint32_t* pg = reinterpret_cast<uint32_t*>(out.data() + slab_off + 3 * fbytes);
                for (uint32_t i = 0; i < cnt; ++i) {
                    px[i] = token_pts[t][i].x;
                    py[i] = token_pts[t][i].y;
                    pz[i] = token_pts[t][i].z;
                    pg[i] = token_pts[t][i].orig_idx;
                }
                for (uint32_t i = cnt; i < cnt4; ++i) {
                    px[i] = 100.0f; py[i] = 100.0f; pz[i] = 100.0f; pg[i] = 0;
                }
                e.data_offset = slab_off;
            } else {
                e.mode = 1; // dedicated 4-ary cap tree
                BuiltSpatialIndex tidx;
                tidx.build(token_pts[t], false);
                e.data_offset = align64(out.size());
                tidx.serialize(out);
            }
            token_pts[t].clear();
            token_pts[t].shrink_to_fit();
        }

        uint32_t slot = static_cast<uint32_t>(e.hash & (hash_cap - 1));
        while (htable[slot].hash != 0) slot = (slot + 1) & (hash_cap - 1);
        htable[slot] = e;
    }

    std::memcpy(out.data() + off_tok_table, htable.data(), htable.size() * sizeof(TokenHashEntry));

    // Write FileHeader
    FileHeader fh{};
    fh.magic = FILE_MAGIC;
    fh.version = FILE_VERSION;
    fh.flags = (T > 1) ? 1u : 0u;
    fh.num_points = N;
    fh.num_tokens = T;
    fh.token_hash_cap = hash_cap;
    fh.off_cold_records = off_cold;
    fh.off_global_index = off_global;
    fh.off_token_table = off_tok_table;
    fh.off_token_strings = off_tok_strings;
    std::memcpy(out.data(), &fh, sizeof(fh));

    FILE* outf = std::fopen(index_path, "wb");
    if (!outf) {
        std::fprintf(stderr, "error: cannot write index file: %s\n", index_path);
        return 1;
    }
    if (std::fwrite(out.data(), 1, out.size(), outf) != out.size()) {
        std::fprintf(stderr, "error: short write to index file\n");
        std::fclose(outf);
        return 1;
    }
    std::fclose(outf);
    return 0;
}

// ============================================================================
// Query Engine (Zero-Copy mmap + ARM NEON 4-ary Cap & AoSoA Leaf Screening)
// ============================================================================

struct Hit {
    double dist;
    uint64_t id;
};

struct HitWorse {
    // Returns true if a is WORSE than b (for max-heap so worst is at top)
    bool operator()(const Hit& a, const Hit& b) const {
        if (a.dist != b.dist) return a.dist < b.dist;
        return a.id < b.id;
    }
};

struct HitBetter {
    bool operator()(const Hit& a, const Hit& b) const {
        if (a.dist != b.dist) return a.dist < b.dist;
        return a.id < b.id;
    }
};

struct HeapItem {
    float lb;
    uint32_t idx; // bit 31 = leaf, else internal node
};

struct QueryScratch {
    std::vector<HeapItem> pq;
    std::vector<uint32_t> dfs_stack;
    std::vector<Hit> hits;

    QueryScratch() {
        pq.reserve(4096);
        dfs_stack.reserve(1024);
        hits.reserve(1024);
    }

    inline void pq_push(float lb, uint32_t idx) {
        size_t i = pq.size();
        pq.push_back({lb, idx});
        while (i > 0) {
            size_t p = (i - 1) >> 1;
            if (pq[p].lb <= pq[i].lb) break;
            std::swap(pq[p], pq[i]);
            i = p;
        }
    }

    inline HeapItem pq_pop() {
        HeapItem top = pq[0];
        HeapItem last = pq.back();
        pq.pop_back();
        size_t n = pq.size();
        if (n > 0) {
            size_t i = 0;
            while (true) {
                size_t l = (i << 1) + 1;
                if (l >= n) break;
                size_t r = l + 1;
                size_t best = (r < n && pq[r].lb < pq[l].lb) ? r : l;
                if (last.lb <= pq[best].lb) break;
                pq[i] = pq[best];
                i = best;
            }
            pq[i] = last;
        }
        return top;
    }
};

class MappedIndex {
public:
    const uint8_t* base = nullptr;
    size_t file_size = 0;
    const FileHeader* hdr = nullptr;
    const ColdRecord* cold = nullptr;
    const TokenHashEntry* tok_table = nullptr;
    const char* tok_strings = nullptr;

    bool open_file(const char* path) {
        int fd = ::open(path, O_RDONLY);
        if (fd < 0) return false;
        struct stat st{};
        if (::fstat(fd, &st) != 0 || st.st_size < static_cast<off_t>(sizeof(FileHeader))) {
            ::close(fd);
            return false;
        }
        file_size = static_cast<size_t>(st.st_size);
        void* p = ::mmap(nullptr, file_size, PROT_READ, MAP_PRIVATE, fd, 0);
        ::close(fd);
        if (p == MAP_FAILED) return false;
        base = static_cast<const uint8_t*>(p);
        hdr = reinterpret_cast<const FileHeader*>(base);
        if (hdr->magic != FILE_MAGIC || hdr->version != FILE_VERSION) {
            ::munmap(const_cast<uint8_t*>(base), file_size);
            base = nullptr;
            return false;
        }
        cold = reinterpret_cast<const ColdRecord*>(base + hdr->off_cold_records);
        tok_table = reinterpret_cast<const TokenHashEntry*>(base + hdr->off_token_table);
        tok_strings = reinterpret_cast<const char*>(base + hdr->off_token_strings);
        return true;
    }

    ~MappedIndex() {
        if (base) ::munmap(const_cast<uint8_t*>(base), file_size);
    }

    const TokenHashEntry* lookup_token(const char* tok, size_t len) const {
        if (hdr->num_tokens == 0) return nullptr;
        uint64_t h = fnv1a_64(tok, len);
        uint32_t mask = hdr->token_hash_cap - 1;
        uint32_t slot = static_cast<uint32_t>(h & mask);
        while (true) {
            const TokenHashEntry& e = tok_table[slot];
            if (e.hash == 0) return nullptr;
            if (e.hash == h && e.str_len == len &&
                std::memcmp(tok_strings + e.str_offset, tok, len) == 0) {
                return &e;
            }
            slot = (slot + 1) & mask;
        }
    }

    inline void eval_candidate(uint32_t gidx, double qlat, double qlon,
                               uint32_t k, double radius,
                               float& thresh_chord, float& thresh_chord2,
                               std::vector<Hit>& hits) const {
        const ColdRecord& r = cold[gidx];
        double d = exact_distance(qlat, qlon, r.lat, r.lon);
        if (radius >= 0.0 && d > radius) return;

        if (k == 0) {
            hits.push_back({d, r.id});
            return;
        }
        if (hits.size() < k) {
            hits.push_back({d, r.id});
            std::push_heap(hits.begin(), hits.end(), HitWorse{});
            if (hits.size() == k) {
                thresh_chord = meters_to_chord_bound(hits.front().dist);
                thresh_chord2 = thresh_chord * thresh_chord;
            }
        } else {
            const Hit& worst = hits.front();
            if (d < worst.dist || (d == worst.dist && r.id < worst.id)) {
                std::pop_heap(hits.begin(), hits.end(), HitWorse{});
                hits.back() = {d, r.id};
                std::push_heap(hits.begin(), hits.end(), HitWorse{});
                thresh_chord = meters_to_chord_bound(hits.front().dist);
                thresh_chord2 = thresh_chord * thresh_chord;
            }
        }
    }

    inline void scan_slab(const float* px, const float* py, const float* pz,
                          const uint32_t* pg, uint32_t point_offset, uint32_t count,
                          float qx, float qy, float qz,
                          double qlat, double qlon, uint32_t k, double radius,
                          float& thresh_chord, float& thresh_chord2,
                          std::vector<Hit>& hits) const {
        uint32_t cnt4 = align4(count);
#if SPHERA_NEON
        float32x4_t vqx = vdupq_n_f32(qx);
        float32x4_t vqy = vdupq_n_f32(qy);
        float32x4_t vqz = vdupq_n_f32(qz);
        float32x4_t vt2 = vdupq_n_f32(thresh_chord2);

        for (uint32_t i = 0; i < cnt4; i += 4) {
            float32x4_t dx = vsubq_f32(vqx, vld1q_f32(px + i));
            float32x4_t dy = vsubq_f32(vqy, vld1q_f32(py + i));
            float32x4_t dz = vsubq_f32(vqz, vld1q_f32(pz + i));
            float32x4_t d2 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
            uint32x4_t m = vcleq_f32(d2, vt2);
            if (vmaxvq_u32(m) != 0) {
                uint32_t lanes[4];
                vst1q_u32(lanes, m);
                for (uint32_t j = 0; j < 4; ++j) {
                    if (lanes[j] && (i + j) < count) {
                        uint32_t gidx = pg ? pg[i + j] : (point_offset + i + j);
                        eval_candidate(gidx, qlat, qlon, k, radius, thresh_chord, thresh_chord2, hits);
                        vt2 = vdupq_n_f32(thresh_chord2);
                    }
                }
            }
        }
#else
        for (uint32_t i = 0; i < count; ++i) {
            float dx = qx - px[i];
            float dy = qy - py[i];
            float dz = qz - pz[i];
            float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 <= thresh_chord2) {
                uint32_t gidx = pg ? pg[i] : (point_offset + i);
                eval_candidate(gidx, qlat, qlon, k, radius, thresh_chord, thresh_chord2, hits);
            }
        }
#endif
    }

    inline void eval_cap_node(const CapBounds& cb, float qx, float qy, float qz, float out_lb[4]) const {
#if SPHERA_NEON
        float32x4_t dx = vsubq_f32(vdupq_n_f32(qx), vld1q_f32(cb.cx));
        float32x4_t dy = vsubq_f32(vdupq_n_f32(qy), vld1q_f32(cb.cy));
        float32x4_t dz = vsubq_f32(vdupq_n_f32(qz), vld1q_f32(cb.cz));
        float32x4_t d2 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
        float32x4_t d  = vsqrtq_f32(d2);
        float32x4_t lb = vmaxq_f32(vdupq_n_f32(0.0f), vsubq_f32(d, vld1q_f32(cb.rc)));
        vst1q_f32(out_lb, lb);
#else
        for (int c = 0; c < 4; ++c) {
            float dx = qx - cb.cx[c];
            float dy = qy - cb.cy[c];
            float dz = qz - cb.cz[c];
            float d = std::sqrt(dx * dx + dy * dy + dz * dz);
            float lb = d - cb.rc[c];
            out_lb[c] = (lb > 0.0f) ? lb : 0.0f;
        }
#endif
    }

    void search_spatial_index(const uint8_t* idx_base,
                              double qlat, double qlon, float qx, float qy, float qz,
                              uint32_t k, double radius, QueryScratch& sc) const {
        const auto* sh = reinterpret_cast<const SpatialIndexHeader*>(idx_base);
        if (sh->num_points == 0) return;

        const auto* bounds = reinterpret_cast<const CapBounds*>(idx_base + sh->off_cap_bounds);
        const auto* children = reinterpret_cast<const CapChildren*>(idx_base + sh->off_cap_children);
        const auto* lmeta = reinterpret_cast<const LeafMeta*>(idx_base + sh->off_leaf_meta);
        const uint8_t* ldata = idx_base + sh->off_leaf_data;
        const bool is_global = (sh->is_global != 0);

        float thresh_chord = meters_to_chord_bound(radius);
        float thresh_chord2 = thresh_chord * thresh_chord;

        auto scan_leaf = [&](uint32_t leaf_idx) {
            const LeafMeta& lm = lmeta[leaf_idx];
            uint32_t cnt4 = align4(lm.count);
            size_t fbytes = static_cast<size_t>(cnt4) * sizeof(float);
            const uint8_t* ptr = ldata + lm.data_byte_off;
            const float* px = reinterpret_cast<const float*>(ptr);
            const float* py = reinterpret_cast<const float*>(ptr + fbytes);
            const float* pz = reinterpret_cast<const float*>(ptr + 2 * fbytes);
            const uint32_t* pg = is_global ? nullptr
                                           : reinterpret_cast<const uint32_t*>(ptr + 3 * fbytes);
            scan_slab(px, py, pz, pg, lm.point_offset, lm.count,
                      qx, qy, qz, qlat, qlon, k, radius, thresh_chord, thresh_chord2, sc.hits);
        };

        if (sh->num_nodes == 0) {
            scan_leaf(0);
            return;
        }

        if (k == 0) {
            // Unlimited k: stack-based DFS (no priority queue overhead)
            sc.dfs_stack.clear();
            sc.dfs_stack.push_back(0u);
            while (!sc.dfs_stack.empty()) {
                uint32_t u = sc.dfs_stack.back();
                sc.dfs_stack.pop_back();
                float lbs[4];
                eval_cap_node(bounds[u], qx, qy, qz, lbs);
                const CapChildren& cc = children[u];
                for (int c = 0; c < 4; ++c) {
                    uint32_t ch = cc.child[c];
                    if (ch == INVALID_CHILD) continue;
                    if (lbs[c] > thresh_chord) continue;
                    if (ch & LEAF_BIT) {
                        scan_leaf(ch & ~LEAF_BIT);
                    } else {
                        sc.dfs_stack.push_back(ch);
                    }
                }
            }
        } else {
            // Best-first search with exact lower-bound stopping
            sc.pq.clear();
            sc.pq_push(0.0f, 0u);
            while (!sc.pq.empty()) {
                HeapItem cur = sc.pq_pop();
                if (cur.lb > thresh_chord) break;
                if (cur.idx & LEAF_BIT) {
                    scan_leaf(cur.idx & ~LEAF_BIT);
                } else {
                    float lbs[4];
                    eval_cap_node(bounds[cur.idx], qx, qy, qz, lbs);
                    const CapChildren& cc = children[cur.idx];
                    for (int c = 0; c < 4; ++c) {
                        uint32_t ch = cc.child[c];
                        if (ch == INVALID_CHILD) continue;
                        if (lbs[c] <= thresh_chord) {
                            sc.pq_push(lbs[c], ch);
                        }
                    }
                }
            }
        }
    }

    void query(double qlat, double qlon, uint32_t k, double radius,
               const char* tok, size_t tok_len, QueryScratch& sc) const {
        sc.hits.clear();
        if (hdr->num_points == 0) return;

        float qx, qy, qz;
        latlon_to_unit_f32(qlat, qlon, qx, qy, qz);

        if (tok_len == 1 && tok[0] == '-') {
            search_spatial_index(base + hdr->off_global_index, qlat, qlon, qx, qy, qz, k, radius, sc);
        } else {
            const TokenHashEntry* te = lookup_token(tok, tok_len);
            if (!te || te->count == 0) return;
            if (te->mode == 2) {
                search_spatial_index(base + hdr->off_global_index, qlat, qlon, qx, qy, qz, k, radius, sc);
            } else if (te->mode == 0) {
                float thresh_chord = meters_to_chord_bound(radius);
                float thresh_chord2 = thresh_chord * thresh_chord;
                uint32_t cnt4 = align4(te->count);
                size_t fbytes = static_cast<size_t>(cnt4) * sizeof(float);
                const uint8_t* ptr = base + te->data_offset;
                const float* px = reinterpret_cast<const float*>(ptr);
                const float* py = reinterpret_cast<const float*>(ptr + fbytes);
                const float* pz = reinterpret_cast<const float*>(ptr + 2 * fbytes);
                const uint32_t* pg = reinterpret_cast<const uint32_t*>(ptr + 3 * fbytes);
                scan_slab(px, py, pz, pg, 0, te->count,
                          qx, qy, qz, qlat, qlon, k, radius, thresh_chord, thresh_chord2, sc.hits);
            } else {
                search_spatial_index(base + te->data_offset, qlat, qlon, qx, qy, qz, k, radius, sc);
            }
        }

        std::sort(sc.hits.begin(), sc.hits.end(), HitBetter{});
    }
};

static int cmd_query(const char* index_path) {
    MappedIndex idx;
    if (!idx.open_file(index_path)) {
        std::fprintf(stderr, "error: cannot open index: %s\n", index_path);
        return 1;
    }

    QueryScratch sc;
    std::string out_line;
    out_line.reserve(4096);
    char buf[4096];

    while (std::fgets(buf, sizeof(buf), stdin)) {
        size_t len = std::strlen(buf);
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) --len;
        if (len == 0) continue;
        buf[len] = '\0';

        const char* p = buf;
        char* next = nullptr;
        double lat = std::strtod(p, &next);
        p = (*next == '\t') ? next + 1 : next;

        double lon = std::strtod(p, &next);
        p = (*next == '\t') ? next + 1 : next;

        uint32_t k = static_cast<uint32_t>(std::strtoull(p, &next, 10));
        p = (*next == '\t') ? next + 1 : next;

        double radius = std::strtod(p, &next);
        p = (*next == '\t') ? next + 1 : next;

        const char* tok = p;
        size_t tok_len = len - static_cast<size_t>(tok - buf);

        idx.query(lat, lon, k, radius, tok, tok_len, sc);

        out_line.clear();
        char numbuf[32];
        for (size_t i = 0; i < sc.hits.size(); ++i) {
            if (i > 0) out_line.push_back(' ');
            int n = std::snprintf(numbuf, sizeof(numbuf), "%llu",
                                  static_cast<unsigned long long>(sc.hits[i].id));
            out_line.append(numbuf, static_cast<size_t>(n));
        }
        out_line.push_back('\n');
        std::fwrite(out_line.data(), 1, out_line.size(), stdout);
        std::fflush(stdout);
    }
    return 0;
}

static int cmd_encode() {
    char buf[1024];
    while (std::fgets(buf, sizeof(buf), stdin)) {
        size_t len = std::strlen(buf);
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) --len;
        if (len == 0) continue;
        buf[len] = '\0';

        const char* p = buf;
        char* next = nullptr;
        double lat = std::strtod(p, &next);
        p = (*next == '\t') ? next + 1 : next;
        double lon = std::strtod(p, &next);
        p = (*next == '\t') ? next + 1 : next;
        double err = std::strtod(p, &next);

        std::string code = encode_point(lat, lon, err);
        code.push_back('\n');
        std::fwrite(code.data(), 1, code.size(), stdout);
        std::fflush(stdout);
    }
    return 0;
}

static int cmd_decode() {
    char buf[1024];
    char out[128];
    while (std::fgets(buf, sizeof(buf), stdin)) {
        size_t len = std::strlen(buf);
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) --len;
        if (len == 0) continue;
        double lat = 0.0, lon = 0.0;
        if (!decode_point(buf, len, lat, lon)) {
            std::fprintf(stderr, "error: invalid code\n");
            return 1;
        }
        int n = std::snprintf(out, sizeof(out), "%.10f\t%.10f\n", lat, lon);
        std::fwrite(out, 1, static_cast<size_t>(n), stdout);
        std::fflush(stdout);
    }
    return 0;
}

} // namespace sphera

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: run <build|query|encode|decode> ...\n");
        return 1;
    }
    const char* cmd = argv[1];
    if (std::strcmp(cmd, "build") == 0) {
        if (argc != 4) {
            std::fprintf(stderr, "usage: run build POINTS INDEX\n");
            return 1;
        }
        return sphera::cmd_build(argv[2], argv[3]);
    }
    if (std::strcmp(cmd, "query") == 0) {
        if (argc != 3) {
            std::fprintf(stderr, "usage: run query INDEX\n");
            return 1;
        }
        return sphera::cmd_query(argv[2]);
    }
    if (std::strcmp(cmd, "encode") == 0) {
        return sphera::cmd_encode();
    }
    if (std::strcmp(cmd, "decode") == 0) {
        return sphera::cmd_decode();
    }
    std::fprintf(stderr, "unknown command: %s\n", cmd);
    return 1;
}
