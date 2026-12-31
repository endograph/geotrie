#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <limits>
#include <queue>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace geotrie {

static constexpr double EARTH_RADIUS = 6371000.0;
static constexpr double PI = 3.14159265358979323846;
static constexpr double HALF_PI = PI * 0.5;
static constexpr double DEG2RAD = PI / 180.0;
static constexpr double RAD2DEG = 180.0 / PI;
static constexpr uint32_t LEAF_SIZE = 64;
static constexpr uint32_t INVALID_NODE = 0xFFFFFFFFu;

// ASCII-sorted 64-character URL-safe alphabet:
// '-' (45) < '0'-'9' (48-57) < 'A'-'Z' (65-90) < '_' (95) < 'a'-'z' (97-122)
static constexpr char ALPHABET[65] =
    "-0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_abcdefghijklmnopqrstuvwxyz";

inline int8_t decode_char(unsigned char c) {
    if (c == '-') return 0;
    if (c >= '0' && c <= '9') return static_cast<int8_t>(1 + (c - '0'));
    if (c >= 'A' && c <= 'Z') return static_cast<int8_t>(11 + (c - 'A'));
    if (c == '_') return 37;
    if (c >= 'a' && c <= 'z') return static_cast<int8_t>(38 + (c - 'a'));
    return -1;
}

inline double py_mod(double a, double m) {
    double r = std::fmod(a, m);
    if (r < 0.0) r += m;
    return r;
}

// Exact spherical distance matching the oracle formula (sphere radius 6371000 m),
// canonicalizing date-line (+180 -> -180) and pole longitudes.
inline double exact_distance(double a, double b, double x, double y) {
    if (b == 180.0) b = -180.0;
    if (y == 180.0) y = -180.0;
    if (a == x && (std::fabs(a) == 90.0 || py_mod(b - y, 360.0) == 0.0)) {
        return 0.0;
    }
    if (std::fabs(a) == 90.0 || std::fabs(x) == 90.0) {
        return EARTH_RADIUS * (std::fabs(a - x) * DEG2RAD);
    }
    double d = (py_mod(y - b + 180.0, 360.0) - 180.0) * DEG2RAD;
    double p = a * DEG2RAD;
    double q = x * DEG2RAD;
    double sp = std::sin((p - q) * 0.5);
    double sd = std::sin(d * 0.5);
    double h = sp * sp + std::cos(p) * std::cos(q) * sd * sd;
    if (h > 1.0) h = 1.0;
    if (h < 0.0) h = 0.0;
    return (2.0 * EARTH_RADIUS) * std::asin(std::sqrt(h));
}

struct Vec3 {
    double x, y, z;
};

inline Vec3 latlon_to_xyz(double lat, double lon) {
    if (lon == 180.0) lon = -180.0;
    if (lat == 90.0) return {0.0, 0.0, 1.0};
    if (lat == -90.0) return {0.0, 0.0, -1.0};
    double p = lat * DEG2RAD;
    double l = lon * DEG2RAD;
    double cp = std::cos(p);
    return {cp * std::cos(l), cp * std::sin(l), std::sin(p)};
}

inline void xyz_to_latlon(const Vec3& v, double& lat, double& lon) {
    double norm = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    double x = v.x / norm;
    double y = v.y / norm;
    double z = std::clamp(v.z / norm, -1.0, 1.0);
    lat = std::asin(z) * RAD2DEG;
    if (std::fabs(lat) >= 90.0) {
        lat = (lat > 0.0) ? 90.0 : -90.0;
        lon = 0.0;
        return;
    }
    lon = std::atan2(y, x) * RAD2DEG;
    if (lon == 180.0) lon = -180.0;
    if (lon < -180.0) lon = -180.0;
    if (lon > 180.0) lon = 180.0;
}

// Cube-face projection (S2-style 6 faces) + atan warp for near-uniform cell radius.
inline void xyz_to_face_uv(const Vec3& v, int& face, double& u, double& v_coord) {
    double ax = std::fabs(v.x);
    double ay = std::fabs(v.y);
    double az = std::fabs(v.z);
    if (ax >= ay && ax >= az) {
        if (v.x >= 0.0) {
            face = 0;
            u = v.y / v.x;
            v_coord = v.z / v.x;
        } else {
            face = 3;
            u = -v.y / (-v.x);
            v_coord = v.z / (-v.x);
        }
    } else if (ay >= az) {
        if (v.y >= 0.0) {
            face = 1;
            u = -v.x / v.y;
            v_coord = v.z / v.y;
        } else {
            face = 4;
            u = v.x / (-v.y);
            v_coord = v.z / (-v.y);
        }
    } else {
        if (v.z >= 0.0) {
            face = 2;
            u = -v.x / v.z;
            v_coord = -v.y / v.z;
        } else {
            face = 5;
            u = v.x / (-v.z);
            v_coord = -v.y / (-v.z);
        }
    }
}

inline Vec3 face_uv_to_xyz(int face, double u, double v) {
    switch (face) {
        case 0: return { 1.0,  u,  v};
        case 1: return {  -u, 1.0,  v};
        case 2: return {  -u, -v, 1.0};
        case 3: return {-1.0, -u,  v};
        case 4: return {   u,-1.0,  v};
        default: return {  u, -v,-1.0};
    }
}

inline double uv_to_st(double u) {
    double s = 0.5 + (2.0 / PI) * std::atan(u);
    return std::clamp(s, 0.0, 1.0);
}

inline double st_to_uv(double s) {
    return std::tan((s - 0.5) * HALF_PI);
}

// 30-level (60-bit) 2D Hilbert curve bijection on [0, 2^30 - 1]^2.
inline uint64_t xy_to_hilbert(uint32_t x, uint32_t y) {
    uint64_t d = 0;
    for (int s = 29; s >= 0; --s) {
        uint32_t rx = (x >> s) & 1u;
        uint32_t ry = (y >> s) & 1u;
        uint32_t quad = (rx << 1) | (rx ^ ry);
        d = (d << 2) | quad;
        if (ry == 0) {
            if (rx == 1) {
                uint32_t mask = (1u << s) - 1u;
                x ^= mask;
                y ^= mask;
            }
            std::swap(x, y);
        }
    }
    return d;
}

inline void hilbert_to_xy(uint64_t d, uint32_t& x, uint32_t& y) {
    x = 0;
    y = 0;
    for (int s = 0; s < 30; ++s) {
        uint32_t quad = static_cast<uint32_t>((d >> (2 * s)) & 3u);
        uint32_t rx = (quad >> 1) & 1u;
        uint32_t ry = (quad ^ rx) & 1u;
        if (ry == 0) {
            if (rx == 1) {
                uint32_t mask = (1u << s) - 1u;
                x ^= mask;
                y ^= mask;
            }
            std::swap(x, y);
        }
        x |= (rx << s);
        y |= (ry << s);
    }
}

// Full 63-bit spatial Hilbert key: [face:3 bits (62..60)][hilbert60:60 bits (59..0)]
inline uint64_t xyz_to_key(const Vec3& vec) {
    int face = 0;
    double u = 0.0, v = 0.0;
    xyz_to_face_uv(vec, face, u, v);
    double s = uv_to_st(u);
    double t = uv_to_st(v);
    constexpr double SCALE = static_cast<double>(1ULL << 30);
    uint32_t ix = static_cast<uint32_t>(std::min(s * SCALE, SCALE - 1.0));
    uint32_t iy = static_cast<uint32_t>(std::min(t * SCALE, SCALE - 1.0));
    uint64_t h = xy_to_hilbert(ix, iy);
    return (static_cast<uint64_t>(face) << 60) | h;
}

inline uint64_t latlon_to_key(double lat, double lon) {
    return xyz_to_key(latlon_to_xyz(lat, lon));
}

// Guaranteed worst-case center-to-corner great-circle error (meters) for
// length c in [1..10], where b = 6*c - 3 Hilbert bits.
// Verified numerically across all faces and both rectangle orientations:
// c=4 (b=21): 6092.97 m, c=6 (b=33): 95.23 m, c=8 (b=45): 1.50 m.
static constexpr double MAX_ERR_BY_LEN[11] = {
    20015087.0, // unused (len 0)
    3130000.0,  // len 1  (b=3)
    391000.0,   // len 2  (b=9)
    48900.0,    // len 3  (b=15)
    6100.0,     // len 4  (b=21) <= 10000 m
    763.0,      // len 5  (b=27)
    95.5,       // len 6  (b=33) <= 100 m
    12.0,       // len 7  (b=39)
    1.51,       // len 8  (b=45) <= 3 m
    0.19,       // len 9  (b=51)
    0.025       // len 10 (b=57)
};

inline bool decode_code(std::string_view code, double& lat, double& lon) {
    size_t len = code.size();
    if (len < 1 || len > 10) return false;
    int8_t v0 = decode_char(static_cast<unsigned char>(code[0]));
    if (v0 < 0 || v0 >= 48) return false;
    int face = v0 >> 3;
    uint64_t prefix = static_cast<uint64_t>(v0 & 7);
    for (size_t i = 1; i < len; ++i) {
        int8_t vi = decode_char(static_cast<unsigned char>(code[i]));
        if (vi < 0) return false;
        prefix = (prefix << 6) | static_cast<uint64_t>(vi);
    }
    int b = static_cast<int>(6 * len - 3); // always odd: 3, 9, 15, ..., 57
    int L1 = (b + 1) / 2;                  // level of the two half-squares
    uint32_t step = 1u << (30 - L1);
    uint64_t da = prefix << (60 - b);
    uint64_t db = da | (1ULL << (60 - b - 1));
    uint32_t xa = 0, ya = 0, xb = 0, yb = 0;
    hilbert_to_xy(da, xa, ya);
    hilbert_to_xy(db, xb, yb);
    uint32_t mask = ~(step - 1u);
    uint32_t ax = xa & mask;
    uint32_t ay = ya & mask;
    uint32_t bx = xb & mask;
    uint32_t by = yb & mask;
    constexpr double INV_SCALE = 1.0 / static_cast<double>(1ULL << 30);
    double s = 0.5 * (static_cast<double>(ax) + static_cast<double>(bx) + static_cast<double>(step)) * INV_SCALE;
    double t = 0.5 * (static_cast<double>(ay) + static_cast<double>(by) + static_cast<double>(step)) * INV_SCALE;
    Vec3 xyz = face_uv_to_xyz(face, st_to_uv(s), st_to_uv(t));
    xyz_to_latlon(xyz, lat, lon);
    return true;
}

inline std::string encode_key_len(uint64_t key, int len) {
    std::string out(static_cast<size_t>(len), '-');
    out[0] = ALPHABET[(key >> 57) & 63u];
    for (int i = 1; i < len; ++i) {
        int shift = 57 - 6 * i;
        out[static_cast<size_t>(i)] = ALPHABET[(key >> shift) & 63u];
    }
    return out;
}

inline std::string encode_point(double lat, double lon, double max_err) {
    uint64_t key = latlon_to_key(lat, lon);
    int len = 10;
    for (int c = 1; c <= 10; ++c) {
        if (MAX_ERR_BY_LEN[c] <= max_err) {
            len = c;
            break;
        }
    }
    // Defense-in-depth verification against exact spherical distance
    while (len < 10) {
        std::string code = encode_key_len(key, len);
        double dlat = 0.0, dlon = 0.0;
        decode_code(code, dlat, dlon);
        if (exact_distance(lat, lon, dlat, dlon) <= max_err) {
            return code;
        }
        ++len;
    }
    return encode_key_len(key, 10);
}

// ============================================================================
// Binary Index Format
// ============================================================================

struct alignas(8) IndexHeader {
    char magic[8];
    uint32_t version;
    uint32_t flags;
    uint64_t num_points;
    uint64_t num_tokens;
    uint64_t num_global_nodes;
    uint64_t num_token_nodes;
    uint64_t token_strings_bytes;
    uint64_t reserved;
};
static_assert(sizeof(IndexHeader) == 64, "IndexHeader must be 64 bytes");

struct alignas(4) TrieNode {
    float min_x, max_x;
    float min_y, max_y;
    float min_z, max_z;
    uint32_t a;        // leaf: start index; internal: left child node index
    uint32_t b;        // leaf: end index; internal: right child node index
    uint8_t is_leaf;   // 1 = leaf, 0 = internal
    uint8_t split_bit; // bit position (0..62) where left/right Hilbert keys diverge
    uint16_t pad;
    uint32_t count;    // point count in subtree
};
static_assert(sizeof(TrieNode) == 40, "TrieNode must be 40 bytes");

struct alignas(4) TokenEntry {
    uint32_t str_off;
    uint32_t str_len;
    uint32_t post_start;
    uint32_t post_end;
    uint32_t root_node; // INVALID_NODE if df <= LEAF_SIZE
    uint32_t pad;
};
static_assert(sizeof(TokenEntry) == 24, "TokenEntry must be 24 bytes");

inline uint64_t align8(uint64_t v) {
    return (v + 7ULL) & ~7ULL;
}

// Conservative AABB outward expansion so true double unit vectors are strictly inside.
static constexpr float AABB_EPS = 1e-6f;

struct RawPoint {
    uint64_t key;
    uint64_t id;
    double lat;
    double lon;
    float x, y, z;
    uint32_t token_id;
};

// Build a path-compressed binary prefix trie over sorted Hilbert keys.
// `get_key(idx)` returns the 63-bit Hilbert key at position `idx`,
// `get_xyz(idx)` returns the float32 unit vector pointer for position `idx`.
template <typename GetKey, typename GetXYZ>
uint32_t build_prefix_trie(std::vector<TrieNode>& nodes,
                           uint32_t start, uint32_t end,
                           const GetKey& get_key,
                           const GetXYZ& get_xyz) {
    uint32_t my_idx = static_cast<uint32_t>(nodes.size());
    nodes.emplace_back();

    uint64_t k_first = get_key(start);
    uint64_t k_last = get_key(end - 1);

    if (end - start <= LEAF_SIZE || k_first == k_last) {
        float min_x = 2.0f, max_x = -2.0f;
        float min_y = 2.0f, max_y = -2.0f;
        float min_z = 2.0f, max_z = -2.0f;
        for (uint32_t i = start; i < end; ++i) {
            const float* p = get_xyz(i);
            if (p[0] < min_x) min_x = p[0];
            if (p[0] > max_x) max_x = p[0];
            if (p[1] < min_y) min_y = p[1];
            if (p[1] > max_y) max_y = p[1];
            if (p[2] < min_z) min_z = p[2];
            if (p[2] > max_z) max_z = p[2];
        }
        TrieNode& n = nodes[my_idx];
        n.min_x = min_x - AABB_EPS;
        n.max_x = max_x + AABB_EPS;
        n.min_y = min_y - AABB_EPS;
        n.max_y = max_y + AABB_EPS;
        n.min_z = min_z - AABB_EPS;
        n.max_z = max_z + AABB_EPS;
        n.a = start;
        n.b = end;
        n.is_leaf = 1;
        n.split_bit = 0;
        n.pad = 0;
        n.count = end - start;
        return my_idx;
    }

    uint64_t diff = k_first ^ k_last;
    int bit = 63 - __builtin_clzll(diff);
    uint64_t bit_mask = 1ULL << bit;

    // Binary search for first element with bit `bit` set.
    uint32_t lo = start, hi = end;
    while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        if ((get_key(mid) & bit_mask) == 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    uint32_t mid = lo;
    // Sanity guard (always holds because keys are sorted and k_first != k_last)
    if (mid <= start || mid >= end) {
        mid = start + ((end - start) >> 1);
    }

    uint32_t left = build_prefix_trie(nodes, start, mid, get_key, get_xyz);
    uint32_t right = build_prefix_trie(nodes, mid, end, get_key, get_xyz);

    TrieNode& n = nodes[my_idx];
    const TrieNode& ln = nodes[left];
    const TrieNode& rn = nodes[right];
    n.min_x = std::min(ln.min_x, rn.min_x);
    n.max_x = std::max(ln.max_x, rn.max_x);
    n.min_y = std::min(ln.min_y, rn.min_y);
    n.max_y = std::max(ln.max_y, rn.max_y);
    n.min_z = std::min(ln.min_z, rn.min_z);
    n.max_z = std::max(ln.max_z, rn.max_z);
    n.a = left;
    n.b = right;
    n.is_leaf = 0;
    n.split_bit = static_cast<uint8_t>(bit);
    n.pad = 0;
    n.count = end - start;
    return my_idx;
}

// ============================================================================
// Build Command
// ============================================================================

static int cmd_build(const char* points_path, const char* index_path) {
    FILE* fp = std::fopen(points_path, "rb");
    if (!fp) {
        std::fprintf(stderr, "error: cannot open points file '%s': %s\n",
                     points_path, std::strerror(errno));
        return 1;
    }

    // Read entire input file into memory for fast parsing.
    struct stat st{};
    if (fstat(fileno(fp), &st) != 0) {
        std::fprintf(stderr, "error: fstat failed on '%s'\n", points_path);
        std::fclose(fp);
        return 1;
    }
    size_t fsize = static_cast<size_t>(st.st_size);
    std::string buf(fsize, '\0');
    if (fsize > 0 && std::fread(buf.data(), 1, fsize, fp) != fsize) {
        std::fprintf(stderr, "error: failed to read '%s'\n", points_path);
        std::fclose(fp);
        return 1;
    }
    std::fclose(fp);

    // First pass: parse records and collect token strings.
    std::vector<RawPoint> pts;
    pts.reserve(fsize / 32 + 16);

    struct TokenRef {
        const char* ptr;
        uint32_t len;
    };
    std::vector<TokenRef> pt_tokens;
    pt_tokens.reserve(fsize / 32 + 16);

    const char* p = buf.data();
    const char* end = p + fsize;
    while (p < end) {
        if (*p == '\n' || *p == '\r') {
            ++p;
            continue;
        }
        char* next = nullptr;
        uint64_t id = std::strtoull(p, &next, 10);
        if (next == p || next >= end || *next != '\t') {
            std::fprintf(stderr, "error: malformed id in points file\n");
            return 1;
        }
        p = next + 1;

        double lat = std::strtod(p, &next);
        if (next == p || next >= end || *next != '\t') {
            std::fprintf(stderr, "error: malformed lat in points file\n");
            return 1;
        }
        p = next + 1;

        double lon = std::strtod(p, &next);
        if (next == p || next >= end || *next != '\t') {
            std::fprintf(stderr, "error: malformed lon in points file\n");
            return 1;
        }
        p = next + 1;

        const char* tstart = p;
        while (p < end && *p != '\n' && *p != '\r') ++p;
        uint32_t tlen = static_cast<uint32_t>(p - tstart);
        if (p < end && *p == '\r') ++p;
        if (p < end && *p == '\n') ++p;

        Vec3 v = latlon_to_xyz(lat, lon);
        uint64_t key = xyz_to_key(v);
        pts.push_back({key, id, lat, lon,
                       static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z),
                       0});
        pt_tokens.push_back({tstart, tlen});
    }

    const uint64_t N = pts.size();

    // Build sorted unique token dictionary.
    std::vector<uint32_t> order_tok(N);
    for (uint64_t i = 0; i < N; ++i) order_tok[i] = static_cast<uint32_t>(i);
    std::sort(order_tok.begin(), order_tok.end(), [&](uint32_t a, uint32_t b) {
        std::string_view sa(pt_tokens[a].ptr, pt_tokens[a].len);
        std::string_view sb(pt_tokens[b].ptr, pt_tokens[b].len);
        return sa < sb;
    });

    std::vector<TokenEntry> tokens;
    std::string token_strings;
    for (uint64_t i = 0; i < N; ) {
        uint32_t idx0 = order_tok[i];
        std::string_view sv(pt_tokens[idx0].ptr, pt_tokens[idx0].len);
        uint32_t tid = static_cast<uint32_t>(tokens.size());
        uint32_t soff = static_cast<uint32_t>(token_strings.size());
        token_strings.append(sv.data(), sv.size());
        tokens.push_back({soff, static_cast<uint32_t>(sv.size()), 0, 0, INVALID_NODE, 0});
        uint64_t j = i;
        while (j < N) {
            uint32_t idxj = order_tok[j];
            std::string_view svj(pt_tokens[idxj].ptr, pt_tokens[idxj].len);
            if (svj != sv) break;
            pts[idxj].token_id = tid;
            ++j;
        }
        i = j;
    }
    order_tok.clear();
    order_tok.shrink_to_fit();
    pt_tokens.clear();
    pt_tokens.shrink_to_fit();
    buf.clear();
    buf.shrink_to_fit();

    const uint64_t T = tokens.size();

    // Sort all points globally by (Hilbert key, id) — one spatial ordering from encoding to disk.
    std::sort(pts.begin(), pts.end(), [](const RawPoint& a, const RawPoint& b) {
        if (a.key != b.key) return a.key < b.key;
        return a.id < b.id;
    });

    // Separate hot/cold SoA columns.
    std::vector<float> xyz(N * 3);
    std::vector<double> lats(N);
    std::vector<double> lons(N);
    std::vector<uint64_t> ids(N);
    std::vector<uint64_t> keys(N);
    std::vector<uint32_t> tok_counts(T, 0);

    for (uint64_t i = 0; i < N; ++i) {
        xyz[3 * i + 0] = pts[i].x;
        xyz[3 * i + 1] = pts[i].y;
        xyz[3 * i + 2] = pts[i].z;
        lats[i] = pts[i].lat;
        lons[i] = pts[i].lon;
        ids[i] = pts[i].id;
        keys[i] = pts[i].key;
        tok_counts[pts[i].token_id]++;
    }

    // Build per-token posting lists in ascending Hilbert row order.
    std::vector<uint32_t> posting_rows(N);
    std::vector<uint32_t> tok_cursor(T, 0);
    uint32_t running = 0;
    for (uint64_t t = 0; t < T; ++t) {
        tokens[t].post_start = running;
        tok_cursor[t] = running;
        running += tok_counts[t];
        tokens[t].post_end = running;
    }
    for (uint64_t i = 0; i < N; ++i) {
        uint32_t tid = pts[i].token_id;
        posting_rows[tok_cursor[tid]++] = static_cast<uint32_t>(i);
    }
    pts.clear();
    pts.shrink_to_fit();

    // Build global compressed Hilbert prefix trie.
    std::vector<TrieNode> global_nodes;
    if (N > 0) {
        global_nodes.reserve(static_cast<size_t>(N / LEAF_SIZE * 2 + 8));
        build_prefix_trie(
            global_nodes, 0, static_cast<uint32_t>(N),
            [&](uint32_t i) { return keys[i]; },
            [&](uint32_t i) { return &xyz[3ULL * i]; });
    }

    // Build per-token compressed Hilbert prefix tries (for tokens with df > LEAF_SIZE).
    std::vector<TrieNode> token_nodes;
    token_nodes.reserve(static_cast<size_t>(N / LEAF_SIZE * 2 + 8));
    for (uint64_t t = 0; t < T; ++t) {
        uint32_t ps = tokens[t].post_start;
        uint32_t pe = tokens[t].post_end;
        if (pe - ps > LEAF_SIZE) {
            tokens[t].root_node = build_prefix_trie(
                token_nodes, ps, pe,
                [&](uint32_t i) { return keys[posting_rows[i]]; },
                [&](uint32_t i) { return &xyz[3ULL * posting_rows[i]]; });
        } else {
            tokens[t].root_node = INVALID_NODE;
        }
    }

    // Write single immutable binary file.
    FILE* out = std::fopen(index_path, "wb");
    if (!out) {
        std::fprintf(stderr, "error: cannot open index file '%s': %s\n",
                     index_path, std::strerror(errno));
        return 1;
    }

    IndexHeader hdr{};
    std::memcpy(hdr.magic, "GTRIE2N1", 8);
    hdr.version = 1;
    hdr.flags = 0;
    hdr.num_points = N;
    hdr.num_tokens = T;
    hdr.num_global_nodes = global_nodes.size();
    hdr.num_token_nodes = token_nodes.size();
    hdr.token_strings_bytes = token_strings.size();
    hdr.reserved = 0;

    auto write_all = [&](const void* data, size_t bytes) -> bool {
        if (bytes == 0) return true;
        return std::fwrite(data, 1, bytes, out) == bytes;
    };
    static constexpr uint8_t ZEROS[8] = {0};
    auto write_pad8 = [&](uint64_t bytes) -> bool {
        uint64_t rem = align8(bytes) - bytes;
        return write_all(ZEROS, static_cast<size_t>(rem));
    };

    bool ok = true;
    ok = ok && write_all(&hdr, sizeof(hdr));
    ok = ok && write_all(xyz.data(), xyz.size() * sizeof(float));
    ok = ok && write_pad8(xyz.size() * sizeof(float));
    ok = ok && write_all(lats.data(), lats.size() * sizeof(double));
    ok = ok && write_all(lons.data(), lons.size() * sizeof(double));
    ok = ok && write_all(ids.data(), ids.size() * sizeof(uint64_t));
    ok = ok && write_all(global_nodes.data(), global_nodes.size() * sizeof(TrieNode));
    ok = ok && write_all(tokens.data(), tokens.size() * sizeof(TokenEntry));
    ok = ok && write_all(token_strings.data(), token_strings.size());
    ok = ok && write_pad8(token_strings.size());
    ok = ok && write_all(posting_rows.data(), posting_rows.size() * sizeof(uint32_t));
    ok = ok && write_pad8(posting_rows.size() * sizeof(uint32_t));
    ok = ok && write_all(token_nodes.data(), token_nodes.size() * sizeof(TrieNode));

    if (!ok || std::fclose(out) != 0) {
        std::fprintf(stderr, "error: failed writing index '%s'\n", index_path);
        return 1;
    }
    return 0;
}

// ============================================================================
// Query Command (mmap + Prefix Branch-and-Bound)
// ============================================================================

struct MappedIndex {
    void* base = MAP_FAILED;
    size_t size = 0;
    const IndexHeader* hdr = nullptr;
    const float* xyz = nullptr;
    const double* lats = nullptr;
    const double* lons = nullptr;
    const uint64_t* ids = nullptr;
    const TrieNode* global_nodes = nullptr;
    const TokenEntry* tokens = nullptr;
    const char* token_strings = nullptr;
    const uint32_t* posting_rows = nullptr;
    const TrieNode* token_nodes = nullptr;

    bool open(const char* path) {
        int fd = ::open(path, O_RDONLY);
        if (fd < 0) {
            std::fprintf(stderr, "error: cannot open index '%s': %s\n", path, std::strerror(errno));
            return false;
        }
        struct stat st{};
        if (fstat(fd, &st) != 0 || st.st_size < static_cast<off_t>(sizeof(IndexHeader))) {
            std::fprintf(stderr, "error: invalid index file '%s'\n", path);
            ::close(fd);
            return false;
        }
        size = static_cast<size_t>(st.st_size);
        base = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
        ::close(fd);
        if (base == MAP_FAILED) {
            std::fprintf(stderr, "error: mmap failed on '%s': %s\n", path, std::strerror(errno));
            return false;
        }
        const uint8_t* ptr = static_cast<const uint8_t*>(base);
        hdr = reinterpret_cast<const IndexHeader*>(ptr);
        if (std::memcmp(hdr->magic, "GTRIE2N1", 8) != 0 || hdr->version != 1) {
            std::fprintf(stderr, "error: invalid index header\n");
            return false;
        }
        uint64_t off = sizeof(IndexHeader);
        uint64_t N = hdr->num_points;
        uint64_t T = hdr->num_tokens;
        uint64_t Mg = hdr->num_global_nodes;
        uint64_t Mt = hdr->num_token_nodes;
        uint64_t S = hdr->token_strings_bytes;

        xyz = reinterpret_cast<const float*>(ptr + off);
        off += align8(N * 3ULL * sizeof(float));
        lats = reinterpret_cast<const double*>(ptr + off);
        off += N * sizeof(double);
        lons = reinterpret_cast<const double*>(ptr + off);
        off += N * sizeof(double);
        ids = reinterpret_cast<const uint64_t*>(ptr + off);
        off += N * sizeof(uint64_t);
        global_nodes = reinterpret_cast<const TrieNode*>(ptr + off);
        off += Mg * sizeof(TrieNode);
        tokens = reinterpret_cast<const TokenEntry*>(ptr + off);
        off += T * sizeof(TokenEntry);
        token_strings = reinterpret_cast<const char*>(ptr + off);
        off += align8(S);
        posting_rows = reinterpret_cast<const uint32_t*>(ptr + off);
        off += align8(N * sizeof(uint32_t));
        token_nodes = reinterpret_cast<const TrieNode*>(ptr + off);
        off += Mt * sizeof(TrieNode);

        if (off > size) {
            std::fprintf(stderr, "error: truncated index file\n");
            return false;
        }
        return true;
    }

    ~MappedIndex() {
        if (base != MAP_FAILED) {
            ::munmap(base, size);
        }
    }

    int64_t find_token(std::string_view term) const {
        uint64_t lo = 0, hi = hdr->num_tokens;
        while (lo < hi) {
            uint64_t mid = lo + ((hi - lo) >> 1);
            const TokenEntry& e = tokens[mid];
            std::string_view sv(token_strings + e.str_off, e.str_len);
            if (sv < term) {
                lo = mid + 1;
            } else if (sv > term) {
                hi = mid;
            } else {
                return static_cast<int64_t>(mid);
            }
        }
        return -1;
    }
};

inline double box_min_chord2(const TrieNode& n, double qx, double qy, double qz) {
    double dx = 0.0;
    if (qx < static_cast<double>(n.min_x)) dx = static_cast<double>(n.min_x) - qx;
    else if (qx > static_cast<double>(n.max_x)) dx = qx - static_cast<double>(n.max_x);

    double dy = 0.0;
    if (qy < static_cast<double>(n.min_y)) dy = static_cast<double>(n.min_y) - qy;
    else if (qy > static_cast<double>(n.max_y)) dy = qy - static_cast<double>(n.max_y);

    double dz = 0.0;
    if (qz < static_cast<double>(n.min_z)) dz = static_cast<double>(n.min_z) - qz;
    else if (qz > static_cast<double>(n.max_z)) dz = qz - static_cast<double>(n.max_z);

    return dx * dx + dy * dy + dz * dz;
}

inline void dist_to_chord_limits(double max_dist, double& aabb_limit, double& pt_limit) {
    if (!std::isfinite(max_dist) || max_dist >= PI * EARTH_RADIUS) {
        aabb_limit = 5.0;
        pt_limit = 5.0;
        return;
    }
    if (max_dist <= 0.0) {
        aabb_limit = 1e-10;
        pt_limit = 4e-12; // (2e-6)^2
        return;
    }
    double s = std::sin(max_dist / (2.0 * EARTH_RADIUS));
    double c = 2.0 * s;
    double c2 = c * c;
    aabb_limit = c2 + 1e-10;
    double cp = c + 2e-6;
    pt_limit = cp * cp;
}

struct Candidate {
    double dist;
    uint64_t id;
    // Max-heap comparator: worst candidate (largest dist, then largest id) at top.
    bool operator<(const Candidate& o) const {
        if (dist != o.dist) return dist < o.dist;
        return id < o.id;
    }
};

struct PQItem {
    double min_d2;
    uint32_t node_idx;
    bool operator>(const PQItem& o) const {
        return min_d2 > o.min_d2;
    }
};

struct QueryScratch {
    std::vector<PQItem> pq_buf;
    std::vector<uint32_t> stack_buf;
    std::vector<Candidate> results;
};

template <bool UsePostings>
static void run_trie_query(const MappedIndex& idx,
                           const TrieNode* nodes,
                           uint32_t root_idx,
                           double qlat, double qlon,
                           double qx, double qy, double qz,
                           uint64_t k, double radius,
                           QueryScratch& sc) {
    sc.results.clear();
    double max_dist = (radius >= 0.0) ? radius : std::numeric_limits<double>::infinity();
    double aabb_limit = 5.0, pt_limit = 5.0;
    dist_to_chord_limits(max_dist, aabb_limit, pt_limit);

    const float* xyz = idx.xyz;
    const double* lats = idx.lats;
    const double* lons = idx.lons;
    const uint64_t* ids = idx.ids;
    const uint32_t* postings = idx.posting_rows;
    const float qxf = static_cast<float>(qx);
    const float qyf = static_cast<float>(qy);
    const float qzf = static_cast<float>(qz);

    if (k == 0) {
        // Unlimited k: DFS with fixed radius pruning.
        sc.stack_buf.clear();
        if (box_min_chord2(nodes[root_idx], qx, qy, qz) <= aabb_limit) {
            sc.stack_buf.push_back(root_idx);
        }
        while (!sc.stack_buf.empty()) {
            uint32_t nidx = sc.stack_buf.back();
            sc.stack_buf.pop_back();
            const TrieNode& n = nodes[nidx];
            if (n.is_leaf) {
                for (uint32_t i = n.a; i < n.b; ++i) {
                    uint32_t r = UsePostings ? postings[i] : i;
                    float dx = xyz[3ULL * r + 0] - qxf;
                    float dy = xyz[3ULL * r + 1] - qyf;
                    float dz = xyz[3ULL * r + 2] - qzf;
                    double d2 = static_cast<double>(dx * dx + dy * dy + dz * dz);
                    if (d2 > pt_limit) continue;
                    double d = exact_distance(qlat, qlon, lats[r], lons[r]);
                    if (radius >= 0.0 && d > radius) continue;
                    sc.results.push_back({d, ids[r]});
                }
            } else {
                if (box_min_chord2(nodes[n.b], qx, qy, qz) <= aabb_limit) {
                    sc.stack_buf.push_back(n.b);
                }
                if (box_min_chord2(nodes[n.a], qx, qy, qz) <= aabb_limit) {
                    sc.stack_buf.push_back(n.a);
                }
            }
        }
        std::sort(sc.results.begin(), sc.results.end());
        return;
    }

    // Best-first prefix branch-and-bound for top-k.
    sc.pq_buf.clear();
    auto pq_cmp = [](const PQItem& a, const PQItem& b) { return a.min_d2 > b.min_d2; };
    auto push_pq = [&](double d2, uint32_t nidx) {
        sc.pq_buf.push_back({d2, nidx});
        std::push_heap(sc.pq_buf.begin(), sc.pq_buf.end(), pq_cmp);
    };
    auto pop_pq = [&]() -> PQItem {
        std::pop_heap(sc.pq_buf.begin(), sc.pq_buf.end(), pq_cmp);
        PQItem item = sc.pq_buf.back();
        sc.pq_buf.pop_back();
        return item;
    };

    double root_d2 = box_min_chord2(nodes[root_idx], qx, qy, qz);
    if (root_d2 <= aabb_limit) {
        push_pq(root_d2, root_idx);
    }

    // Max-heap stored directly in sc.results.
    while (!sc.pq_buf.empty()) {
        PQItem cur = pop_pq();
        if (cur.min_d2 > aabb_limit) break;

        const TrieNode& n = nodes[cur.node_idx];
        if (n.is_leaf) {
            for (uint32_t i = n.a; i < n.b; ++i) {
                uint32_t r = UsePostings ? postings[i] : i;
                float dx = xyz[3ULL * r + 0] - qxf;
                float dy = xyz[3ULL * r + 1] - qyf;
                float dz = xyz[3ULL * r + 2] - qzf;
                double d2 = static_cast<double>(dx * dx + dy * dy + dz * dz);
                if (d2 > pt_limit) continue;
                double d = exact_distance(qlat, qlon, lats[r], lons[r]);
                if (radius >= 0.0 && d > radius) continue;
                Candidate cand{d, ids[r]};
                if (sc.results.size() < k) {
                    sc.results.push_back(cand);
                    std::push_heap(sc.results.begin(), sc.results.end());
                    if (sc.results.size() == k) {
                        if (sc.results.front().dist < max_dist) {
                            max_dist = sc.results.front().dist;
                            dist_to_chord_limits(max_dist, aabb_limit, pt_limit);
                        }
                    }
                } else if (cand < sc.results.front()) {
                    std::pop_heap(sc.results.begin(), sc.results.end());
                    sc.results.back() = cand;
                    std::push_heap(sc.results.begin(), sc.results.end());
                    if (sc.results.front().dist < max_dist) {
                        max_dist = sc.results.front().dist;
                        dist_to_chord_limits(max_dist, aabb_limit, pt_limit);
                    }
                }
            }
        } else {
            double dl = box_min_chord2(nodes[n.a], qx, qy, qz);
            double dr = box_min_chord2(nodes[n.b], qx, qy, qz);
            if (dl <= aabb_limit) push_pq(dl, n.a);
            if (dr <= aabb_limit) push_pq(dr, n.b);
        }
    }

    std::sort_heap(sc.results.begin(), sc.results.end());
}

static void run_direct_postings(const MappedIndex& idx,
                                uint32_t post_start, uint32_t post_end,
                                double qlat, double qlon,
                                double qx, double qy, double qz,
                                uint64_t k, double radius,
                                QueryScratch& sc) {
    sc.results.clear();
    double max_dist = (radius >= 0.0) ? radius : std::numeric_limits<double>::infinity();
    double aabb_limit = 5.0, pt_limit = 5.0;
    dist_to_chord_limits(max_dist, aabb_limit, pt_limit);

    const float* xyz = idx.xyz;
    const double* lats = idx.lats;
    const double* lons = idx.lons;
    const uint64_t* ids = idx.ids;
    const uint32_t* postings = idx.posting_rows;
    const float qxf = static_cast<float>(qx);
    const float qyf = static_cast<float>(qy);
    const float qzf = static_cast<float>(qz);

    for (uint32_t i = post_start; i < post_end; ++i) {
        uint32_t r = postings[i];
        float dx = xyz[3ULL * r + 0] - qxf;
        float dy = xyz[3ULL * r + 1] - qyf;
        float dz = xyz[3ULL * r + 2] - qzf;
        double d2 = static_cast<double>(dx * dx + dy * dy + dz * dz);
        if (d2 > pt_limit) continue;
        double d = exact_distance(qlat, qlon, lats[r], lons[r]);
        if (radius >= 0.0 && d > radius) continue;
        sc.results.push_back({d, ids[r]});
    }
    std::sort(sc.results.begin(), sc.results.end());
    if (k > 0 && sc.results.size() > k) {
        sc.results.resize(static_cast<size_t>(k));
    }
}

static int cmd_query(const char* index_path) {
    MappedIndex idx;
    if (!idx.open(index_path)) return 1;

    QueryScratch sc;
    sc.pq_buf.reserve(256);
    sc.stack_buf.reserve(256);
    sc.results.reserve(256);

    std::string line;
    std::string out_line;
    out_line.reserve(1024);

    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        const char* p = line.c_str();
        char* next = nullptr;
        double qlat = std::strtod(p, &next);
        if (next == p || *next != '\t') continue;
        p = next + 1;

        double qlon = std::strtod(p, &next);
        if (next == p || *next != '\t') continue;
        p = next + 1;

        uint64_t k = std::strtoull(p, &next, 10);
        if (next == p || *next != '\t') continue;
        p = next + 1;

        double radius = std::strtod(p, &next);
        if (next == p || *next != '\t') continue;
        p = next + 1;

        std::string_view term(p);

        sc.results.clear();
        if (idx.hdr->num_points > 0) {
            Vec3 qv = latlon_to_xyz(qlat, qlon);
            if (term == "-") {
                run_trie_query<false>(idx, idx.global_nodes, 0,
                                      qlat, qlon, qv.x, qv.y, qv.z, k, radius, sc);
            } else {
                int64_t tid = idx.find_token(term);
                if (tid >= 0) {
                    const TokenEntry& te = idx.tokens[tid];
                    if (te.root_node == INVALID_NODE) {
                        run_direct_postings(idx, te.post_start, te.post_end,
                                            qlat, qlon, qv.x, qv.y, qv.z, k, radius, sc);
                    } else {
                        run_trie_query<true>(idx, idx.token_nodes, te.root_node,
                                             qlat, qlon, qv.x, qv.y, qv.z, k, radius, sc);
                    }
                }
            }
        }

        out_line.clear();
        for (size_t i = 0; i < sc.results.size(); ++i) {
            if (i > 0) out_line.push_back(' ');
            char numbuf[32];
            int n = std::snprintf(numbuf, sizeof(numbuf), "%llu",
                                  static_cast<unsigned long long>(sc.results[i].id));
            out_line.append(numbuf, static_cast<size_t>(n));
        }
        out_line.push_back('\n');
        std::fwrite(out_line.data(), 1, out_line.size(), stdout);
        std::fflush(stdout);
    }
    return 0;
}

// ============================================================================
// Encode & Decode Commands
// ============================================================================

static int cmd_encode() {
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const char* p = line.c_str();
        char* next = nullptr;
        double lat = std::strtod(p, &next);
        if (next == p || *next != '\t') return 1;
        p = next + 1;
        double lon = std::strtod(p, &next);
        if (next == p || *next != '\t') return 1;
        p = next + 1;
        double max_err = std::strtod(p, &next);
        std::string code = encode_point(lat, lon, max_err);
        std::fwrite(code.data(), 1, code.size(), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
    }
    return 0;
}

static int cmd_decode() {
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        double lat = 0.0, lon = 0.0;
        if (!decode_code(line, lat, lon)) {
            std::fprintf(stderr, "error: invalid code '%s'\n", line.c_str());
            return 1;
        }
        std::fprintf(stdout, "%.10f\t%.10f\n", lat, lon);
        std::fflush(stdout);
    }
    return 0;
}

} // namespace geotrie

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: geotrie <build|query|encode|decode> ...\n");
        return 1;
    }
    std::string_view cmd(argv[1]);
    if (cmd == "build") {
        if (argc != 4) {
            std::fprintf(stderr, "usage: geotrie build POINTS INDEX\n");
            return 1;
        }
        return geotrie::cmd_build(argv[2], argv[3]);
    }
    if (cmd == "query") {
        if (argc != 3) {
            std::fprintf(stderr, "usage: geotrie query INDEX\n");
            return 1;
        }
        return geotrie::cmd_query(argv[2]);
    }
    if (cmd == "encode") {
        return geotrie::cmd_encode();
    }
    if (cmd == "decode") {
        return geotrie::cmd_decode();
    }
    std::fprintf(stderr, "unknown command: %s\n", argv[1]);
    return 1;
}
