// GeoTrie2 — hardware-neon
// Standalone spatial engine & human geocoder designed from first principles
// for cache lines (128B Apple Silicon / 64B x86), SIMD (ARM64 NEON),
// branchless pruning, and zero-copy mmap execution.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#define HW_HAS_NEON 1
#else
#define HW_HAS_NEON 0
#endif

namespace hw {

// ============================================================================
// Constants & Exact Spherical Math
// ============================================================================

static constexpr double EARTH_RADIUS_M = 6371000.0;
static constexpr double TWO_EARTH_RADIUS_M = 12742000.0;
static constexpr double PI = 3.141592653589793238462643383279502884197;
static constexpr double DEG2RAD = PI / 180.0;
static constexpr double RAD2DEG = 180.0 / PI;

// Conservative float32 chord slack to guarantee zero false negatives when
// filtering/pruning in float32 against exact double-precision haversine.
// Worst-case |c_f32 - c_f64| <= 2 * sqrt(3) * 2^-24 ~= 2.07e-7.
// Using 2.0e-6 gives ~10x safety margin (~12.7 meters of chord slack).
static constexpr float CHORD_SLACK_F32 = 2.0e-6f;

static constexpr uint32_t FILE_MAGIC = 0x57485447u; // "GTHW"
static constexpr uint32_t FILE_VERSION = 1u;
static constexpr uint32_t LEAF_SIZE = 32u;
static constexpr uint32_t FLAT_SCAN_LIMIT = 128u;
static constexpr uint32_t LEAF_BIT = 0x80000000u;
static constexpr uint32_t INVALID_CHILD = 0x7FFFFFFFu;

static inline double py_mod360(double v) {
    double r = std::fmod(v, 360.0);
    if (r < 0.0) r += 360.0;
    return r;
}

static inline double canonical_lon(double lon) {
    return (lon == 180.0) ? -180.0 : lon;
}

struct QueryCtx {
    double lat;
    double lon_canon;
    double p_rad;
    double cos_p;
    bool is_pole;

    static QueryCtx make(double qlat, double qlon) {
        double p = qlat * DEG2RAD;
        return {qlat, canonical_lon(qlon), p, std::cos(p), std::abs(qlat) == 90.0};
    }
};

// Exact spherical distance using precomputed query trig (bit-for-bit identical to exact_distance).
static inline double exact_distance_ctx(const QueryCtx& q, double x, double y) {
    y = canonical_lon(y);
    if (q.lat == x && (q.is_pole || py_mod360(q.lon_canon - y) == 0.0)) {
        return 0.0;
    }
    if (q.is_pole || std::abs(x) == 90.0) {
        return EARTH_RADIUS_M * (std::abs(q.lat - x) * DEG2RAD);
    }
    double d = (py_mod360(y - q.lon_canon + 180.0) - 180.0) * DEG2RAD;
    double q_rad = x * DEG2RAD;
    double sp = std::sin((q.p_rad - q_rad) * 0.5);
    double sd = std::sin(d * 0.5);
    double h = sp * sp + q.cos_p * std::cos(q_rad) * (sd * sd);
    if (h > 1.0) h = 1.0;
    if (h < 0.0) h = 0.0;
    return TWO_EARTH_RADIUS_M * std::asin(std::sqrt(h));
}

struct Vec3f {
    float x, y, z;
};

static inline Vec3f latlon_to_vec3f(double lat, double lon) {
    if (lat == 90.0) return {0.0f, 0.0f, 1.0f};
    if (lat == -90.0) return {0.0f, 0.0f, -1.0f};
    lon = canonical_lon(lon);
    double phi = lat * DEG2RAD;
    double lam = lon * DEG2RAD;
    double c = std::cos(phi);
    return {
        static_cast<float>(c * std::cos(lam)),
        static_cast<float>(c * std::sin(lam)),
        static_cast<float>(std::sin(phi))
    };
}

// Convert exact great-circle distance (meters) into a conservative float32
// squared-chord upper bound: any point with true distance <= dist_m is
// guaranteed to have float32 squared chord distance <= return value.
static inline float dist_m_to_thresh_c2(double dist_m) {
    if (dist_m < 0.0) return 5.0f; // > max squared chord (4.0)
    if (dist_m >= PI * EARTH_RADIUS_M) return 5.0f;
    double c = 2.0 * std::sin(dist_m * (0.5 / EARTH_RADIUS_M));
    double c_hi = c + static_cast<double>(CHORD_SLACK_F32);
    return static_cast<float>(c_hi * c_hi);
}

// ============================================================================
// Hashing (FNV-1a 64-bit)
// ============================================================================

static inline uint64_t hash_bytes(const char* s, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint8_t>(s[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

// ============================================================================
// On-Disk Binary Format (Zero-Copy mmap, 128-Byte Cache-Line Aligned)
// ============================================================================

struct alignas(128) FileHeader {
    uint32_t magic;
    uint32_t version;
    uint64_t num_points;
    uint32_t num_tokens;
    uint32_t id_is_64bit;
    uint64_t global_nodes_off;
    uint64_t global_node_count;
    uint64_t global_xyz_off;
    uint64_t cold_lat_off;
    uint64_t cold_lon_off;
    uint64_t cold_id_off;
    uint64_t token_dict_off;
    uint64_t token_str_off;
    uint64_t token_str_bytes;
    uint64_t token_nodes_off;
    uint64_t token_node_count;
    uint64_t token_xyz_off;
    uint64_t token_xyz_count;
    uint64_t token_orig_off;
    uint64_t pad_reserved;
};
static_assert(sizeof(FileHeader) == 128 || sizeof(FileHeader) == 256, "Header alignment check");

// 4-ary Bounding Volume Hierarchy node: EXACTLY 128 bytes = 1 Apple M4 cache line.
struct alignas(128) QBVHNode {
    float min_x[4];    // 16B
    float max_x[4];    // 16B
    float min_y[4];    // 16B
    float max_y[4];    // 16B
    float min_z[4];    // 16B
    float max_z[4];    // 16B
    uint32_t child[4]; // 16B: LEAF_BIT set => leaf start offset; else child node index
    uint32_t count[4]; // 16B: LEAF_BIT set => point count in leaf; else 0 (valid internal)
};
static_assert(sizeof(QBVHNode) == 128, "QBVHNode must be exactly 128 bytes");

enum TokenMode : uint32_t {
    TOKEN_FLAT = 0,
    TOKEN_QBVH = 1,
    TOKEN_ALIAS_GLOBAL = 2
};

struct TokenEntry {
    uint64_t hash;
    uint32_t str_off;
    uint32_t str_len;
    uint32_t count;
    uint32_t mode;
    uint32_t root_or_off; // TOKEN_QBVH: root node idx in token_nodes; TOKEN_FLAT: start idx in token_xyz
    uint32_t xyz_base;    // TOKEN_QBVH: base idx in token_xyz/token_orig
};
static_assert(sizeof(TokenEntry) == 32, "TokenEntry is 32 bytes");

// ============================================================================
// Fast QBVH Builder (Binned SAH with Median Fallback)
// ============================================================================

struct BuildItem {
    float x, y, z;
    uint32_t payload; // original index
};

struct BBox {
    float min_x, min_y, min_z;
    float max_x, max_y, max_z;

    static BBox empty() {
        constexpr float INF = std::numeric_limits<float>::infinity();
        return {INF, INF, INF, -INF, -INF, -INF};
    }

    void expand(float x, float y, float z) {
        if (x < min_x) min_x = x;
        if (x > max_x) max_x = x;
        if (y < min_y) min_y = y;
        if (y > max_y) max_y = y;
        if (z < min_z) min_z = z;
        if (z > max_z) max_z = z;
    }

    void expand(const BBox& o) {
        if (o.min_x < min_x) min_x = o.min_x;
        if (o.max_x > max_x) max_x = o.max_x;
        if (o.min_y < min_y) min_y = o.min_y;
        if (o.max_y > max_y) max_y = o.max_y;
        if (o.min_z < min_z) min_z = o.min_z;
        if (o.max_z > max_z) max_z = o.max_z;
    }

    float half_area() const {
        float dx = max_x - min_x;
        float dy = max_y - min_y;
        float dz = max_z - min_z;
        if (dx < 0.0f) return 0.0f;
        return dx * dy + dy * dz + dz * dx;
    }
};

static inline float item_coord(const BuildItem& it, int axis) {
    return axis == 0 ? it.x : (axis == 1 ? it.y : it.z);
}

static BBox compute_bbox(const BuildItem* items, uint32_t lo, uint32_t hi) {
    BBox b = BBox::empty();
    for (uint32_t i = lo; i < hi; ++i) {
        b.expand(items[i].x, items[i].y, items[i].z);
    }
    return b;
}

// Partition items[lo..hi) into two non-empty halves using 16-bin SAH along the
// longest axis of the bounding box, falling back to median split if degenerate.
static uint32_t partition_sah(BuildItem* items, uint32_t lo, uint32_t hi, const BBox& bb) {
    uint32_t n = hi - lo;
    if (n <= 2) return lo + n / 2;

    float ext[3] = {bb.max_x - bb.min_x, bb.max_y - bb.min_y, bb.max_z - bb.min_z};
    int axis = 0;
    if (ext[1] > ext[axis]) axis = 1;
    if (ext[2] > ext[axis]) axis = 2;

    float min_c = axis == 0 ? bb.min_x : (axis == 1 ? bb.min_y : bb.min_z);
    float span = ext[axis];
    if (span <= 1e-12f) {
        return lo + n / 2;
    }

    static constexpr int NBINS = 16;
    struct Bin {
        BBox box;
        uint32_t count;
    };
    Bin bins[NBINS];
    for (int i = 0; i < NBINS; ++i) {
        bins[i].box = BBox::empty();
        bins[i].count = 0;
    }

    float scale = static_cast<float>(NBINS) / span;
    for (uint32_t i = lo; i < hi; ++i) {
        int b = static_cast<int>((item_coord(items[i], axis) - min_c) * scale);
        if (b < 0) b = 0;
        if (b >= NBINS) b = NBINS - 1;
        bins[b].box.expand(items[i].x, items[i].y, items[i].z);
        bins[b].count++;
    }

    BBox left_box[NBINS - 1];
    uint32_t left_cnt[NBINS - 1];
    BBox acc = BBox::empty();
    uint32_t acc_cnt = 0;
    for (int i = 0; i < NBINS - 1; ++i) {
        if (bins[i].count > 0) acc.expand(bins[i].box);
        acc_cnt += bins[i].count;
        left_box[i] = acc;
        left_cnt[i] = acc_cnt;
    }

    float best_cost = std::numeric_limits<float>::infinity();
    int best_split = -1;
    acc = BBox::empty();
    acc_cnt = 0;
    for (int i = NBINS - 1; i >= 1; --i) {
        if (bins[i].count > 0) acc.expand(bins[i].box);
        acc_cnt += bins[i].count;
        uint32_t lc = left_cnt[i - 1];
        if (lc > 0 && acc_cnt > 0) {
            float cost = left_box[i - 1].half_area() * static_cast<float>(lc) +
                         acc.half_area() * static_cast<float>(acc_cnt);
            if (cost < best_cost) {
                best_cost = cost;
                best_split = i;
            }
        }
    }

    if (best_split < 0) {
        return lo + n / 2;
    }

    float split_val = min_c + static_cast<float>(best_split) * (span / static_cast<float>(NBINS));
    BuildItem* mid_ptr = std::partition(items + lo, items + hi, [&](const BuildItem& it) {
        return item_coord(it, axis) < split_val;
    });
    uint32_t mid = static_cast<uint32_t>(mid_ptr - items);
    if (mid == lo || mid == hi) {
        // Fallback to exact median split
        mid = lo + n / 2;
        std::nth_element(items + lo, items + mid, items + hi, [&](const BuildItem& a, const BuildItem& b) {
            return item_coord(a, axis) < item_coord(b, axis);
        });
    }
    return mid;
}

static uint32_t build_qbvh_rec(BuildItem* items, uint32_t lo, uint32_t hi,
                               std::vector<QBVHNode>& nodes) {
    uint32_t node_idx = static_cast<uint32_t>(nodes.size());
    nodes.emplace_back();

    // Ranges for up to 4 children
    uint32_t r_lo[4], r_hi[4];
    BBox r_bb[4];
    int n_children = 0;

    uint32_t n = hi - lo;
    if (n <= LEAF_SIZE) {
        r_lo[0] = lo;
        r_hi[0] = hi;
        r_bb[0] = compute_bbox(items, lo, hi);
        n_children = 1;
    } else {
        BBox root_bb = compute_bbox(items, lo, hi);
        uint32_t mid = partition_sah(items, lo, hi, root_bb);

        uint32_t halves_lo[2] = {lo, mid};
        uint32_t halves_hi[2] = {mid, hi};
        for (int h = 0; h < 2; ++h) {
            uint32_t hlo = halves_lo[h], hhi = halves_hi[h];
            BBox hbb = compute_bbox(items, hlo, hhi);
            if (hhi - hlo <= LEAF_SIZE) {
                r_lo[n_children] = hlo;
                r_hi[n_children] = hhi;
                r_bb[n_children] = hbb;
                n_children++;
            } else {
                uint32_t qmid = partition_sah(items, hlo, hhi, hbb);
                r_lo[n_children] = hlo;
                r_hi[n_children] = qmid;
                r_bb[n_children] = compute_bbox(items, hlo, qmid);
                n_children++;

                r_lo[n_children] = qmid;
                r_hi[n_children] = hhi;
                r_bb[n_children] = compute_bbox(items, qmid, hhi);
                n_children++;
            }
        }
    }

    QBVHNode node;
    for (int c = 0; c < 4; ++c) {
        if (c < n_children) {
            node.min_x[c] = r_bb[c].min_x;
            node.max_x[c] = r_bb[c].max_x;
            node.min_y[c] = r_bb[c].min_y;
            node.max_y[c] = r_bb[c].max_y;
            node.min_z[c] = r_bb[c].min_z;
            node.max_z[c] = r_bb[c].max_z;
            uint32_t cnt = r_hi[c] - r_lo[c];
            if (cnt <= LEAF_SIZE) {
                node.child[c] = LEAF_BIT | r_lo[c];
                node.count[c] = cnt;
            } else {
                uint32_t child_idx = build_qbvh_rec(items, r_lo[c], r_hi[c], nodes);
                node.child[c] = child_idx;
                node.count[c] = 0;
            }
        } else {
            // Invalid slot: far away box so SIMD d2 is always huge and pruned
            node.min_x[c] = 1.0e9f;
            node.max_x[c] = 1.0e9f;
            node.min_y[c] = 1.0e9f;
            node.max_y[c] = 1.0e9f;
            node.min_z[c] = 1.0e9f;
            node.max_z[c] = 1.0e9f;
            node.child[c] = INVALID_CHILD;
            node.count[c] = 0;
        }
    }

    nodes[node_idx] = node;
    return node_idx;
}

// ============================================================================
// File Writing Helpers (128-byte aligned)
// ============================================================================

static inline uint64_t align128(uint64_t v) {
    return (v + 127ULL) & ~127ULL;
}

static bool write_all(int fd, const void* buf, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(buf);
    while (len > 0) {
        ssize_t w = ::write(fd, p, len);
        if (w < 0) return false;
        p += w;
        len -= static_cast<size_t>(w);
    }
    return true;
}

static bool pad_to_128(int fd, uint64_t& cur_off) {
    uint64_t target = align128(cur_off);
    if (target > cur_off) {
        static const uint8_t zeros[128] = {};
        if (!write_all(fd, zeros, target - cur_off)) return false;
        cur_off = target;
    }
    return true;
}

// ============================================================================
// BUILD Command
// ============================================================================

struct RawPoint {
    uint64_t id;
    double lat;
    double lon;
    uint32_t tok_off;
    uint32_t tok_len;
};

static int cmd_build(const char* points_path, const char* index_path) {
    int in_fd = ::open(points_path, O_RDONLY);
    if (in_fd < 0) {
        std::fprintf(stderr, "error: cannot open points file: %s\n", points_path);
        return 1;
    }
    struct stat st;
    if (::fstat(in_fd, &st) != 0) {
        ::close(in_fd);
        std::fprintf(stderr, "error: fstat failed\n");
        return 1;
    }
    size_t file_size = static_cast<size_t>(st.st_size);
    const char* data = nullptr;
    if (file_size > 0) {
        void* p = ::mmap(nullptr, file_size, PROT_READ, MAP_PRIVATE, in_fd, 0);
        if (p == MAP_FAILED) {
            ::close(in_fd);
            std::fprintf(stderr, "error: mmap failed\n");
            return 1;
        }
        ::madvise(p, file_size, MADV_SEQUENTIAL);
        data = static_cast<const char*>(p);
    }

    // Parse all lines
    std::vector<RawPoint> raw;
    raw.reserve(file_size / 32 + 16);

    bool need_64bit_id = false;
    const char* cur = data;
    const char* end = data + file_size;
    while (cur < end) {
        // Skip blank lines if any
        if (*cur == '\n' || *cur == '\r') {
            ++cur;
            continue;
        }
        // Parse uint64_t ID
        uint64_t id = 0;
        while (cur < end && *cur >= '0' && *cur <= '9') {
            id = id * 10ULL + static_cast<uint64_t>(*cur - '0');
            ++cur;
        }
        if (id > 0xFFFFFFFFULL) need_64bit_id = true;
        if (cur < end && *cur == '\t') ++cur;

        // Parse double lat
        char* next_p = nullptr;
        double lat = std::strtod(cur, &next_p);
        cur = next_p;
        if (cur < end && *cur == '\t') ++cur;

        // Parse double lon
        double lon = std::strtod(cur, &next_p);
        cur = next_p;
        if (cur < end && *cur == '\t') ++cur;

        // Parse token until \n or \r or end
        const char* tok_start = cur;
        while (cur < end && *cur != '\n' && *cur != '\r') ++cur;
        uint32_t tok_off = static_cast<uint32_t>(tok_start - data);
        uint32_t tok_len = static_cast<uint32_t>(cur - tok_start);
        if (cur < end && *cur == '\r') ++cur;
        if (cur < end && *cur == '\n') ++cur;

        raw.push_back({id, lat, canonical_lon(lon), tok_off, tok_len});
    }

    const uint64_t N = raw.size();

    // Build global QBVH
    std::vector<BuildItem> global_items(N);
    for (uint64_t i = 0; i < N; ++i) {
        Vec3f v = latlon_to_vec3f(raw[i].lat, raw[i].lon);
        global_items[i] = {v.x, v.y, v.z, static_cast<uint32_t>(i)};
    }

    std::vector<QBVHNode> global_nodes;
    if (N > 0) {
        global_nodes.reserve(N / 16 + 4);
        build_qbvh_rec(global_items.data(), 0, static_cast<uint32_t>(N), global_nodes);
    }

    // Reorder global coordinates and cold data into QBVH leaf order!
    // Add 3 sentinel points at the end of xyz so 4-wide NEON loads never read out of bounds.
    std::vector<Vec3f> global_xyz(N + 3);
    std::vector<double> cold_lat(N);
    std::vector<double> cold_lon(N);
    std::vector<uint32_t> cold_id32;
    std::vector<uint64_t> cold_id64;
    if (need_64bit_id) cold_id64.resize(N);
    else cold_id32.resize(N);

    // Also group points by token (using their NEW global index 0..N-1!)
    struct TokenRef {
        uint64_t hash;
        uint32_t str_off;
        uint32_t str_len;
        uint32_t global_idx;
    };
    std::vector<TokenRef> tok_refs(N);

    for (uint64_t i = 0; i < N; ++i) {
        uint32_t orig = global_items[i].payload;
        global_xyz[i] = {global_items[i].x, global_items[i].y, global_items[i].z};
        cold_lat[i] = raw[orig].lat;
        cold_lon[i] = raw[orig].lon;
        if (need_64bit_id) cold_id64[i] = raw[orig].id;
        else cold_id32[i] = static_cast<uint32_t>(raw[orig].id);

        uint64_t h = hash_bytes(data + raw[orig].tok_off, raw[orig].tok_len);
        tok_refs[i] = {h, raw[orig].tok_off, raw[orig].tok_len, static_cast<uint32_t>(i)};
    }
    for (uint64_t i = N; i < N + 3; ++i) {
        global_xyz[i] = {1.0e9f, 1.0e9f, 1.0e9f};
    }

    // Release raw & global_items early to reduce peak memory
    {
        std::vector<RawPoint>().swap(raw);
        std::vector<BuildItem>().swap(global_items);
    }

    // Sort token references by (hash, string) to group identical tokens
    std::sort(tok_refs.begin(), tok_refs.end(), [&](const TokenRef& a, const TokenRef& b) {
        if (a.hash != b.hash) return a.hash < b.hash;
        uint32_t min_l = std::min(a.str_len, b.str_len);
        int cmp = std::memcmp(data + a.str_off, data + b.str_off, min_l);
        if (cmp != 0) return cmp < 0;
        if (a.str_len != b.str_len) return a.str_len < b.str_len;
        return a.global_idx < b.global_idx;
    });

    // Build per-token structures
    std::vector<TokenEntry> token_dict;
    std::vector<char> token_strings;
    std::vector<QBVHNode> token_nodes;
    std::vector<Vec3f> token_xyz;
    std::vector<uint32_t> token_orig;
    token_xyz.reserve(N + 3);
    token_orig.reserve(N);

    std::vector<BuildItem> scratch_items;

    uint64_t pos = 0;
    while (pos < N) {
        uint64_t end_pos = pos + 1;
        while (end_pos < N &&
               tok_refs[end_pos].hash == tok_refs[pos].hash &&
               tok_refs[end_pos].str_len == tok_refs[pos].str_len &&
               std::memcmp(data + tok_refs[end_pos].str_off,
                           data + tok_refs[pos].str_off,
                           tok_refs[pos].str_len) == 0) {
            ++end_pos;
        }
        uint32_t cnt = static_cast<uint32_t>(end_pos - pos);
        uint32_t str_off = static_cast<uint32_t>(token_strings.size());
        uint32_t str_len = tok_refs[pos].str_len;
        token_strings.insert(token_strings.end(),
                             data + tok_refs[pos].str_off,
                             data + tok_refs[pos].str_off + str_len);

        TokenEntry te{};
        te.hash = tok_refs[pos].hash;
        te.str_off = str_off;
        te.str_len = str_len;
        te.count = cnt;

        if (cnt == N) {
            // Single token covers 100% of points: alias global QBVH!
            te.mode = TOKEN_ALIAS_GLOBAL;
            te.root_or_off = 0;
            te.xyz_base = 0;
        } else if (cnt <= FLAT_SCAN_LIMIT) {
            te.mode = TOKEN_FLAT;
            te.root_or_off = static_cast<uint32_t>(token_xyz.size());
            te.xyz_base = te.root_or_off;
            for (uint64_t j = pos; j < end_pos; ++j) {
                uint32_t gidx = tok_refs[j].global_idx;
                token_xyz.push_back(global_xyz[gidx]);
                token_orig.push_back(gidx);
            }
        } else {
            te.mode = TOKEN_QBVH;
            te.xyz_base = static_cast<uint32_t>(token_xyz.size());
            scratch_items.resize(cnt);
            for (uint32_t j = 0; j < cnt; ++j) {
                uint32_t gidx = tok_refs[pos + j].global_idx;
                scratch_items[j] = {global_xyz[gidx].x, global_xyz[gidx].y, global_xyz[gidx].z, gidx};
            }
            te.root_or_off = build_qbvh_rec(scratch_items.data(), 0, cnt, token_nodes);
            for (uint32_t j = 0; j < cnt; ++j) {
                token_xyz.push_back({scratch_items[j].x, scratch_items[j].y, scratch_items[j].z});
                token_orig.push_back(scratch_items[j].payload);
            }
        }
        token_dict.push_back(te);
        pos = end_pos;
    }

    // Pad token_xyz with 3 sentinel Vec3f for safe 4-wide NEON loads
    uint64_t token_xyz_real_count = token_xyz.size();
    for (int i = 0; i < 3; ++i) {
        token_xyz.push_back({1.0e9f, 1.0e9f, 1.0e9f});
    }

    if (data) ::munmap(const_cast<char*>(data), file_size);
    ::close(in_fd);

    // Write single persistent binary file
    int out_fd = ::open(index_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out_fd < 0) {
        std::fprintf(stderr, "error: cannot create index file: %s\n", index_path);
        return 1;
    }

    FileHeader hdr{};
    hdr.magic = FILE_MAGIC;
    hdr.version = FILE_VERSION;
    hdr.num_points = N;
    hdr.num_tokens = static_cast<uint32_t>(token_dict.size());
    hdr.id_is_64bit = need_64bit_id ? 1u : 0u;
    hdr.global_node_count = global_nodes.size();
    hdr.token_str_bytes = token_strings.size();
    hdr.token_node_count = token_nodes.size();
    hdr.token_xyz_count = token_xyz_real_count;

    uint64_t off = sizeof(FileHeader);
    off = align128(off);
    hdr.global_nodes_off = off;
    off += global_nodes.size() * sizeof(QBVHNode);

    off = align128(off);
    hdr.global_xyz_off = off;
    off += global_xyz.size() * sizeof(Vec3f);

    off = align128(off);
    hdr.cold_lat_off = off;
    off += cold_lat.size() * sizeof(double);

    off = align128(off);
    hdr.cold_lon_off = off;
    off += cold_lon.size() * sizeof(double);

    off = align128(off);
    hdr.cold_id_off = off;
    off += need_64bit_id ? (cold_id64.size() * sizeof(uint64_t))
                         : (cold_id32.size() * sizeof(uint32_t));

    off = align128(off);
    hdr.token_dict_off = off;
    off += token_dict.size() * sizeof(TokenEntry);

    off = align128(off);
    hdr.token_str_off = off;
    off += token_strings.size();

    off = align128(off);
    hdr.token_nodes_off = off;
    off += token_nodes.size() * sizeof(QBVHNode);

    off = align128(off);
    hdr.token_xyz_off = off;
    off += token_xyz.size() * sizeof(Vec3f);

    off = align128(off);
    hdr.token_orig_off = off;

    uint64_t cur_off = 0;
    bool ok = true;
    auto write_section = [&](const void* ptr, size_t bytes) {
        if (!ok) return;
        if (!pad_to_128(out_fd, cur_off)) { ok = false; return; }
        if (bytes > 0) {
            if (!write_all(out_fd, ptr, bytes)) { ok = false; return; }
            cur_off += bytes;
        }
    };

    if (!write_all(out_fd, &hdr, sizeof(hdr))) ok = false;
    cur_off = sizeof(hdr);

    write_section(global_nodes.data(), global_nodes.size() * sizeof(QBVHNode));
    write_section(global_xyz.data(), global_xyz.size() * sizeof(Vec3f));
    write_section(cold_lat.data(), cold_lat.size() * sizeof(double));
    write_section(cold_lon.data(), cold_lon.size() * sizeof(double));
    if (need_64bit_id) {
        write_section(cold_id64.data(), cold_id64.size() * sizeof(uint64_t));
    } else {
        write_section(cold_id32.data(), cold_id32.size() * sizeof(uint32_t));
    }
    write_section(token_dict.data(), token_dict.size() * sizeof(TokenEntry));
    write_section(token_strings.data(), token_strings.size());
    write_section(token_nodes.data(), token_nodes.size() * sizeof(QBVHNode));
    write_section(token_xyz.data(), token_xyz.size() * sizeof(Vec3f));
    write_section(token_orig.data(), token_orig.size() * sizeof(uint32_t));

    ::close(out_fd);
    if (!ok) {
        std::fprintf(stderr, "error: failed writing index file\n");
        return 1;
    }
    return 0;
}

// ============================================================================
// QUERY Engine (Zero-Copy mmap, SIMD NEON QBVH + Flat Scan, Zero Hot Allocs)
// ============================================================================

struct Hit {
    double dist;
    uint64_t id;
};

// Better hit comes first in sorted order (smaller dist, then smaller id)
static inline bool hit_better(const Hit& a, const Hit& b) {
    return (a.dist < b.dist) || (a.dist == b.dist && a.id < b.id);
}

// Max-heap comparator: worst hit (largest dist, then largest id) sits at heap[0]
struct HitMaxHeap {
    std::vector<Hit> data;
    uint32_t k = 0;

    void reset(uint32_t limit_k) {
        data.clear();
        k = limit_k;
        if (limit_k <= 65536 && data.capacity() < limit_k) {
            data.reserve(limit_k);
        }
    }

    bool full() const { return data.size() == k; }
    const Hit& worst() const { return data[0]; }

    void push(double dist, uint64_t id) {
        Hit h{dist, id};
        if (data.size() < k) {
            data.push_back(h);
            size_t i = data.size() - 1;
            while (i > 0) {
                size_t p = (i - 1) >> 1;
                if (hit_better(data[p], data[i])) {
                    std::swap(data[p], data[i]);
                    i = p;
                } else {
                    break;
                }
            }
        } else if (hit_better(h, data[0])) {
            data[0] = h;
            size_t i = 0;
            size_t n = data.size();
            while (true) {
                size_t l = (i << 1) + 1;
                if (l >= n) break;
                size_t r = l + 1;
                size_t worst_c = (r < n && hit_better(data[l], data[r])) ? r : l;
                if (hit_better(data[i], data[worst_c])) {
                    std::swap(data[i], data[worst_c]);
                    i = worst_c;
                } else {
                    break;
                }
            }
        }
    }
};

// Min-heap of QBVH traversal entries (8 bytes each)
struct QueueItem {
    float d2;
    uint32_t node; // LEAF_BIT => leaf index in heap? No, we only push internal nodes or leaves!
    uint32_t count; // 0 => internal node; >0 => leaf starting at (node & ~LEAF_BIT) with count
};

struct TraversalMinHeap {
    std::vector<QueueItem> data;

    void clear() { data.clear(); }
    bool empty() const { return data.empty(); }
    const QueueItem& top() const { return data[0]; }

    void push(float d2, uint32_t node, uint32_t count) {
        data.push_back({d2, node, count});
        size_t i = data.size() - 1;
        while (i > 0) {
            size_t p = (i - 1) >> 1;
            if (data[i].d2 < data[p].d2) {
                std::swap(data[i], data[p]);
                i = p;
            } else {
                break;
            }
        }
    }

    QueueItem pop() {
        QueueItem top_item = data[0];
        QueueItem last = data.back();
        data.pop_back();
        if (!data.empty()) {
            data[0] = last;
            size_t i = 0;
            size_t n = data.size();
            while (true) {
                size_t l = (i << 1) + 1;
                if (l >= n) break;
                size_t r = l + 1;
                size_t best = (r < n && data[r].d2 < data[l].d2) ? r : l;
                if (data[best].d2 < data[i].d2) {
                    std::swap(data[i], data[best]);
                    i = best;
                } else {
                    break;
                }
            }
        }
        return top_item;
    }
};

struct IndexView {
    const uint8_t* base = nullptr;
    size_t size = 0;
    const FileHeader* hdr = nullptr;
    const QBVHNode* global_nodes = nullptr;
    const Vec3f* global_xyz = nullptr;
    const double* cold_lat = nullptr;
    const double* cold_lon = nullptr;
    const uint32_t* cold_id32 = nullptr;
    const uint64_t* cold_id64 = nullptr;
    const TokenEntry* token_dict = nullptr;
    const char* token_str = nullptr;
    const QBVHNode* token_nodes = nullptr;
    const Vec3f* token_xyz = nullptr;
    const uint32_t* token_orig = nullptr;

    inline uint64_t get_id(uint32_t gidx) const {
        return hdr->id_is_64bit ? cold_id64[gidx] : static_cast<uint64_t>(cold_id32[gidx]);
    }

    const TokenEntry* find_token(const char* tok, size_t len) const {
        uint32_t n = hdr->num_tokens;
        if (n == 0) return nullptr;
        uint64_t h = hash_bytes(tok, len);
        uint32_t lo = 0, hi = n;
        while (lo < hi) {
            uint32_t mid = lo + ((hi - lo) >> 1);
            const TokenEntry& e = token_dict[mid];
            if (e.hash < h) {
                lo = mid + 1;
            } else if (e.hash > h) {
                hi = mid;
            } else {
                uint32_t min_l = std::min(e.str_len, static_cast<uint32_t>(len));
                int cmp = std::memcmp(token_str + e.str_off, tok, min_l);
                if (cmp < 0 || (cmp == 0 && e.str_len < len)) {
                    lo = mid + 1;
                } else if (cmp > 0 || (cmp == 0 && e.str_len > len)) {
                    hi = mid;
                } else {
                    return &e;
                }
            }
        }
        return nullptr;
    }
};

// Compute squared distance from query point (qx, qy, qz) to all 4 child AABBs
// in a QBVHNode simultaneously using ARM64 NEON (or portable 4-wide scalar).
static inline void eval_node_d2(const QBVHNode& node, float qx, float qy, float qz, float out_d2[4]) {
#if HW_HAS_NEON
    float32x4_t vqx = vdupq_n_f32(qx);
    float32x4_t vqy = vdupq_n_f32(qy);
    float32x4_t vqz = vdupq_n_f32(qz);
    float32x4_t vzero = vdupq_n_f32(0.0f);

    float32x4_t dx = vmaxq_f32(vsubq_f32(vld1q_f32(node.min_x), vqx),
                               vsubq_f32(vqx, vld1q_f32(node.max_x)));
    dx = vmaxq_f32(dx, vzero);

    float32x4_t dy = vmaxq_f32(vsubq_f32(vld1q_f32(node.min_y), vqy),
                               vsubq_f32(vqy, vld1q_f32(node.max_y)));
    dy = vmaxq_f32(dy, vzero);

    float32x4_t dz = vmaxq_f32(vsubq_f32(vld1q_f32(node.min_z), vqz),
                               vsubq_f32(vqz, vld1q_f32(node.max_z)));
    dz = vmaxq_f32(dz, vzero);

    float32x4_t d2 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
    vst1q_f32(out_d2, d2);
#else
    for (int c = 0; c < 4; ++c) {
        float dx = std::max(0.0f, std::max(node.min_x[c] - qx, qx - node.max_x[c]));
        float dy = std::max(0.0f, std::max(node.min_y[c] - qy, qy - node.max_y[c]));
        float dz = std::max(0.0f, std::max(node.min_z[c] - qz, qz - node.max_z[c]));
        out_d2[c] = dx * dx + dy * dy + dz * dz;
    }
#endif
}

struct QueryWorkspace {
    HitMaxHeap topk;
    std::vector<Hit> all_hits;
    TraversalMinHeap pq;
    std::vector<uint32_t> dfs_stack;
    std::vector<char> out_buf;

    QueryWorkspace() {
        pq.data.reserve(1024);
        dfs_stack.reserve(256);
        all_hits.reserve(1024);
        out_buf.reserve(4096);
    }
};

// SIMD-accelerated scan of a contiguous range of points [start, start+count).
// Calls `on_candidate(local_idx)` only for points whose float32 squared chord
// distance <= thresh_c2 (which may shrink dynamically during top-k search).
template <typename OnCandidate>
static inline void scan_range_simd(const Vec3f* xyz, uint32_t start, uint32_t count,
                                   float qx, float qy, float qz,
                                   float& thresh_c2, OnCandidate&& on_candidate) {
#if HW_HAS_NEON
    float32x4_t vqx = vdupq_n_f32(qx);
    float32x4_t vqy = vdupq_n_f32(qy);
    float32x4_t vqz = vdupq_n_f32(qz);
    float32x4_t vthr = vdupq_n_f32(thresh_c2);

    uint32_t i = 0;
    for (; i + 4 <= count; i += 4) {
        float32x4x3_t pts = vld3q_f32(&xyz[start + i].x);
        float32x4_t dx = vsubq_f32(pts.val[0], vqx);
        float32x4_t dy = vsubq_f32(pts.val[1], vqy);
        float32x4_t dz = vsubq_f32(pts.val[2], vqz);
        float32x4_t d2 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
        uint32x4_t mask = vcleq_f32(d2, vthr);
        if (vmaxvq_u32(mask) != 0) {
            uint32_t m[4];
            vst1q_u32(m, mask);
            for (uint32_t lane = 0; lane < 4; ++lane) {
                if (m[lane]) {
                    on_candidate(start + i + lane);
                }
            }
            vthr = vdupq_n_f32(thresh_c2);
        }
    }
    if (i < count) {
        // Safe because xyz has 3 sentinel Vec3f at the end
        float32x4x3_t pts = vld3q_f32(&xyz[start + i].x);
        float32x4_t dx = vsubq_f32(pts.val[0], vqx);
        float32x4_t dy = vsubq_f32(pts.val[1], vqy);
        float32x4_t dz = vsubq_f32(pts.val[2], vqz);
        float32x4_t d2 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
        uint32x4_t mask = vcleq_f32(d2, vthr);
        if (vmaxvq_u32(mask) != 0) {
            uint32_t m[4];
            vst1q_u32(m, mask);
            uint32_t rem = count - i;
            for (uint32_t lane = 0; lane < rem; ++lane) {
                if (m[lane]) {
                    on_candidate(start + i + lane);
                }
            }
        }
    }
#else
    for (uint32_t i = 0; i < count; ++i) {
        const Vec3f& p = xyz[start + i];
        float dx = p.x - qx;
        float dy = p.y - qy;
        float dz = p.z - qz;
        float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 <= thresh_c2) {
            on_candidate(start + i);
        }
    }
#endif
}

template <bool UseOrigMap>
static void run_flat_query(const IndexView& idx, const Vec3f* xyz, const uint32_t* orig_map,
                           uint32_t start, uint32_t count,
                           double qlat, double qlon, uint32_t k, double radius,
                           QueryWorkspace& ws) {
    QueryCtx qctx = QueryCtx::make(qlat, qlon);
    Vec3f qv = latlon_to_vec3f(qlat, qlon);
    float thresh_c2 = dist_m_to_thresh_c2(radius);

    if (k == 0) {
        ws.all_hits.clear();
        scan_range_simd(xyz, start, count, qv.x, qv.y, qv.z, thresh_c2, [&](uint32_t loc) {
            uint32_t gidx = UseOrigMap ? orig_map[loc] : loc;
            double d = exact_distance_ctx(qctx, idx.cold_lat[gidx], idx.cold_lon[gidx]);
            if (radius < 0.0 || d <= radius) {
                ws.all_hits.push_back({d, idx.get_id(gidx)});
            }
        });
        std::sort(ws.all_hits.begin(), ws.all_hits.end(), hit_better);
    } else if (k == 1) {
        ws.all_hits.clear();
        bool found = false;
        double best_d = std::numeric_limits<double>::infinity();
        uint64_t best_id = 0;
        scan_range_simd(xyz, start, count, qv.x, qv.y, qv.z, thresh_c2, [&](uint32_t loc) {
            uint32_t gidx = UseOrigMap ? orig_map[loc] : loc;
            double d = exact_distance_ctx(qctx, idx.cold_lat[gidx], idx.cold_lon[gidx]);
            if (radius >= 0.0 && d > radius) return;
            uint64_t id = idx.get_id(gidx);
            if (!found || d < best_d || (d == best_d && id < best_id)) {
                found = true;
                best_d = d;
                best_id = id;
                float new_thr = dist_m_to_thresh_c2(best_d);
                if (new_thr < thresh_c2) thresh_c2 = new_thr;
            }
        });
        if (found) ws.all_hits.push_back({best_d, best_id});
    } else {
        ws.topk.reset(k);
        scan_range_simd(xyz, start, count, qv.x, qv.y, qv.z, thresh_c2, [&](uint32_t loc) {
            uint32_t gidx = UseOrigMap ? orig_map[loc] : loc;
            double d = exact_distance_ctx(qctx, idx.cold_lat[gidx], idx.cold_lon[gidx]);
            if (radius >= 0.0 && d > radius) return;
            uint64_t id = idx.get_id(gidx);
            ws.topk.push(d, id);
            if (ws.topk.full()) {
                float new_thr = dist_m_to_thresh_c2(ws.topk.worst().dist);
                if (new_thr < thresh_c2) thresh_c2 = new_thr;
            }
        });
        ws.all_hits.assign(ws.topk.data.begin(), ws.topk.data.end());
        std::sort(ws.all_hits.begin(), ws.all_hits.end(), hit_better);
    }
}

template <bool UseOrigMap>
static void run_qbvh_query(const IndexView& idx, const QBVHNode* nodes, uint32_t root_idx,
                           const Vec3f* xyz, const uint32_t* orig_map, uint32_t xyz_base,
                           double qlat, double qlon, uint32_t k, double radius,
                           QueryWorkspace& ws) {
    QueryCtx qctx = QueryCtx::make(qlat, qlon);
    Vec3f qv = latlon_to_vec3f(qlat, qlon);
    float thresh_c2 = dist_m_to_thresh_c2(radius);

    if (k == 0) {
        // Unlimited k: fixed radius threshold -> fast DFS with zero heap overhead
        ws.all_hits.clear();
        ws.dfs_stack.clear();
        ws.dfs_stack.push_back(root_idx);

        float d2[4];
        while (!ws.dfs_stack.empty()) {
            uint32_t nidx = ws.dfs_stack.back();
            ws.dfs_stack.pop_back();
            const QBVHNode& node = nodes[nidx];
            eval_node_d2(node, qv.x, qv.y, qv.z, d2);
            for (int c = 0; c < 4; ++c) {
                if (d2[c] <= thresh_c2) {
                    uint32_t ch = node.child[c];
                    if (ch & LEAF_BIT) {
                        uint32_t lstart = xyz_base + (ch & ~LEAF_BIT);
                        uint32_t lcnt = node.count[c];
                        scan_range_simd(xyz, lstart, lcnt, qv.x, qv.y, qv.z, thresh_c2,
                                        [&](uint32_t loc) {
                            uint32_t gidx = UseOrigMap ? orig_map[loc] : loc;
                            double d = exact_distance_ctx(qctx, idx.cold_lat[gidx], idx.cold_lon[gidx]);
                            if (radius < 0.0 || d <= radius) {
                                ws.all_hits.push_back({d, idx.get_id(gidx)});
                            }
                        });
                    } else if (ch != INVALID_CHILD) {
                        ws.dfs_stack.push_back(ch);
                    }
                }
            }
        }
        std::sort(ws.all_hits.begin(), ws.all_hits.end(), hit_better);
        return;
    }

    // Best-First Search for top-k (k >= 1)
    ws.pq.clear();
    ws.pq.push(0.0f, root_idx, 0u);

    if (k == 1) {
        ws.all_hits.clear();
        bool found = false;
        double best_d = std::numeric_limits<double>::infinity();
        uint64_t best_id = 0;

        float d2[4];
        while (!ws.pq.empty()) {
            if (ws.pq.top().d2 > thresh_c2) break;
            QueueItem cur = ws.pq.pop();
            if (cur.count > 0) {
                // Leaf
                uint32_t lstart = xyz_base + (cur.node & ~LEAF_BIT);
                scan_range_simd(xyz, lstart, cur.count, qv.x, qv.y, qv.z, thresh_c2,
                                [&](uint32_t loc) {
                    uint32_t gidx = UseOrigMap ? orig_map[loc] : loc;
                    double d = exact_distance_ctx(qctx, idx.cold_lat[gidx], idx.cold_lon[gidx]);
                    if (radius >= 0.0 && d > radius) return;
                    uint64_t id = idx.get_id(gidx);
                    if (!found || d < best_d || (d == best_d && id < best_id)) {
                        found = true;
                        best_d = d;
                        best_id = id;
                        float new_thr = dist_m_to_thresh_c2(best_d);
                        if (new_thr < thresh_c2) thresh_c2 = new_thr;
                    }
                });
            } else {
                const QBVHNode& node = nodes[cur.node];
                eval_node_d2(node, qv.x, qv.y, qv.z, d2);
                for (int c = 0; c < 4; ++c) {
                    if (d2[c] <= thresh_c2) {
                        uint32_t ch = node.child[c];
                        if (ch & LEAF_BIT) {
                            ws.pq.push(d2[c], ch, node.count[c]);
                        } else if (ch != INVALID_CHILD) {
                            ws.pq.push(d2[c], ch, 0u);
                        }
                    }
                }
            }
        }
        if (found) ws.all_hits.push_back({best_d, best_id});
        return;
    }

    // General k > 1
    ws.topk.reset(k);
    float d2[4];
    while (!ws.pq.empty()) {
        if (ws.pq.top().d2 > thresh_c2) break;
        QueueItem cur = ws.pq.pop();
        if (cur.count > 0) {
            uint32_t lstart = xyz_base + (cur.node & ~LEAF_BIT);
            scan_range_simd(xyz, lstart, cur.count, qv.x, qv.y, qv.z, thresh_c2,
                            [&](uint32_t loc) {
                uint32_t gidx = UseOrigMap ? orig_map[loc] : loc;
                double d = exact_distance_ctx(qctx, idx.cold_lat[gidx], idx.cold_lon[gidx]);
                if (radius >= 0.0 && d > radius) return;
                uint64_t id = idx.get_id(gidx);
                ws.topk.push(d, id);
                if (ws.topk.full()) {
                    float new_thr = dist_m_to_thresh_c2(ws.topk.worst().dist);
                    if (new_thr < thresh_c2) thresh_c2 = new_thr;
                }
            });
        } else {
            const QBVHNode& node = nodes[cur.node];
            eval_node_d2(node, qv.x, qv.y, qv.z, d2);
            for (int c = 0; c < 4; ++c) {
                if (d2[c] <= thresh_c2) {
                    uint32_t ch = node.child[c];
                    if (ch & LEAF_BIT) {
                        ws.pq.push(d2[c], ch, node.count[c]);
                    } else if (ch != INVALID_CHILD) {
                        ws.pq.push(d2[c], ch, 0u);
                    }
                }
            }
        }
    }
    ws.all_hits.assign(ws.topk.data.begin(), ws.topk.data.end());
    std::sort(ws.all_hits.begin(), ws.all_hits.end(), hit_better);
}

static inline void append_u64(std::vector<char>& buf, uint64_t v) {
    char tmp[24];
    int n = 0;
    do {
        tmp[n++] = static_cast<char>('0' + (v % 10ULL));
        v /= 10ULL;
    } while (v > 0);
    while (n > 0) buf.push_back(tmp[--n]);
}

static int cmd_query(const char* index_path) {
    int fd = ::open(index_path, O_RDONLY);
    if (fd < 0) {
        std::fprintf(stderr, "error: cannot open index file: %s\n", index_path);
        return 1;
    }
    struct stat st;
    if (::fstat(fd, &st) != 0 || static_cast<size_t>(st.st_size) < sizeof(FileHeader)) {
        ::close(fd);
        std::fprintf(stderr, "error: invalid index file\n");
        return 1;
    }
    size_t sz = static_cast<size_t>(st.st_size);
    void* mem = ::mmap(nullptr, sz, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (mem == MAP_FAILED) {
        std::fprintf(stderr, "error: mmap index failed\n");
        return 1;
    }

    IndexView idx;
    idx.base = static_cast<const uint8_t*>(mem);
    idx.size = sz;
    idx.hdr = reinterpret_cast<const FileHeader*>(idx.base);
    if (idx.hdr->magic != FILE_MAGIC || idx.hdr->version != FILE_VERSION) {
        ::munmap(mem, sz);
        std::fprintf(stderr, "error: bad index magic or version\n");
        return 1;
    }

    idx.global_nodes = reinterpret_cast<const QBVHNode*>(idx.base + idx.hdr->global_nodes_off);
    idx.global_xyz = reinterpret_cast<const Vec3f*>(idx.base + idx.hdr->global_xyz_off);
    idx.cold_lat = reinterpret_cast<const double*>(idx.base + idx.hdr->cold_lat_off);
    idx.cold_lon = reinterpret_cast<const double*>(idx.base + idx.hdr->cold_lon_off);
    if (idx.hdr->id_is_64bit) {
        idx.cold_id64 = reinterpret_cast<const uint64_t*>(idx.base + idx.hdr->cold_id_off);
    } else {
        idx.cold_id32 = reinterpret_cast<const uint32_t*>(idx.base + idx.hdr->cold_id_off);
    }
    idx.token_dict = reinterpret_cast<const TokenEntry*>(idx.base + idx.hdr->token_dict_off);
    idx.token_str = reinterpret_cast<const char*>(idx.base + idx.hdr->token_str_off);
    idx.token_nodes = reinterpret_cast<const QBVHNode*>(idx.base + idx.hdr->token_nodes_off);
    idx.token_xyz = reinterpret_cast<const Vec3f*>(idx.base + idx.hdr->token_xyz_off);
    idx.token_orig = reinterpret_cast<const uint32_t*>(idx.base + idx.hdr->token_orig_off);

    QueryWorkspace ws;

    // Stream queries from stdin, flush every line immediately
    char* line = nullptr;
    size_t line_cap = 0;
    ssize_t line_len;
    while ((line_len = ::getline(&line, &line_cap, stdin)) >= 0) {
        while (line_len > 0 && (line[line_len - 1] == '\n' || line[line_len - 1] == '\r')) {
            line[--line_len] = '\0';
        }
        if (line_len == 0) continue;

        char* p = line;
        char* next_p = nullptr;
        double qlat = std::strtod(p, &next_p);
        p = (*next_p == '\t') ? next_p + 1 : next_p;
        double qlon = std::strtod(p, &next_p);
        p = (*next_p == '\t') ? next_p + 1 : next_p;
        uint32_t k = static_cast<uint32_t>(std::strtoull(p, &next_p, 10));
        p = (*next_p == '\t') ? next_p + 1 : next_p;
        double radius = std::strtod(p, &next_p);
        p = (*next_p == '\t') ? next_p + 1 : next_p;
        const char* tok = p;
        size_t tok_len = static_cast<size_t>(line + line_len - p);

        ws.all_hits.clear();
        if (idx.hdr->num_points > 0) {
            if (tok_len == 1 && tok[0] == '-') {
                uint32_t eff_k = (k >= idx.hdr->num_points) ? 0u : k;
                if (idx.hdr->num_points <= FLAT_SCAN_LIMIT) {
                    run_flat_query<false>(idx, idx.global_xyz, nullptr, 0,
                                          static_cast<uint32_t>(idx.hdr->num_points),
                                          qlat, qlon, eff_k, radius, ws);
                } else {
                    run_qbvh_query<false>(idx, idx.global_nodes, 0, idx.global_xyz, nullptr, 0,
                                          qlat, qlon, eff_k, radius, ws);
                }
            } else {
                const TokenEntry* te = idx.find_token(tok, tok_len);
                if (te != nullptr) {
                    uint32_t eff_k = (k >= te->count) ? 0u : k;
                    if (te->mode == TOKEN_ALIAS_GLOBAL) {
                        if (idx.hdr->num_points <= FLAT_SCAN_LIMIT) {
                            run_flat_query<false>(idx, idx.global_xyz, nullptr, 0,
                                                  static_cast<uint32_t>(idx.hdr->num_points),
                                                  qlat, qlon, eff_k, radius, ws);
                        } else {
                            run_qbvh_query<false>(idx, idx.global_nodes, 0, idx.global_xyz, nullptr, 0,
                                                  qlat, qlon, eff_k, radius, ws);
                        }
                    } else if (te->mode == TOKEN_FLAT) {
                        run_flat_query<true>(idx, idx.token_xyz, idx.token_orig,
                                             te->root_or_off, te->count,
                                             qlat, qlon, eff_k, radius, ws);
                    } else {
                        run_qbvh_query<true>(idx, idx.token_nodes, te->root_or_off,
                                             idx.token_xyz, idx.token_orig, te->xyz_base,
                                             qlat, qlon, eff_k, radius, ws);
                    }
                }
            }
        }

        ws.out_buf.clear();
        for (size_t i = 0; i < ws.all_hits.size(); ++i) {
            if (i > 0) ws.out_buf.push_back(' ');
            append_u64(ws.out_buf, ws.all_hits[i].id);
        }
        ws.out_buf.push_back('\n');
        if (!write_all(STDOUT_FILENO, ws.out_buf.data(), ws.out_buf.size())) {
            break;
        }
    }

    std::free(line);
    ::munmap(mem, sz);
    return 0;
}

// ============================================================================
// ENCODE & DECODE: Zero-Table 6-Face Gnomonic Cube Grid in Base-94
// ============================================================================
// Printable ASCII without whitespace: 33 ('!') to 126 ('~'), 94 symbols.
// Length L self-describes precision:
//   S(L) = floor(sqrt(94^L / 6))
//   Guaranteed worst-case great-circle error <= R * sqrt(2) / S(L):
//     L=4: S=3,607       -> max_err <= 2,498.1 m  (covers 10,000 m)
//     L=5: S=34,974      -> max_err <= 257.6 m
//     L=6: S=339,084     -> max_err <= 26.57 m    (covers 100 m)
//     L=7: S=3,287,546   -> max_err <= 2.741 m    (covers 3 m)
//     L=8: S=31,873,944  -> max_err <= 0.2827 m
//     L=9: S=309,028,605 -> max_err <= 0.02916 m
// Zero decoder tables (only a 10-element integer constant array = 80 bytes).

static constexpr uint64_t BASE94 = 94ULL;
static constexpr int MIN_CODE_LEN = 1;
static constexpr int MAX_CODE_LEN = 9;

static constexpr uint64_t isqrt_u128(unsigned __int128 x) {
    unsigned __int128 lo = 0, hi = (unsigned __int128)1 << 63;
    while (lo < hi) {
        unsigned __int128 mid = (lo + hi + 1) >> 1;
        if (mid * mid <= x) lo = mid;
        else hi = mid - 1;
    }
    return static_cast<uint64_t>(lo);
}

static constexpr uint64_t grid_s_for_len(int L) {
    unsigned __int128 cap = 1;
    for (int i = 0; i < L; ++i) cap *= BASE94;
    return isqrt_u128(cap / 6);
}

// Conservative upper bound on max great-circle error (meters) for length L
static inline double max_error_for_len(int L) {
    double s = static_cast<double>(grid_s_for_len(L));
    // Add 0.1% safety margin for float rounding & decimal formatting
    return EARTH_RADIUS_M * 1.4142135623730951 * 1.001 / s;
}

static void encode_point(double lat, double lon, double max_err_m, char out[16], int& out_len) {
    int L = MAX_CODE_LEN;
    for (int cand = MIN_CODE_LEN; cand <= MAX_CODE_LEN; ++cand) {
        if (max_error_for_len(cand) <= max_err_m) {
            L = cand;
            break;
        }
    }
    uint64_t S = grid_s_for_len(L);

    // Convert (lat, lon) to unit vector in double precision
    double phi = lat * DEG2RAD;
    double lam = canonical_lon(lon) * DEG2RAD;
    double x, y, z;
    if (lat == 90.0) {
        x = 0.0; y = 0.0; z = 1.0;
    } else if (lat == -90.0) {
        x = 0.0; y = 0.0; z = -1.0;
    } else {
        double c = std::cos(phi);
        x = c * std::cos(lam);
        y = c * std::sin(lam);
        z = std::sin(phi);
    }

    double ax = std::abs(x), ay = std::abs(y), az = std::abs(z);
    uint64_t face = 0;
    double u = 0.0, v = 0.0;
    if (ax >= ay && ax >= az) {
        if (x >= 0.0) { face = 0; u = y / ax; v = z / ax; }
        else          { face = 1; u = -y / ax; v = z / ax; }
    } else if (ay >= ax && ay >= az) {
        if (y >= 0.0) { face = 2; u = -x / ay; v = z / ay; }
        else          { face = 3; u = x / ay; v = z / ay; }
    } else {
        if (z >= 0.0) { face = 4; u = y / az; v = -x / az; }
        else          { face = 5; u = y / az; v = x / az; }
    }

    auto quant = [S](double t) -> uint64_t {
        double q = std::floor((t + 1.0) * 0.5 * static_cast<double>(S));
        if (q < 0.0) return 0ULL;
        uint64_t qi = static_cast<uint64_t>(q);
        return (qi >= S) ? (S - 1ULL) : qi;
    };

    uint64_t ix = quant(u);
    uint64_t iy = quant(v);
    uint64_t code = (face * S + ix) * S + iy;

    for (int i = L - 1; i >= 0; --i) {
        out[i] = static_cast<char>('!' + (code % BASE94));
        code /= BASE94;
    }
    out_len = L;
}

static bool decode_point(const char* s, int len, double& lat_out, double& lon_out) {
    if (len < MIN_CODE_LEN || len > MAX_CODE_LEN) return false;
    uint64_t S = grid_s_for_len(len);
    uint64_t code = 0;
    for (int i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 33 || c > 126) return false;
        code = code * BASE94 + static_cast<uint64_t>(c - 33);
    }
    if (code >= 6ULL * S * S) return false;

    uint64_t iy = code % S;
    uint64_t tmp = code / S;
    uint64_t ix = tmp % S;
    uint64_t face = tmp / S;

    double inv_s = 2.0 / static_cast<double>(S);
    double u = (static_cast<double>(ix) + 0.5) * inv_s - 1.0;
    double v = (static_cast<double>(iy) + 0.5) * inv_s - 1.0;

    double x = 0.0, y = 0.0, z = 0.0;
    switch (face) {
        case 0: x =  1.0; y =  u; z =  v; break;
        case 1: x = -1.0; y = -u; z =  v; break;
        case 2: x = -u;   y =  1.0; z = v; break;
        case 3: x =  u;   y = -1.0; z = v; break;
        case 4: x = -v;   y =  u; z =  1.0; break;
        case 5: x =  v;   y =  u; z = -1.0; break;
        default: return false;
    }

    double norm = std::sqrt(x * x + y * y + z * z);
    x /= norm;
    y /= norm;
    z /= norm;
    if (z > 1.0) z = 1.0;
    if (z < -1.0) z = -1.0;

    lat_out = std::asin(z) * RAD2DEG;
    lon_out = std::atan2(y, x) * RAD2DEG;
    if (lat_out > 90.0) lat_out = 90.0;
    if (lat_out < -90.0) lat_out = -90.0;
    if (lon_out > 180.0) lon_out = 180.0;
    if (lon_out < -180.0) lon_out = -180.0;
    if (lon_out == 180.0) lon_out = -180.0;
    if (lat_out == 0.0) lat_out = 0.0;
    if (lon_out == 0.0) lon_out = 0.0;
    return true;
}

static int cmd_encode() {
    char* line = nullptr;
    size_t cap = 0;
    ssize_t n;
    char code_buf[16];
    while ((n = ::getline(&line, &cap, stdin)) >= 0) {
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (n == 0) continue;
        char* p = line;
        char* next_p = nullptr;
        double lat = std::strtod(p, &next_p);
        p = (*next_p == '\t') ? next_p + 1 : next_p;
        double lon = std::strtod(p, &next_p);
        p = (*next_p == '\t') ? next_p + 1 : next_p;
        double max_err = std::strtod(p, &next_p);

        int clen = 0;
        encode_point(lat, lon, max_err, code_buf, clen);
        code_buf[clen] = '\n';
        if (!write_all(STDOUT_FILENO, code_buf, static_cast<size_t>(clen + 1))) break;
    }
    std::free(line);
    return 0;
}

static int cmd_decode() {
    char* line = nullptr;
    size_t cap = 0;
    ssize_t n;
    char out_buf[64];
    while ((n = ::getline(&line, &cap, stdin)) >= 0) {
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (n == 0) continue;
        double lat = 0.0, lon = 0.0;
        if (!decode_point(line, static_cast<int>(n), lat, lon)) {
            std::fprintf(stderr, "error: invalid code: %s\n", line);
            std::free(line);
            return 1;
        }
        int len = std::snprintf(out_buf, sizeof(out_buf), "%.9f\t%.9f\n", lat, lon);
        if (!write_all(STDOUT_FILENO, out_buf, static_cast<size_t>(len))) break;
    }
    std::free(line);
    return 0;
}

} // namespace hw

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: run <build|query|encode|decode> [args...]\n");
        return 2;
    }
    const char* cmd = argv[1];
    if (std::strcmp(cmd, "build") == 0) {
        if (argc != 4) {
            std::fprintf(stderr, "usage: run build POINTS INDEX\n");
            return 2;
        }
        return hw::cmd_build(argv[2], argv[3]);
    }
    if (std::strcmp(cmd, "query") == 0) {
        if (argc != 3) {
            std::fprintf(stderr, "usage: run query INDEX\n");
            return 2;
        }
        return hw::cmd_query(argv[2]);
    }
    if (std::strcmp(cmd, "encode") == 0) {
        return hw::cmd_encode();
    }
    if (std::strcmp(cmd, "decode") == 0) {
        return hw::cmd_decode();
    }
    std::fprintf(stderr, "error: unknown command: %s\n", cmd);
    return 2;
}
