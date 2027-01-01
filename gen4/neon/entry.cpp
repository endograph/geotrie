#include "api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string_view>
#include <vector>

#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#define NEON_SIMD 1
#else
#define NEON_SIMD 0
#endif

namespace g4_neon {

static constexpr uint32_t EMPTY_CHILD = 0xFFFFFFFFu;
static constexpr uint32_t LEAF_FLAG   = 0x80000000u;
static constexpr uint32_t LEAF_MASK   = 0x7FFFFFFFu;

static constexpr uint32_t MAIN_LEAF_SIZE = 24;
static constexpr uint32_t TERM_LEAF_SIZE = 28;
static constexpr uint32_t SMALL_TERM_MAX = 64;

static constexpr uint32_t ATLAS_LEAF_FLAG     = 0x80000000u;
static constexpr uint32_t ATLAS_FALLBACK_CELL = 0xFFFFFFFFu;
static constexpr uint32_t MAX_CELL_ROWS       = 16;  // <= 64 points per certified cell
static constexpr uint32_t MAX_CELL_RUNS       = 12;
static constexpr uint32_t MAX_RAW_CANDS       = 256;

// Modular 24-bit stereographic quantization (8x sharper than global 24-bit):
// period = 2.2 / 8 = 0.275, half-safe = 0.1265 (>7 degrees on sphere), step = 1.639e-8.
static constexpr double STEREO_BOUND     = 1.1;
static constexpr double STEREO_SPAN      = 2.2;
static constexpr double STEREO_PERIOD    = STEREO_SPAN / 8.0;           // 0.275
static constexpr double STEREO_HALF_SAFE = STEREO_PERIOD * 0.46;        // 0.1265
static constexpr double STEREO_SCALE     = STEREO_PERIOD / 16777216.0;  // 1.639128e-8
static constexpr double STEREO_INV       = 16777216.0 / STEREO_PERIOD;
static constexpr float  STEREO_SCALE_F   = static_cast<float>(STEREO_SCALE);
// Max 2D quantization error = sqrt(2) * 0.5 * STEREO_SCALE = 1.16e-8; conformal <= 2.0 => 3D err <= 2.32e-8
static constexpr float  STEREO_ERR_R     = 2.7e-8f;

static inline float f32_down(double v) {
    float f = static_cast<float>(v);
    if (static_cast<double>(f) > v) {
        if (f == 0.0f) return -std::numeric_limits<float>::denorm_min();
        uint32_t u;
        std::memcpy(&u, &f, 4);
        u = (f > 0.0f) ? (u - 1u) : (u + 1u);
        std::memcpy(&f, &u, 4);
    }
    return f;
}

static inline float f32_up(double v) {
    float f = static_cast<float>(v);
    if (static_cast<double>(f) < v) {
        if (f == 0.0f) return std::numeric_limits<float>::denorm_min();
        uint32_t u;
        std::memcpy(&u, &f, 4);
        u = (f >= 0.0f) ? (u + 1u) : (u - 1u);
        std::memcpy(&f, &u, 4);
    }
    return f;
}

static inline uint64_t hash_token(std::string_view s) {
    uint64_t h = 0xcbf29ce484222325ull;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(s.data());
    size_t n = s.size();
    while (n >= 8) {
        uint64_t k;
        std::memcpy(&k, p, 8);
        h ^= k;
        h *= 0x100000001b3ull;
        p += 8;
        n -= 8;
    }
    while (n--) {
        h ^= *p++;
        h *= 0x100000001b3ull;
    }
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    h ^= h >> 33;
    return h ? h : 1ull;
}

// 128-byte aligned = 1 Apple M4 cache line
struct alignas(128) BVH4Node {
    float minx[4];
    float maxx[4];
    float miny[4];
    float maxy[4];
    float minz[4];
    float maxz[4];
    uint32_t child[4];
    uint32_t meta[4];
};
static_assert(sizeof(BVH4Node) == 128, "BVH4Node must be 128 bytes");

struct LeafMeta {
    double ox, oy, oz;
    float sx, sy, sz;
    float err_r;
    uint32_t block_off;
    uint32_t count;
};

struct HotBlock4 {
    uint16_t qx[4];
    uint16_t qy[4];
    uint16_t qz[4];
    uint32_t id[4];
}; // 40 bytes for 4 points = 10 B/pt

// Shared 24-bit stereographic 4-point row (40 bytes = 10 B/pt)
struct Row4 {
    uint8_t s_bytes[12];
    uint8_t t_bytes[12];
    uint32_t id[4];
};
static_assert(sizeof(Row4) == 40, "Row4 must be 40 bytes");

struct BBox {
    double minx, maxx, miny, maxy, minz, maxz;
    static BBox empty() {
        double inf = std::numeric_limits<double>::infinity();
        return {inf, -inf, inf, -inf, inf, -inf};
    }
    void expand(const Point& p) {
        if (p.x < minx) minx = p.x;
        if (p.x > maxx) maxx = p.x;
        if (p.y < miny) miny = p.y;
        if (p.y > maxy) maxy = p.y;
        if (p.z < minz) minz = p.z;
        if (p.z > maxz) maxz = p.z;
    }
};

struct Atlas {
    uint32_t grid_n = 0;
    uint32_t grid_shift = 0;
    std::vector<uint32_t> roots;
    std::vector<uint32_t> nodes;
    // Inline cell records: [header, run_0, run_1, ..., run_{n-1}]
    // header: bit 31 = hemi, bits 24..30 = n_runs, bits 0..23 = total_rows
    std::vector<uint32_t> records;
    std::vector<Row4> rows[2];
    std::vector<uint32_t> cold_orig[2];

    bool empty() const { return grid_n == 0; }

    size_t extra_bytes() const {
        return roots.capacity() * sizeof(uint32_t)
             + nodes.capacity() * sizeof(uint32_t)
             + records.capacity() * sizeof(uint32_t)
             + rows[0].capacity() * sizeof(Row4)
             + rows[1].capacity() * sizeof(Row4)
             + cold_orig[0].capacity() * sizeof(uint32_t)
             + cold_orig[1].capacity() * sizeof(uint32_t);
    }

    void shrink() {
        roots.shrink_to_fit();
        nodes.shrink_to_fit();
        records.shrink_to_fit();
        rows[0].shrink_to_fit();
        rows[1].shrink_to_fit();
        cold_orig[0].shrink_to_fit();
        cold_orig[1].shrink_to_fit();
    }
};

struct SubIndex {
    std::vector<BVH4Node> nodes;
    std::vector<LeafMeta> leaves;
    std::vector<HotBlock4> blocks; // Dropped when Atlas is built (saves 10 B/pt!)
    std::vector<uint32_t> cold_orig_idx;
    uint32_t root = EMPTY_CHILD;
    uint32_t n_pts = 0;
    Atlas atlas;

    size_t extra_bytes() const {
        return nodes.capacity() * sizeof(BVH4Node)
             + leaves.capacity() * sizeof(LeafMeta)
             + blocks.capacity() * sizeof(HotBlock4)
             + cold_orig_idx.capacity() * sizeof(uint32_t)
             + atlas.extra_bytes();
    }

    void shrink() {
        nodes.shrink_to_fit();
        leaves.shrink_to_fit();
        blocks.shrink_to_fit();
        cold_orig_idx.shrink_to_fit();
        atlas.shrink();
    }
};

// Flat pool for small terms (df <= SMALL_TERM_MAX): avoids per-term SubIndex overhead!
struct SmallTermPool {
    std::vector<LeafMeta> leaves;
    std::vector<HotBlock4> blocks;
    std::vector<uint32_t> cold_orig;

    size_t extra_bytes() const {
        return leaves.capacity() * sizeof(LeafMeta)
             + blocks.capacity() * sizeof(HotBlock4)
             + cold_orig.capacity() * sizeof(uint32_t);
    }

    void shrink() {
        leaves.shrink_to_fit();
        blocks.shrink_to_fit();
        cold_orig.shrink_to_fit();
    }
};

// ============================================================================
// Cube-Face & Stereographic Projection Helpers
// ============================================================================

static inline void project_cube(const Point& p, uint32_t& face, uint32_t& iu, uint32_t& iv) {
    double ax = std::fabs(p.x);
    double ay = std::fabs(p.y);
    double az = std::fabs(p.z);
    double u, v;
    if (ax >= ay && ax >= az) {
        face = (p.x >= 0.0) ? 0u : 1u;
        double inv = 1.0 / ax;
        u = p.y * inv;
        v = p.z * inv;
    } else if (ay >= az) {
        face = (p.y >= 0.0) ? 2u : 3u;
        double inv = 1.0 / ay;
        u = p.x * inv;
        v = p.z * inv;
    } else {
        face = (p.z >= 0.0) ? 4u : 5u;
        double inv = 1.0 / az;
        u = p.x * inv;
        v = p.y * inv;
    }
    double su = 0.5 * (u + 1.0);
    double sv = 0.5 * (v + 1.0);
    iu = (su <= 0.0) ? 0u : (su >= 1.0 ? 0xFFFFFFFFu : static_cast<uint32_t>(su * 4294967296.0));
    iv = (sv <= 0.0) ? 0u : (sv >= 1.0 ? 0xFFFFFFFFu : static_cast<uint32_t>(sv * 4294967296.0));
}

static inline Point unproject_cube(uint32_t face, double u, double v) {
    double x, y, z;
    switch (face) {
        case 0: x =  1.0; y = u;    z = v;    break;
        case 1: x = -1.0; y = u;    z = v;    break;
        case 2: x = u;    y =  1.0; z = v;    break;
        case 3: x = u;    y = -1.0; z = v;    break;
        case 4: x = u;    y = v;    z =  1.0; break;
        default:x = u;    y = v;    z = -1.0; break;
    }
    double inv = 1.0 / std::sqrt((x * x + y * y) + z * z);
    return {x * inv, y * inv, z * inv, 0};
}

static inline void write_u24(uint8_t* dst, uint32_t val) {
    dst[0] = static_cast<uint8_t>(val & 0xFFu);
    dst[1] = static_cast<uint8_t>((val >> 8) & 0xFFu);
    dst[2] = static_cast<uint8_t>((val >> 16) & 0xFFu);
}

static inline uint32_t quant_stereo_full(double v) {
    // Quantize v in [-1.1, 1.1] to 27-bit unsigned grid (step = STEREO_SCALE = 1.639e-8)
    double q = std::round((v + STEREO_BOUND) * STEREO_INV);
    if (q <= 0.0) return 0u;
    if (q >= 134217727.0) return 134217727u;
    return static_cast<uint32_t>(q);
}

static inline uint64_t morton2d(uint32_t x, uint32_t y) {
    auto part1by1 = [](uint32_t v) -> uint64_t {
        uint64_t r = v;
        r = (r | (r << 16)) & 0x0000FFFF0000FFFFull;
        r = (r | (r << 8))  & 0x00FF00FF00FF00FFull;
        r = (r | (r << 4))  & 0x0F0F0F0F0F0F0F0Full;
        r = (r | (r << 2))  & 0x3333333333333333ull;
        r = (r | (r << 1))  & 0x5555555555555555ull;
        return r;
    };
    return part1by1(x) | (part1by1(y) << 1);
}

// ============================================================================
// BVH4 Construction
// ============================================================================

struct BuildRange {
    uint32_t lo;
    uint32_t hi;
    BBox box;
};

static inline BBox compute_box(const Point* pts, const uint32_t* order, uint32_t lo, uint32_t hi) {
    BBox b = BBox::empty();
    for (uint32_t i = lo; i < hi; ++i) b.expand(pts[order[i]]);
    return b;
}

static inline uint32_t split_range(const Point* pts, uint32_t* order, const BuildRange& r) {
    double ex = r.box.maxx - r.box.minx;
    double ey = r.box.maxy - r.box.miny;
    double ez = r.box.maxz - r.box.minz;
    int axis = 0;
    double best_e = ex;
    if (ey > best_e) { best_e = ey; axis = 1; }
    if (ez > best_e) { best_e = ez; axis = 2; }

    uint32_t mid = r.lo + (r.hi - r.lo) / 2;
    if (best_e == 0.0) return mid;

    double split_val = (axis == 0) ? 0.5 * (r.box.minx + r.box.maxx)
                     : (axis == 1) ? 0.5 * (r.box.miny + r.box.maxy)
                                   : 0.5 * (r.box.minz + r.box.maxz);

    auto get_coord = [pts, axis](uint32_t idx) -> double {
        const Point& p = pts[idx];
        return axis == 0 ? p.x : (axis == 1 ? p.y : p.z);
    };

    uint32_t i = r.lo, j = r.hi;
    while (i < j) {
        while (i < j && get_coord(order[i]) < split_val) ++i;
        while (i < j && get_coord(order[j - 1]) >= split_val) --j;
        if (i < j) { std::swap(order[i], order[j - 1]); ++i; --j; }
    }

    if (i == r.lo || i == r.hi) {
        std::nth_element(order + r.lo, order + mid, order + r.hi,
                         [&](uint32_t a, uint32_t b) { return get_coord(a) < get_coord(b); });
        return mid;
    }
    return i;
}

static uint32_t pack_quantized_leaf(std::vector<LeafMeta>& leaves,
                                    std::vector<HotBlock4>& blocks,
                                    std::vector<uint32_t>& cold_orig,
                                    const Point* pts,
                                    const uint32_t* orig_indices,
                                    uint32_t count,
                                    const BBox& box,
                                    bool build_hot_blocks) {
    uint32_t leaf_id = static_cast<uint32_t>(leaves.size());
    uint32_t nblocks = (count + 3u) >> 2;

    if (!build_hot_blocks) {
        // Cold-only leaf (for Atlas-backed SubIndexes where BVH4 is only an exact fallback)
        uint32_t cold_off = static_cast<uint32_t>(cold_orig.size());
        uint32_t block_off = cold_off >> 2; // maintain block_off * 4 == cold_off
        uint32_t pad_off = block_off * 4u;
        if (pad_off < cold_off) {
            ++block_off;
            pad_off = block_off * 4u;
        }
        cold_orig.resize(pad_off + nblocks * 4u, 0u);
        for (uint32_t i = 0; i < count; ++i) {
            cold_orig[pad_off + i] = orig_indices[i];
        }
        leaves.push_back(LeafMeta{box.minx, box.miny, box.minz, 0.0f, 0.0f, 0.0f, 0.0f, block_off, count});
        return leaf_id;
    }

    uint32_t block_off = static_cast<uint32_t>(blocks.size());
    double ex = box.maxx - box.minx;
    double ey = box.maxy - box.miny;
    double ez = box.maxz - box.minz;
    float sx = (ex > 0.0) ? static_cast<float>(ex / 65535.0) : 0.0f;
    float sy = (ey > 0.0) ? static_cast<float>(ey / 65535.0) : 0.0f;
    float sz = (ez > 0.0) ? static_cast<float>(ez / 65535.0) : 0.0f;

    if (ex > 0.0 && sx == 0.0f) sx = std::numeric_limits<float>::min();
    if (ey > 0.0 && sy == 0.0f) sy = std::numeric_limits<float>::min();
    if (ez > 0.0 && sz == 0.0f) sz = std::numeric_limits<float>::min();

    double inv_sx = (sx > 0.0f) ? (1.0 / static_cast<double>(sx)) : 0.0;
    double inv_sy = (sy > 0.0f) ? (1.0 / static_cast<double>(sy)) : 0.0;
    double inv_sz = (sz > 0.0f) ? (1.0 / static_cast<double>(sz)) : 0.0;

    blocks.resize(block_off + nblocks);
    cold_orig.resize((block_off + nblocks) * 4u, 0u);

    double max_err = 0.0;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t orig = orig_indices[i];
        const Point& p = pts[orig];
        uint32_t b = block_off + (i >> 2);
        uint32_t lane = i & 3u;

        auto quant = [](double delta, double inv_s) -> uint16_t {
            if (inv_s == 0.0) return 0u;
            double v = std::round(delta * inv_s);
            if (v <= 0.0) return 0u;
            if (v >= 65535.0) return 65535u;
            return static_cast<uint16_t>(v);
        };

        uint16_t qx = quant(p.x - box.minx, inv_sx);
        uint16_t qy = quant(p.y - box.miny, inv_sy);
        uint16_t qz = quant(p.z - box.minz, inv_sz);

        blocks[b].qx[lane] = qx;
        blocks[b].qy[lane] = qy;
        blocks[b].qz[lane] = qz;
        blocks[b].id[lane] = p.id;
        cold_orig[b * 4u + lane] = orig;

        double dx = (box.minx + static_cast<double>(qx) * static_cast<double>(sx)) - p.x;
        double dy = (box.miny + static_cast<double>(qy) * static_cast<double>(sy)) - p.y;
        double dz = (box.minz + static_cast<double>(qz) * static_cast<double>(sz)) - p.z;
        double err = std::sqrt((dx * dx + dy * dy) + dz * dz);
        if (err > max_err) max_err = err;
    }

    uint32_t padded = nblocks * 4u;
    for (uint32_t i = count; i < padded; ++i) {
        uint32_t b = block_off + (i >> 2);
        uint32_t lane = i & 3u;
        blocks[b].qx[lane] = 0;
        blocks[b].qy[lane] = 0;
        blocks[b].qz[lane] = 0;
        blocks[b].id[lane] = 0;
        cold_orig[b * 4u + lane] = 0;
    }

    double leaf_diag = std::sqrt((ex * ex + ey * ey) + ez * ez);
    float err_r = f32_up(max_err * 1.001 + 1e-6 * leaf_diag + 1e-15);

    leaves.push_back(LeafMeta{
        box.minx, box.miny, box.minz,
        sx, sy, sz,
        err_r,
        block_off,
        count
    });
    return leaf_id;
}

static uint32_t build_bvh4_rec(SubIndex& idx, const Point* pts, uint32_t* order,
                               uint32_t lo, uint32_t hi, const BBox& box,
                               uint32_t leaf_size, bool build_hot_blocks) {
    if (hi - lo <= leaf_size) {
        uint32_t lid = pack_quantized_leaf(idx.leaves, idx.blocks, idx.cold_orig_idx,
                                           pts, order + lo, hi - lo, box, build_hot_blocks);
        return LEAF_FLAG | lid;
    }

    BuildRange kids[4];
    int nkids = 1;
    kids[0] = {lo, hi, box};

    while (nkids < 4) {
        int best = -1;
        uint32_t best_cnt = leaf_size;
        for (int i = 0; i < nkids; ++i) {
            uint32_t cnt = kids[i].hi - kids[i].lo;
            if (cnt > best_cnt) {
                best_cnt = cnt;
                best = i;
            }
        }
        if (best < 0) break;

        BuildRange cur = kids[best];
        uint32_t mid = split_range(pts, order, cur);
        BBox left_box = compute_box(pts, order, cur.lo, mid);
        BBox right_box = compute_box(pts, order, mid, cur.hi);
        kids[best] = {cur.lo, mid, left_box};
        kids[nkids++] = {mid, cur.hi, right_box};
    }

    uint32_t node_id = static_cast<uint32_t>(idx.nodes.size());
    idx.nodes.emplace_back();

    uint32_t child_ids[4] = {EMPTY_CHILD, EMPTY_CHILD, EMPTY_CHILD, EMPTY_CHILD};
    for (int i = 0; i < nkids; ++i) {
        child_ids[i] = build_bvh4_rec(idx, pts, order, kids[i].lo, kids[i].hi, kids[i].box,
                                      leaf_size, build_hot_blocks);
    }

    BVH4Node& nd = idx.nodes[node_id];
    for (int i = 0; i < nkids; ++i) {
        nd.minx[i] = f32_down(kids[i].box.minx);
        nd.maxx[i] = f32_up(kids[i].box.maxx);
        nd.miny[i] = f32_down(kids[i].box.miny);
        nd.maxy[i] = f32_up(kids[i].box.maxy);
        nd.minz[i] = f32_down(kids[i].box.minz);
        nd.maxz[i] = f32_up(kids[i].box.maxz);
        nd.child[i] = child_ids[i];
        nd.meta[i] = 0;
    }
    for (int i = nkids; i < 4; ++i) {
        nd.minx[i] = 0.0f; nd.maxx[i] = 0.0f;
        nd.miny[i] = 0.0f; nd.maxy[i] = 0.0f;
        nd.minz[i] = 0.0f; nd.maxz[i] = 0.0f;
        nd.child[i] = EMPTY_CHILD;
        nd.meta[i] = 0;
    }
    return node_id;
}

static void build_subindex(SubIndex& idx, const Point* pts, uint32_t* order, uint32_t n,
                           uint32_t leaf_size, bool build_hot_blocks) {
    idx.n_pts = n;
    if (n == 0) {
        idx.root = EMPTY_CHILD;
        return;
    }
    uint32_t est_leaves = (n + leaf_size - 1) / leaf_size;
    idx.leaves.reserve(est_leaves + 4);
    idx.nodes.reserve(est_leaves / 2 + 4);
    if (build_hot_blocks) idx.blocks.reserve((n + 3) / 4 + est_leaves);
    idx.cold_orig_idx.reserve(((n + 3) / 4 + est_leaves) * 4u);

    BBox root_box = compute_box(pts, order, 0, n);
    idx.root = build_bvh4_rec(idx, pts, order, 0, n, root_box, leaf_size, build_hot_blocks);
}

// ============================================================================
// Query Execution Helpers
// ============================================================================

struct Cand {
    float d2_lo;
    float d2_hi;
    uint32_t id;
    uint32_t slot;
};

struct ExactHit {
    double d2;
    uint32_t id;
};

static inline float tau_to_box_prune(double tau_lim) {
    if (tau_lim == 0.0) return 0.0f;
    if (std::isinf(tau_lim)) return std::numeric_limits<float>::infinity();
    return static_cast<float>(tau_lim) * (1.0f + 2e-5f) + 1e-30f;
}

static inline float fast_leaf_cutoff(double tau_lim, float e) {
    if (std::isinf(tau_lim)) return std::numeric_limits<float>::infinity();
    float s = std::sqrt(static_cast<float>(tau_lim) * (1.0f + 1e-6f)) + e;
    return s * s * (1.0f + 2e-5f) + 1e-29f;
}

static size_t search_subindex_exact(const SubIndex& idx, const Point* orig_pts,
                                    const g4::Query& q, uint32_t out_ids[10],
                                    uint32_t* out_orig = nullptr) {
    if (idx.root == EMPTY_CHILD) return 0;

    struct HitIdx { double d2; uint32_t id; uint32_t orig; };
    HitIdx best[10];
    int count = 0;
    double tau = q.radius2;

    float qx_lo = f32_down(q.center.x), qx_hi = f32_up(q.center.x);
    float qy_lo = f32_down(q.center.y), qy_hi = f32_up(q.center.y);
    float qz_lo = f32_down(q.center.z), qz_hi = f32_up(q.center.z);
    float box_prune = tau_to_box_prune(tau);

#if NEON_SIMD
    float32x4_t vqx_lo = vdupq_n_f32(qx_lo), vqx_hi = vdupq_n_f32(qx_hi);
    float32x4_t vqy_lo = vdupq_n_f32(qy_lo), vqy_hi = vdupq_n_f32(qy_hi);
    float32x4_t vqz_lo = vdupq_n_f32(qz_lo), vqz_hi = vdupq_n_f32(qz_hi);
    float32x4_t vzero = vdupq_n_f32(0.0f);
#endif

    struct StackItem { uint32_t node; float d2; };
    StackItem stack[256];
    int sp = 0;
    uint32_t cur = idx.root;

    for (;;) {
        if (cur & LEAF_FLAG) {
            const LeafMeta& lf = idx.leaves[cur & LEAF_MASK];
            const uint32_t base = lf.block_off * 4u;
            for (uint32_t i = 0; i < lf.count; ++i) {
                uint32_t orig = idx.cold_orig_idx[base + i];
                const Point& p = orig_pts[orig];
                double d2 = dist2(q.center, p);
                if (d2 > tau) continue;
                if (count < 10) {
                    int pos = count++;
                    while (pos > 0 && (d2 < best[pos - 1].d2 || (d2 == best[pos - 1].d2 && p.id < best[pos - 1].id))) {
                        best[pos] = best[pos - 1];
                        --pos;
                    }
                    best[pos] = {d2, p.id, orig};
                    if (count == 10 && best[9].d2 < tau) {
                        tau = best[9].d2;
                        box_prune = tau_to_box_prune(tau);
                    }
                } else if (d2 < best[9].d2 || (d2 == best[9].d2 && p.id < best[9].id)) {
                    int pos = 9;
                    while (pos > 0 && (d2 < best[pos - 1].d2 || (d2 == best[pos - 1].d2 && p.id < best[pos - 1].id))) {
                        best[pos] = best[pos - 1];
                        --pos;
                    }
                    best[pos] = {d2, p.id, orig};
                    if (best[9].d2 < tau) {
                        tau = best[9].d2;
                        box_prune = tau_to_box_prune(tau);
                    }
                }
            }
        } else {
            const BVH4Node& nd = idx.nodes[cur];
            float d2s[4];
#if NEON_SIMD
            float32x4_t dx = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(nd.minx), vqx_hi),
                                                 vsubq_f32(vqx_lo, vld1q_f32(nd.maxx))), vzero);
            float32x4_t dy = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(nd.miny), vqy_hi),
                                                 vsubq_f32(vqy_lo, vld1q_f32(nd.maxy))), vzero);
            float32x4_t dz = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(nd.minz), vqz_hi),
                                                 vsubq_f32(vqz_lo, vld1q_f32(nd.maxz))), vzero);
            float32x4_t vd2 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
            vst1q_f32(d2s, vd2);
#else
            for (int c = 0; c < 4; ++c) {
                float dx = std::max(0.0f, std::max(nd.minx[c] - qx_hi, qx_lo - nd.maxx[c]));
                float dy = std::max(0.0f, std::max(nd.miny[c] - qy_hi, qy_lo - nd.maxy[c]));
                float dz = std::max(0.0f, std::max(nd.minz[c] - qz_hi, qz_lo - nd.maxz[c]));
                d2s[c] = (dx * dx + dy * dy) + dz * dz;
            }
#endif
            StackItem kids[4];
            int nk = 0;
            for (int c = 0; c < 4; ++c) {
                if (nd.child[c] != EMPTY_CHILD && d2s[c] <= box_prune) {
                    kids[nk++] = {nd.child[c], d2s[c]};
                }
            }
            if (nk > 0) {
                for (int i = 1; i < nk; ++i) {
                    StackItem key = kids[i];
                    int j = i - 1;
                    while (j >= 0 && kids[j].d2 > key.d2) { kids[j + 1] = kids[j]; --j; }
                    kids[j + 1] = key;
                }
                for (int i = nk - 1; i >= 1; --i) stack[sp++] = kids[i];
                cur = kids[0].node;
                continue;
            }
        }

        bool found = false;
        while (sp > 0) {
            StackItem it = stack[--sp];
            if (it.d2 <= box_prune) { cur = it.node; found = true; break; }
        }
        if (!found) break;
    }

    for (int i = 0; i < count; ++i) {
        if (out_ids) out_ids[i] = best[i].id;
        if (out_orig) out_orig[i] = best[i].orig;
    }
    return static_cast<size_t>(count);
}

// ============================================================================
// Shared Row4 + Run-List Atlas Construction
// ============================================================================

struct RawCand {
    uint32_t orig;
    double d[4];
};

static bool collect_raw_cands(const SubIndex& idx, const Point* orig_pts,
                              const Point V[4], const double M[4],
                              RawCand raw[MAX_RAW_CANDS], uint32_t& raw_cnt) {
    raw_cnt = 0;
    if (idx.root == EMPTY_CHILD) return true;

    float vx_lo[4], vx_hi[4], vy_lo[4], vy_hi[4], vz_lo[4], vz_hi[4], m_f[4];
    for (int k = 0; k < 4; ++k) {
        vx_lo[k] = f32_down(V[k].x); vx_hi[k] = f32_up(V[k].x);
        vy_lo[k] = f32_down(V[k].y); vy_hi[k] = f32_up(V[k].y);
        vz_lo[k] = f32_down(V[k].z); vz_hi[k] = f32_up(V[k].z);
        m_f[k] = tau_to_box_prune(M[k]);
    }

    uint32_t stack[256];
    int sp = 0;
    stack[sp++] = idx.root;

    while (sp > 0) {
        uint32_t cur = stack[--sp];
        if (cur & LEAF_FLAG) {
            const LeafMeta& lf = idx.leaves[cur & LEAF_MASK];
            const uint32_t base = lf.block_off * 4u;
            for (uint32_t i = 0; i < lf.count; ++i) {
                uint32_t orig = idx.cold_orig_idx[base + i];
                const Point& p = orig_pts[orig];
                double d0 = dist2(V[0], p);
                double d1 = dist2(V[1], p);
                double d2 = dist2(V[2], p);
                double d3 = dist2(V[3], p);
                if (d0 <= M[0] || d1 <= M[1] || d2 <= M[2] || d3 <= M[3]) {
                    if (raw_cnt >= MAX_RAW_CANDS) return false;
                    raw[raw_cnt++] = {orig, {d0, d1, d2, d3}};
                }
            }
        } else {
            const BVH4Node& nd = idx.nodes[cur];
            for (int c = 0; c < 4; ++c) {
                if (nd.child[c] == EMPTY_CHILD) continue;
                bool pruned = true;
                for (int k = 0; k < 4; ++k) {
                    float dx = std::max(0.0f, std::max(nd.minx[c] - vx_hi[k], vx_lo[k] - nd.maxx[c]));
                    float dy = std::max(0.0f, std::max(nd.miny[c] - vy_hi[k], vy_lo[k] - nd.maxy[c]));
                    float dz = std::max(0.0f, std::max(nd.minz[c] - vz_hi[k], vz_lo[k] - nd.maxz[c]));
                    float d2 = (dx * dx + dy * dy) + dz * dz;
                    if (d2 <= m_f[k]) { pruned = false; break; }
                }
                if (!pruned) stack[sp++] = nd.child[c];
            }
        }
    }
    return true;
}

struct HemiItem2D {
    uint32_t qs;
    uint32_t qt;
    uint32_t orig;
};

// Recursive widest-axis 2D KD-ordering: packs every 4 consecutive points into tight 2D neighbors
// and keeps 1D roads in single contiguous runs!
static void kd_order_2d(HemiItem2D* arr, uint32_t lo, uint32_t hi) {
    if (hi - lo <= 4) return;
    uint32_t mins = arr[lo].qs, maxs = mins;
    uint32_t mint = arr[lo].qt, maxt = mint;
    for (uint32_t i = lo + 1; i < hi; ++i) {
        if (arr[i].qs < mins) mins = arr[i].qs;
        if (arr[i].qs > maxs) maxs = arr[i].qs;
        if (arr[i].qt < mint) mint = arr[i].qt;
        if (arr[i].qt > maxt) maxt = arr[i].qt;
    }
    // Split on widest axis at a multiple-of-4 boundary so Row4 boundaries align with KD splits!
    uint32_t n = hi - lo;
    uint32_t half = ((n / 2) + 2) & ~3u;
    if (half == 0) half = 4;
    if (half >= n) half = n / 2;
    uint32_t mid = lo + half;
    if (maxs - mins >= maxt - mint) {
        std::nth_element(arr + lo, arr + mid, arr + hi,
                         [](const HemiItem2D& a, const HemiItem2D& b) { return a.qs < b.qs; });
    } else {
        std::nth_element(arr + lo, arr + mid, arr + hi,
                         [](const HemiItem2D& a, const HemiItem2D& b) { return a.qt < b.qt; });
    }
    kd_order_2d(arr, lo, mid);
    kd_order_2d(arr, mid, hi);
}

static void build_atlas(SubIndex& idx, const Point* orig_pts, size_t total_orig_n,
                        uint32_t grid_n, uint32_t max_nodes) {
    if (idx.n_pts < 10) return;

    Atlas& at = idx.atlas;
    at.grid_n = grid_n;
    uint32_t log_g = 0;
    while ((1u << log_g) < grid_n) ++log_g;
    at.grid_shift = 32u - log_g;

    uint32_t n_roots = 6u * grid_n * grid_n;
    at.roots.assign(n_roots, ATLAS_FALLBACK_CELL);

    struct PtProj { uint32_t orig; uint32_t iu; uint32_t iv; uint32_t ridx; };
    std::vector<PtProj> all_proj;
    all_proj.reserve(idx.n_pts);

    std::vector<HemiItem2D> hemi_items[2];
    hemi_items[0].reserve(idx.n_pts);
    hemi_items[1].reserve(idx.n_pts);

    for (uint32_t l = 0; l < idx.leaves.size(); ++l) {
        const LeafMeta& lf = idx.leaves[l];
        uint32_t base = lf.block_off * 4u;
        for (uint32_t i = 0; i < lf.count; ++i) {
            uint32_t orig = idx.cold_orig_idx[base + i];
            const Point& p = orig_pts[orig];
            double n2 = (p.x * p.x + p.y * p.y) + p.z * p.z;
            if (std::fabs(n2 - 1.0) > 1e-9) {
                at.grid_n = 0;
                at.roots.clear();
                return;
            }
            if (p.z >= -0.05) {
                double inv = 1.0 / (1.0 + p.z);
                hemi_items[0].push_back({quant_stereo_full(p.x * inv), quant_stereo_full(p.y * inv), orig});
            }
            if (p.z <= 0.05) {
                double inv = 1.0 / (1.0 - p.z);
                hemi_items[1].push_back({quant_stereo_full(p.x * inv), quant_stereo_full(p.y * inv), orig});
            }

            uint32_t f, iu, iv;
            project_cube(p, f, iu, iv);
            uint32_t gx = iu >> at.grid_shift;
            uint32_t gy = iv >> at.grid_shift;
            all_proj.push_back({orig, iu, iv, (f * grid_n + gy) * grid_n + gx});
        }
    }

    std::vector<uint32_t> orig_to_row[2];
    for (int h = 0; h < 2; ++h) {
        auto& hi = hemi_items[h];
        if (!hi.empty()) kd_order_2d(hi.data(), 0, static_cast<uint32_t>(hi.size()));
        orig_to_row[h].assign(total_orig_n, EMPTY_CHILD);
        uint32_t cnt = static_cast<uint32_t>(hi.size());
        uint32_t nrows = (cnt + 3u) >> 2;
        at.rows[h].resize(nrows + 1);
        std::memset(at.rows[h].data(), 0, (nrows + 1) * sizeof(Row4));
        at.cold_orig[h].assign(nrows * 4u, EMPTY_CHILD);

        for (uint32_t i = 0; i < cnt; ++i) {
            uint32_t orig = hi[i].orig;
            const Point& p = orig_pts[orig];
            uint32_t r = i >> 2;
            uint32_t lane = i & 3u;
            orig_to_row[h][orig] = r;

            write_u24(at.rows[h][r].s_bytes + lane * 3u, hi[i].qs & 0xFFFFFFu);
            write_u24(at.rows[h][r].t_bytes + lane * 3u, hi[i].qt & 0xFFFFFFu);
            at.rows[h][r].id[lane] = p.id;
            at.cold_orig[h][r * 4u + lane] = orig;
        }
    }
    uint32_t bad_row[2] = {
        (hemi_items[0].size() % 4 != 0) ? static_cast<uint32_t>(hemi_items[0].size() / 4) : EMPTY_CHILD,
        (hemi_items[1].size() % 4 != 0) ? static_cast<uint32_t>(hemi_items[1].size() / 4) : EMPTY_CHILD
    };

    std::vector<uint32_t> r_off(n_roots + 1, 0);
    for (const auto& pp : all_proj) ++r_off[pp.ridx + 1];
    for (uint32_t i = 0; i < n_roots; ++i) r_off[i + 1] += r_off[i];
    std::vector<PtProj> bucketed(all_proj.size());
    std::vector<uint32_t> r_cur = r_off;
    for (const auto& pp : all_proj) bucketed[r_cur[pp.ridx]++] = pp;
    { std::vector<PtProj>().swap(all_proj); }

    struct CellJob {
        uint32_t target_idx;
        uint32_t pt_lo;
        uint32_t pt_hi;
        uint32_t u0;
        uint32_t v0;
        uint8_t is_root;
        uint8_t face;
        uint8_t u_bits;
        uint8_t v_bits;
    };

    RawCand raw[MAX_RAW_CANDS];

    auto try_certify = [&](uint32_t face, uint32_t u0, uint32_t v0, uint8_t u_bits, uint8_t v_bits,
                           uint32_t& out_hemi, uint32_t out_runs[MAX_CELL_RUNS], uint32_t& out_nruns) -> bool {
        double scale = 2.0 / 4294967296.0;
        uint64_t uw = 1ULL << u_bits;
        uint64_t vw = 1ULL << v_bits;
        constexpr double eps = 1e-11;
        double du0 = std::max(-1.0, static_cast<double>(u0) * scale - 1.0 - eps);
        double du1 = std::min( 1.0, static_cast<double>(static_cast<uint64_t>(u0) + uw) * scale - 1.0 + eps);
        double dv0 = std::max(-1.0, static_cast<double>(v0) * scale - 1.0 - eps);
        double dv1 = std::min( 1.0, static_cast<double>(static_cast<uint64_t>(v0) + vw) * scale - 1.0 + eps);

        Point V[4] = {
            unproject_cube(face, du0, dv0),
            unproject_cube(face, du1, dv0),
            unproject_cube(face, du0, dv1),
            unproject_cube(face, du1, dv1)
        };
        Point center = unproject_cube(face, 0.5 * (du0 + du1), 0.5 * (dv0 + dv1));
        uint32_t hemi = (center.z >= 0.0) ? 0u : 1u;

        for (int k = 0; k < 4; ++k) {
            if (hemi == 0 && V[k].z < -0.04) return false;
            if (hemi == 1 && V[k].z >  0.04) return false;
        }

        uint32_t w_orig[10];
        g4::Query cq{center, std::numeric_limits<double>::infinity(), {}};
        size_t nw = search_subindex_exact(idx, orig_pts, cq, nullptr, w_orig);
        if (nw < 10) return false;

        double M[4] = {0.0, 0.0, 0.0, 0.0};
        for (size_t j = 0; j < 10; ++j) {
            const Point& wp = orig_pts[w_orig[j]];
            for (int k = 0; k < 4; ++k) {
                double d = dist2(V[k], wp);
                if (d > M[k]) M[k] = d;
            }
        }
        for (int k = 0; k < 4; ++k) M[k] += 1e-12;

        uint32_t raw_cnt = 0;
        if (!collect_raw_cands(idx, orig_pts, V, M, raw, raw_cnt)) return false;

        uint32_t wit_idx[40];
        uint32_t nwit = 0;
        uint8_t in_wit[MAX_RAW_CANDS] = {};
        uint32_t tmp_idx[MAX_RAW_CANDS];
        for (uint32_t i = 0; i < raw_cnt; ++i) tmp_idx[i] = i;

        for (int k = 0; k < 4; ++k) {
            uint32_t topk = std::min<uint32_t>(10, raw_cnt);
            std::nth_element(tmp_idx, tmp_idx + topk, tmp_idx + raw_cnt,
                             [&](uint32_t a, uint32_t b) { return raw[a].d[k] < raw[b].d[k]; });
            for (uint32_t j = 0; j < topk; ++j) {
                uint32_t ir = tmp_idx[j];
                if (!in_wit[ir]) { in_wit[ir] = 1; wit_idx[nwit++] = ir; }
            }
        }

        uint32_t req_rows[MAX_RAW_CANDS];
        uint32_t n_req = 0;
        constexpr double dom_eps = 1e-12;
        const auto& o2r = orig_to_row[hemi];

        for (uint32_t i = 0; i < raw_cnt; ++i) {
            const double* di = raw[i].d;
            int beaten = 0;
            for (uint32_t w = 0; w < nwit; ++w) {
                uint32_t wi = wit_idx[w];
                if (wi == i) continue;
                const double* dw = raw[wi].d;
                if (dw[0] + dom_eps < di[0] && dw[1] + dom_eps < di[1] &&
                    dw[2] + dom_eps < di[2] && dw[3] + dom_eps < di[3]) {
                    if (++beaten >= 10) break;
                }
            }
            if (beaten < 10) {
                uint32_t r = o2r[raw[i].orig];
                if (r == EMPTY_CHILD || r == bad_row[hemi]) return false;
                req_rows[n_req++] = r;
            }
        }
        if (n_req == 0) return false;

        std::sort(req_rows, req_rows + n_req);
        uint32_t n_uniq = static_cast<uint32_t>(std::unique(req_rows, req_rows + n_req) - req_rows);
        if (n_uniq > MAX_CELL_ROWS) return false;

        // Verify NO wraparound for ALL 4 lanes of EVERY included row against ALL 4 corners!
        double vs[4], vt[4];
        for (int k = 0; k < 4; ++k) {
            double d = (hemi == 0) ? (1.0 + V[k].z) : (1.0 - V[k].z);
            vs[k] = V[k].x / d;
            vt[k] = V[k].y / d;
        }
        const uint32_t* cold_h = at.cold_orig[hemi].data();
        for (uint32_t ui = 0; ui < n_uniq; ++ui) {
            uint32_t r = req_rows[ui];
            for (uint32_t l = 0; l < 4; ++l) {
                const Point& rp = orig_pts[cold_h[r * 4u + l]];
                double rd = (hemi == 0) ? (1.0 + rp.z) : (1.0 - rp.z);
                double rs = rp.x / rd;
                double rt = rp.y / rd;
                for (int k = 0; k < 4; ++k) {
                    if (std::fabs(rs - vs[k]) >= STEREO_HALF_SAFE ||
                        std::fabs(rt - vt[k]) >= STEREO_HALF_SAFE) {
                        return false;
                    }
                }
            }
        }

        uint32_t nruns = 0;
        uint32_t total_rows = 0;
        uint32_t i = 0;
        while (i < n_uniq) {
            uint32_t start = req_rows[i];
            uint32_t len = 1;
            ++i;
            while (i < n_uniq && req_rows[i] == start + len && len < 255) { ++len; ++i; }
            if (nruns >= MAX_CELL_RUNS) return false;
            total_rows += len;
            if (total_rows > MAX_CELL_ROWS) return false;
            out_runs[nruns++] = (len << 24) | start;
        }
        out_hemi = hemi;
        out_nruns = nruns;
        return true;
    };

    std::vector<CellJob> q_pop, q_empty;
    q_pop.reserve(n_roots * 2);
    q_empty.reserve(n_roots * 2);

    for (uint32_t f = 0; f < 6; ++f) {
        for (uint32_t gy = 0; gy < grid_n; ++gy) {
            for (uint32_t gx = 0; gx < grid_n; ++gx) {
                uint32_t ridx = (f * grid_n + gy) * grid_n + gx;
                CellJob job{ridx, r_off[ridx], r_off[ridx + 1],
                            gx << at.grid_shift, gy << at.grid_shift,
                            1, static_cast<uint8_t>(f),
                            static_cast<uint8_t>(at.grid_shift), static_cast<uint8_t>(at.grid_shift)};
                if (job.pt_hi > job.pt_lo) q_pop.push_back(job);
                else q_empty.push_back(job);
            }
        }
    }

    auto process_queue = [&](std::vector<CellJob>& queue, std::vector<CellJob>* empty_sink,
                             uint32_t node_limit, uint8_t min_bits) {
        size_t head = 0;
        while (head < queue.size()) {
            CellJob job = queue[head++];
            uint32_t hemi = 0;
            uint32_t runs[MAX_CELL_RUNS];
            uint32_t nruns = 0;
            if (try_certify(job.face, job.u0, job.v0, job.u_bits, job.v_bits, hemi, runs, nruns)) {
                uint32_t rec_off = static_cast<uint32_t>(at.records.size());
                uint32_t tot_r = 0;
                for (uint32_t r = 0; r < nruns; ++r) tot_r += (runs[r] >> 24);
                at.records.push_back((hemi << 31) | (nruns << 24) | tot_r);
                for (uint32_t r = 0; r < nruns; ++r) at.records.push_back(runs[r]);
                uint32_t val = ATLAS_LEAF_FLAG | rec_off;
                if (job.is_root) at.roots[job.target_idx] = val;
                else at.nodes[job.target_idx] = val;
                continue;
            }

            if (at.nodes.size() + 2 > node_limit) continue;
            if (job.u_bits <= min_bits && job.v_bits <= min_bits) continue;

            uint8_t axis = (job.u_bits >= job.v_bits) ? 0u : 1u;
            if (job.pt_hi > job.pt_lo && job.u_bits > min_bits && job.v_bits > min_bits) {
                uint32_t minu = 0xFFFFFFFFu, maxu = 0, minv = 0xFFFFFFFFu, maxv = 0;
                for (uint32_t k = job.pt_lo; k < job.pt_hi; ++k) {
                    if (bucketed[k].iu < minu) minu = bucketed[k].iu;
                    if (bucketed[k].iu > maxu) maxu = bucketed[k].iu;
                    if (bucketed[k].iv < minv) minv = bucketed[k].iv;
                    if (bucketed[k].iv > maxv) maxv = bucketed[k].iv;
                }
                uint64_t su = static_cast<uint64_t>(maxu - minu);
                uint64_t sv = static_cast<uint64_t>(maxv - minv);
                uint64_t wu = 1ULL << job.u_bits;
                uint64_t wv = 1ULL << job.v_bits;
                if (su * 2 < wu && sv * 2 >= wv) axis = 0;
                else if (sv * 2 < wv && su * 2 >= wu) axis = 1;
                else axis = (wu >= wv) ? 0u : 1u;
            } else if (job.u_bits <= min_bits) {
                axis = 1;
            } else if (job.v_bits <= min_bits) {
                axis = 0;
            }

            uint8_t shift = (axis == 0) ? (job.u_bits - 1) : (job.v_bits - 1);
            uint32_t child_base = static_cast<uint32_t>(at.nodes.size());
            at.nodes.push_back(ATLAS_FALLBACK_CELL);
            at.nodes.push_back(ATLAS_FALLBACK_CELL);

            uint32_t internal_val = (static_cast<uint32_t>(axis) << 30)
                                  | (static_cast<uint32_t>(shift) << 25)
                                  | child_base;
            if (job.is_root) at.roots[job.target_idx] = internal_val;
            else at.nodes[job.target_idx] = internal_val;

            uint32_t mid = job.pt_lo;
            if (job.pt_hi > job.pt_lo) {
                uint32_t i = job.pt_lo, j = job.pt_hi;
                while (i < j) {
                    while (i < j && (((axis ? bucketed[i].iv : bucketed[i].iu) >> shift) & 1u) == 0) ++i;
                    while (i < j && (((axis ? bucketed[j - 1].iv : bucketed[j - 1].iu) >> shift) & 1u) == 1) --j;
                    if (i < j) { std::swap(bucketed[i], bucketed[j - 1]); ++i; --j; }
                }
                mid = i;
            }

            uint32_t half = 1u << shift;
            CellJob c0 = (axis == 0)
                ? CellJob{child_base,     job.pt_lo, mid,       job.u0,        job.v0, 0, job.face, shift, job.v_bits}
                : CellJob{child_base,     job.pt_lo, mid,       job.u0,        job.v0, 0, job.face, job.u_bits, shift};
            CellJob c1 = (axis == 0)
                ? CellJob{child_base + 1, mid,       job.pt_hi, job.u0 + half, job.v0, 0, job.face, shift, job.v_bits}
                : CellJob{child_base + 1, mid,       job.pt_hi, job.u0, job.v0 + half, 0, job.face, job.u_bits, shift};

            if (c0.pt_hi > c0.pt_lo || !empty_sink) queue.push_back(c0);
            else empty_sink->push_back(c0);

            if (c1.pt_hi > c1.pt_lo || !empty_sink) queue.push_back(c1);
            else empty_sink->push_back(c1);
        }
    };

    process_queue(q_pop, &q_empty, (max_nodes * 4u) / 5u, 6);
    process_queue(q_empty, nullptr, max_nodes, 13);
}

// ============================================================================
// Parallel 16-Element Bitonic NEON Evaluator
// ============================================================================

#if NEON_SIMD
static inline uint32x4_t rev4_u32(uint32x4_t v) {
    return vrev64q_u32(vextq_u32(v, v, 2));
}

static inline uint32x4_t bitonic4_u32(uint32x4_t v) {
    uint32x4_t ext2 = vextq_u32(v, v, 2);
    uint32x4_t lo2 = vminq_u32(v, ext2);
    uint32x4_t hi2 = vmaxq_u32(v, ext2);
    v = vcombine_u32(vget_low_u32(lo2), vget_low_u32(hi2));
    uint32x4_t rev1 = vrev64q_u32(v);
    return vtrn1q_u32(vminq_u32(v, rev1), vmaxq_u32(v, rev1));
}

static inline uint32x4_t sort4_u32(uint32x4_t v) {
    uint32x4_t rev1 = vrev64q_u32(v);
    uint32x4_t lo1 = vminq_u32(v, rev1);
    uint32x4_t hi1 = vmaxq_u32(v, rev1);
    v = vcombine_u32(vget_low_u32(vtrn1q_u32(lo1, hi1)),
                     vget_high_u32(vtrn1q_u32(hi1, lo1)));
    return bitonic4_u32(v);
}

static inline void merge_sort4_u32(uint32x4_t& a, uint32x4_t& b) {
    uint32x4_t br = rev4_u32(b);
    uint32x4_t lo = vminq_u32(a, br);
    uint32x4_t hi = vmaxq_u32(a, br);
    a = bitonic4_u32(lo);
    b = bitonic4_u32(hi);
}

static inline void sort16_u32(uint32x4_t& v0, uint32x4_t& v1, uint32x4_t& v2, uint32x4_t& v3) {
    v0 = sort4_u32(v0); v1 = sort4_u32(v1);
    v2 = sort4_u32(v2); v3 = sort4_u32(v3);
    merge_sort4_u32(v0, v1);
    merge_sort4_u32(v2, v3);
    uint32x4_t r2 = rev4_u32(v3), r3 = rev4_u32(v2);
    uint32x4_t lo0 = vminq_u32(v0, r2), hi0 = vmaxq_u32(v0, r2);
    uint32x4_t lo1 = vminq_u32(v1, r3), hi1 = vmaxq_u32(v1, r3);
    uint32x4_t t0 = vminq_u32(lo0, lo1), t1 = vmaxq_u32(lo0, lo1);
    uint32x4_t u0 = vminq_u32(hi0, hi1), u1 = vmaxq_u32(hi0, hi1);
    v0 = bitonic4_u32(t0); v1 = bitonic4_u32(t1);
    v2 = bitonic4_u32(u0); v3 = bitonic4_u32(u1);
}

static inline void merge_min16_u32(uint32x4_t& a0, uint32x4_t& a1, uint32x4_t& a2, uint32x4_t& a3,
                                   uint32x4_t b0, uint32x4_t b1, uint32x4_t b2, uint32x4_t b3) {
    uint32x4_t c0 = vminq_u32(a0, rev4_u32(b3));
    uint32x4_t c1 = vminq_u32(a1, rev4_u32(b2));
    uint32x4_t c2 = vminq_u32(a2, rev4_u32(b1));
    uint32x4_t c3 = vminq_u32(a3, rev4_u32(b0));
    uint32x4_t d0 = vminq_u32(c0, c2), d2 = vmaxq_u32(c0, c2);
    uint32x4_t d1 = vminq_u32(c1, c3), d3 = vmaxq_u32(c1, c3);
    uint32x4_t e0 = vminq_u32(d0, d1), e1 = vmaxq_u32(d0, d1);
    uint32x4_t e2 = vminq_u32(d2, d3), e3 = vmaxq_u32(d2, d3);
    a0 = bitonic4_u32(e0); a1 = bitonic4_u32(e1);
    a2 = bitonic4_u32(e2); a3 = bitonic4_u32(e3);
}
#endif

static inline size_t eval_atlas_runs(const Atlas& at, uint32_t rec_off, const Point* orig_pts,
                                     const g4::Query& q, uint32_t out[10]) {
    const uint32_t* rec = at.records.data() + rec_off;
    const uint32_t header = rec[0];
    const uint32_t hemi = header >> 31;
    const uint32_t n_runs = (header >> 24) & 0x7Fu;
    const uint32_t* runs = rec + 1;
    const Row4* rows_base = at.rows[hemi].data();

    // Flatten runs AND issue parallel software prefetches BEFORE stereographic divisions
    // so DRAM/L2 fetch latency overlaps with the double divisions!
    uint32_t slot_row[MAX_CELL_ROWS];
    uint32_t total_rows = 0;
    for (uint32_t ri = 0; ri < n_runs; ++ri) {
        uint32_t rdesc = runs[ri];
        uint32_t len = rdesc >> 24;
        uint32_t start = rdesc & 0x00FFFFFFu;
        __builtin_prefetch(rows_base + start, 0, 1);
        if (len > 3) __builtin_prefetch(rows_base + start + 3, 0, 1);
        for (uint32_t k = 0; k < len; ++k) slot_row[total_rows++] = start + k;
    }

    const double denom = (hemi == 0) ? (1.0 + q.center.z) : (1.0 - q.center.z);
    const double sq = q.center.x / denom;
    const double tq = q.center.y / denom;
    const double qs_exact = (sq + STEREO_BOUND) * STEREO_INV;
    const double qt_exact = (tq + STEREO_BOUND) * STEREO_INV;
    const int64_t qs_i64 = static_cast<int64_t>(std::floor(qs_exact));
    const int64_t qt_i64 = static_cast<int64_t>(std::floor(qt_exact));
    const uint32_t qs_mod = static_cast<uint32_t>(qs_i64) & 0xFFFFFFu;
    const uint32_t qt_mod = static_cast<uint32_t>(qt_i64) & 0xFFFFFFu;
    const float qs_frac = static_cast<float>(qs_exact - static_cast<double>(qs_i64));
    const float qt_frac = static_cast<float>(qt_exact - static_cast<double>(qt_i64));
    const float cq = static_cast<float>(4.0 / (1.0 + sq * sq + tq * tq));
    const float sq_f = static_cast<float>(sq);
    const float tq_f = static_cast<float>(tq);

#if NEON_SIMD
    static const uint8x16_t shuf24 = {0,1,2,255, 3,4,5,255, 6,7,8,255, 9,10,11,255};
    const int32x4_t vqs_mod = vdupq_n_s32(static_cast<int32_t>(qs_mod << 8));
    const int32x4_t vqt_mod = vdupq_n_s32(static_cast<int32_t>(qt_mod << 8));
    const float32x4_t vqs_f = vdupq_n_f32(qs_frac);
    const float32x4_t vqt_f = vdupq_n_f32(qt_frac);
    const float32x4_t vscale = vdupq_n_f32(STEREO_SCALE_F);
    const float32x4_t vsq = vdupq_n_f32(sq_f);
    const float32x4_t vtq = vdupq_n_f32(tq_f);
    const float32x4_t vcq = vdupq_n_f32(cq);
    const float32x4_t vone = vdupq_n_f32(1.0f);
    const uint32x4_t vmask_hi = vdupq_n_u32(0xFFFFFFC0u);
    static const uint32x4_t vlane_off = {0, 1, 2, 3};

    uint32x4_t row_keys[MAX_CELL_ROWS];
    const uint32x4_t vinf = vdupq_n_u32(0xFFFFFFFFu);

    for (uint32_t i = 0; i < total_rows; ++i) {
        const Row4& row = rows_base[slot_row[i]];
        uint32_t base_slot = i * 4u;

        // Unpack 24-bit modular coords into top 24 bits of int32 (shift left 8) so subtraction wraps cleanly at 24 bits!
        int32x4_t qs = vshlq_n_s32(vreinterpretq_s32_u8(vqtbl1q_u8(vld1q_u8(row.s_bytes), shuf24)), 8);
        int32x4_t qt = vshlq_n_s32(vreinterpretq_s32_u8(vqtbl1q_u8(vld1q_u8(row.t_bytes), shuf24)), 8);

        // Signed 24-bit modular difference via arithmetic right shift by 8
        float32x4_t ds = vmulq_f32(vaddq_f32(vcvtq_f32_s32(vshrq_n_s32(vsubq_s32(vqs_mod, qs), 8)), vqs_f), vscale);
        float32x4_t dt = vmulq_f32(vaddq_f32(vcvtq_f32_s32(vshrq_n_s32(vsubq_s32(vqt_mod, qt), 8)), vqt_f), vscale);

        // sp = sq - ds, tp = tq - dt (4 fewer instructions than reconstructing from qs!)
        float32x4_t sp = vsubq_f32(vsq, ds);
        float32x4_t tp = vsubq_f32(vtq, dt);

        float32x4_t num = vmulq_f32(vcq, vfmaq_f32(vmulq_f32(ds, ds), dt, dt));
        float32x4_t den = vfmaq_f32(vfmaq_f32(vone, sp, sp), tp, tp);
        float32x4_t rcp = vrecpeq_f32(den);
        rcp = vmulq_f32(vrecpsq_f32(den, rcp), rcp);
        float32x4_t vd2 = vmulq_f32(num, rcp);

        row_keys[i] = vorrq_u32(vandq_u32(vreinterpretq_u32_f32(vd2), vmask_hi),
                                vaddq_u32(vdupq_n_u32(base_slot), vlane_off));
    }
    for (uint32_t i = total_rows; i < MAX_CELL_ROWS; ++i) row_keys[i] = vinf;

    uint32x4_t a0 = row_keys[0], a1 = row_keys[1], a2 = row_keys[2], a3 = row_keys[3];
    sort16_u32(a0, a1, a2, a3);
    if (total_rows > 4) {
        uint32x4_t b0 = row_keys[4], b1 = row_keys[5], b2 = row_keys[6], b3 = row_keys[7];
        sort16_u32(b0, b1, b2, b3);
        if (total_rows > 8) {
            uint32x4_t c0 = row_keys[8], c1 = row_keys[9], c2 = row_keys[10], c3 = row_keys[11];
            sort16_u32(c0, c1, c2, c3);
            if (total_rows > 12) {
                uint32x4_t d0 = row_keys[12], d1 = row_keys[13], d2 = row_keys[14], d3 = row_keys[15];
                sort16_u32(d0, d1, d2, d3);
                merge_min16_u32(c0, c1, c2, c3, d0, d1, d2, d3);
            }
            merge_min16_u32(a0, a1, a2, a3, b0, b1, b2, b3);
            merge_min16_u32(a0, a1, a2, a3, c0, c1, c2, c3);
        } else {
            merge_min16_u32(a0, a1, a2, a3, b0, b1, b2, b3);
        }
    }

    constexpr float two_e = 2.0f * STEREO_ERR_R;
    constexpr float e2 = STEREO_ERR_R * STEREO_ERR_R;
    const float32x4_t v2e = vdupq_n_f32(two_e);
    const float32x4_t ve2 = vdupq_n_f32(e2 + 1e-30f);
    const float32x4_t vrel = vdupq_n_f32(6e-5f);
    const float32x4_t vzero = vdupq_n_f32(0.0f);

    float32x4_t vd0 = vreinterpretq_f32_u32(vandq_u32(a0, vmask_hi));
    float32x4_t vd1 = vreinterpretq_f32_u32(vandq_u32(a1, vmask_hi));
    float32x4_t vd2 = vreinterpretq_f32_u32(vandq_u32(a2, vmask_hi));

    float32x4_t err0 = vfmaq_f32(vfmaq_f32(ve2, vrel, vd0), v2e, vsqrtq_f32(vd0));
    float32x4_t err1 = vfmaq_f32(vfmaq_f32(ve2, vrel, vd1), v2e, vsqrtq_f32(vd1));
    float32x4_t err2 = vfmaq_f32(vfmaq_f32(ve2, vrel, vd2), v2e, vsqrtq_f32(vd2));

    float32x4_t lo0 = vmaxq_f32(vzero, vsubq_f32(vd0, err0));
    float32x4_t lo1 = vmaxq_f32(vzero, vsubq_f32(vd1, err1));
    float32x4_t lo2 = vmaxq_f32(vzero, vsubq_f32(vd2, err2));

    float32x4_t hi0 = vaddq_f32(vd0, err0);
    float32x4_t hi1 = vaddq_f32(vd1, err1);
    float32x4_t hi2 = vaddq_f32(vd2, err2);

    alignas(16) uint32_t top_keys[12];
    vst1q_u32(top_keys + 0, a0);
    vst1q_u32(top_keys + 4, a1);
    vst1q_u32(top_keys + 8, a2);

    if (std::isinf(q.radius2) && total_rows >= 3) {
        uint32x4_t bad0 = vcgeq_f32(hi0, vextq_f32(lo0, lo1, 1));
        uint32x4_t bad1 = vcgeq_f32(hi1, vextq_f32(lo1, lo2, 1));
        uint32x4_t bad2 = vcgeq_f32(hi2, vextq_f32(lo2, lo2, 1));
        static const uint32x4_t m_first2 = {0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u};
        uint32x4_t bad = vorrq_u32(vorrq_u32(bad0, bad1), vandq_u32(bad2, m_first2));
        if (vmaxvq_u32(bad) == 0 && vgetq_lane_f32(vd2, 2) > e2) {
            for (uint32_t i = 0; i < 10; ++i) {
                uint32_t slot = top_keys[i] & 0x3Fu;
                out[i] = rows_base[slot_row[slot >> 2]].id[slot & 3u];
            }
            return 10;
        }
    }

    alignas(16) float d_arr[12], lo[12], hi[12];
    vst1q_f32(d_arr + 0, vd0); vst1q_f32(d_arr + 4, vd1); vst1q_f32(d_arr + 8, vd2);
    vst1q_f32(lo + 0, lo0);    vst1q_f32(lo + 4, lo1);    vst1q_f32(lo + 8, lo2);
    vst1q_f32(hi + 0, hi0);    vst1q_f32(hi + 4, hi1);    vst1q_f32(hi + 8, hi2);
    uint32_t tcnt = std::min<uint32_t>(total_rows * 4u, 11u);
#else
    uint32_t top_keys[12];
    for (int i = 0; i < 12; ++i) top_keys[i] = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < total_rows; ++i) {
        const Row4& row = rows_base[slot_row[i]];
        uint32_t base_slot = i * 4u;
        for (uint32_t l = 0; l < 4u; ++l) {
            uint32_t qs = row.s_bytes[l*3] | (uint32_t(row.s_bytes[l*3+1]) << 8) | (uint32_t(row.s_bytes[l*3+2]) << 16);
            uint32_t qt = row.t_bytes[l*3] | (uint32_t(row.t_bytes[l*3+1]) << 8) | (uint32_t(row.t_bytes[l*3+2]) << 16);
            int32_t dsi = static_cast<int32_t>((qs_mod - qs) << 8) >> 8;
            int32_t dti = static_cast<int32_t>((qt_mod - qt) << 8) >> 8;
            float ds = (static_cast<float>(dsi) + qs_frac) * STEREO_SCALE_F;
            float dt = (static_cast<float>(dti) + qt_frac) * STEREO_SCALE_F;
            float sp = sq_f - ds;
            float tp = tq_f - dt;
            float d = cq * (ds * ds + dt * dt) / (1.0f + sp * sp + tp * tp);
            uint32_t bits;
            std::memcpy(&bits, &d, 4);
            uint32_t key = (bits & 0xFFFFFFC0u) | (base_slot + l);
            if (key < top_keys[11]) {
                int pos = 11;
                while (pos > 0 && key < top_keys[pos - 1]) { top_keys[pos] = top_keys[pos - 1]; --pos; }
                top_keys[pos] = key;
            }
        }
    }
    uint32_t tcnt = std::min<uint32_t>(total_rows * 4u, 11u);
    if (tcnt == 0) return 0;
    constexpr float two_e = 2.0f * STEREO_ERR_R;
    constexpr float e2 = STEREO_ERR_R * STEREO_ERR_R;
    alignas(16) float d_arr[12], lo[12], hi[12];
    for (uint32_t i = 0; i < tcnt; ++i) {
        uint32_t bits = top_keys[i] & 0xFFFFFFC0u;
        float d;
        std::memcpy(&d, &bits, 4);
        d_arr[i] = d;
        float err = two_e * std::sqrt(d) + e2 + 6e-5f * d + 1e-30f;
        lo[i] = (d > err) ? (d - err) : 0.0f;
        hi[i] = d + err;
    }
#endif

    uint32_t ret = std::min<uint32_t>(tcnt, 10u);
    bool need_refine = false;

    if (tcnt == 11) {
        if (hi[9] >= lo[10] || d_arr[10] <= e2) need_refine = true;
    }
    if (!need_refine && !std::isinf(q.radius2)) {
        uint32_t inside = 0;
        for (uint32_t i = 0; i < tcnt; ++i) {
            if (static_cast<double>(hi[i]) <= q.radius2) {
                ++inside;
            } else if (static_cast<double>(lo[i]) <= q.radius2) {
                need_refine = true;
                break;
            } else {
                if (d_arr[i] <= e2) need_refine = true;
                break;
            }
        }
        if (!need_refine) ret = std::min<uint32_t>(inside, 10u);
    }
    if (!need_refine) {
        for (uint32_t i = 0; i + 1 < ret; ++i) {
            if (hi[i] >= lo[i + 1]) { need_refine = true; break; }
        }
    }

    if (!need_refine) {
        for (uint32_t i = 0; i < ret; ++i) {
            uint32_t slot = top_keys[i] & 0x3Fu;
            out[i] = rows_base[slot_row[slot >> 2]].id[slot & 3u];
        }
        return ret;
    }

    const uint32_t* cold = at.cold_orig[hemi].data();
    ExactHit best[10];
    int ecnt = 0;
    double etau = q.radius2;

    if (tcnt < 11 || (hi[9] < lo[10] && d_arr[10] > e2)) {
        uint32_t lim = std::min<uint32_t>(tcnt, 10u);
        for (uint32_t i = 0; i < lim; ++i) {
            uint32_t slot = top_keys[i] & 0x3Fu;
            uint32_t orig = cold[slot_row[slot >> 2] * 4u + (slot & 3u)];
            const Point& p = orig_pts[orig];
            double d2 = dist2(q.center, p);
            if (d2 > etau) continue;
            int pos = ecnt++;
            while (pos > 0 && (d2 < best[pos - 1].d2 || (d2 == best[pos - 1].d2 && p.id < best[pos - 1].id))) {
                best[pos] = best[pos - 1];
                --pos;
            }
            best[pos] = {d2, p.id};
        }
    } else {
        const uint32_t total_pts = total_rows * 4u;
        for (uint32_t i = 0; i < total_pts; ++i) {
            uint32_t orig = cold[slot_row[i >> 2] * 4u + (i & 3u)];
            const Point& p = orig_pts[orig];
            double d2 = dist2(q.center, p);
            if (d2 > etau) continue;
            if (ecnt < 10) {
                int pos = ecnt++;
                while (pos > 0 && (d2 < best[pos - 1].d2 || (d2 == best[pos - 1].d2 && p.id < best[pos - 1].id))) {
                    best[pos] = best[pos - 1];
                    --pos;
                }
                best[pos] = {d2, p.id};
                if (ecnt == 10 && best[9].d2 < etau) etau = best[9].d2;
            } else if (d2 < best[9].d2 || (d2 == best[9].d2 && p.id < best[9].id)) {
                int pos = 9;
                while (pos > 0 && (d2 < best[pos - 1].d2 || (d2 == best[pos - 1].d2 && p.id < best[pos - 1].id))) {
                    best[pos] = best[pos - 1];
                    --pos;
                }
                best[pos] = {d2, p.id};
                if (best[9].d2 < etau) etau = best[9].d2;
            }
        }
    }
    for (int i = 0; i < ecnt; ++i) out[i] = best[i].id;
    return static_cast<size_t>(ecnt);
}

// ============================================================================
// Direct Single-Leaf Evaluator (for SmallTermPool: rare terms df <= 64!)
// ============================================================================

static size_t eval_small_term(const SmallTermPool& pool, uint32_t leaf_id,
                              const Point* orig_pts, const g4::Query& q, uint32_t out[10]) {
    const LeafMeta& lf = pool.leaves[leaf_id];
    const float ox = static_cast<float>(q.center.x - lf.ox);
    const float oy = static_cast<float>(q.center.y - lf.oy);
    const float oz = static_cast<float>(q.center.z - lf.oz);
    const float e = lf.err_r;
    double tau_lim = q.radius2;
    float cutoff = fast_leaf_cutoff(tau_lim, e);

    Cand top[10];
    int count = 0;
    Cand extra[64];
    int extra_cnt = 0;

    auto consider = [&](float d2_hat, uint32_t id, uint32_t slot) {
        float d_hat = std::sqrt(d2_hat);
        float err = (2.0f * e) * d_hat + e * e + 1e-5f * d2_hat + 1e-30f;
        float d2_lo = (d2_hat > err) ? (d2_hat - err) : 0.0f;
        if (static_cast<double>(d2_lo) > tau_lim) return;
        float d2_hi = d2_hat + err;

        if (count < 10) {
            int pos = count++;
            while (pos > 0 && d2_hi < top[pos - 1].d2_hi) { top[pos] = top[pos - 1]; --pos; }
            top[pos] = {d2_lo, d2_hi, id, slot};
            if (count == 10 && static_cast<double>(top[9].d2_hi) < tau_lim) {
                tau_lim = static_cast<double>(top[9].d2_hi);
                cutoff = fast_leaf_cutoff(tau_lim, e);
            }
        } else if (d2_hi < top[9].d2_hi) {
            Cand ev = top[9];
            int pos = 9;
            while (pos > 0 && d2_hi < top[pos - 1].d2_hi) { top[pos] = top[pos - 1]; --pos; }
            top[pos] = {d2_lo, d2_hi, id, slot};
            if (static_cast<double>(top[9].d2_hi) < tau_lim) {
                tau_lim = static_cast<double>(top[9].d2_hi);
                cutoff = fast_leaf_cutoff(tau_lim, e);
            }
            if (static_cast<double>(ev.d2_lo) <= tau_lim && extra_cnt < 64) extra[extra_cnt++] = ev;
        } else if (extra_cnt < 64) {
            extra[extra_cnt++] = {d2_lo, d2_hi, id, slot};
        }
    };

    const uint32_t nblocks = (lf.count + 3u) >> 2;
    const HotBlock4* blk = pool.blocks.data() + lf.block_off;

#if NEON_SIMD
    float32x4_t vox = vdupq_n_f32(ox), voy = vdupq_n_f32(oy), voz = vdupq_n_f32(oz);
    float32x4_t vsx = vdupq_n_f32(lf.sx), vsy = vdupq_n_f32(lf.sy), vsz = vdupq_n_f32(lf.sz);
    float32x4_t vcut = vdupq_n_f32(cutoff);

    for (uint32_t b = 0; b < nblocks; ++b) {
        const HotBlock4& hb = blk[b];
        float32x4_t fx = vcvtq_f32_u32(vmovl_u16(vld1_u16(hb.qx)));
        float32x4_t fy = vcvtq_f32_u32(vmovl_u16(vld1_u16(hb.qy)));
        float32x4_t fz = vcvtq_f32_u32(vmovl_u16(vld1_u16(hb.qz)));
        float32x4_t dx = vmlsq_f32(vox, fx, vsx);
        float32x4_t dy = vmlsq_f32(voy, fy, vsy);
        float32x4_t dz = vmlsq_f32(voz, fz, vsz);
        float32x4_t vd2 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
        if (vmaxvq_u32(vcleq_f32(vd2, vcut)) != 0) {
            float d2s[4];
            vst1q_f32(d2s, vd2);
            uint32_t lim = std::min<uint32_t>(4u, lf.count - b * 4u);
            uint32_t slot_base = (lf.block_off + b) * 4u;
            for (uint32_t l = 0; l < lim; ++l) {
                if (d2s[l] <= cutoff) {
                    consider(d2s[l], hb.id[l], slot_base + l);
                    vcut = vdupq_n_f32(cutoff);
                }
            }
        }
    }
#else
    for (uint32_t b = 0; b < nblocks; ++b) {
        const HotBlock4& hb = blk[b];
        uint32_t lim = std::min<uint32_t>(4u, lf.count - b * 4u);
        uint32_t slot_base = (lf.block_off + b) * 4u;
        for (uint32_t l = 0; l < lim; ++l) {
            float dx = ox - static_cast<float>(hb.qx[l]) * lf.sx;
            float dy = oy - static_cast<float>(hb.qy[l]) * lf.sy;
            float dz = oz - static_cast<float>(hb.qz[l]) * lf.sz;
            float d2 = (dx * dx + dy * dy) + dz * dz;
            if (d2 <= cutoff) consider(d2, hb.id[l], slot_base + l);
        }
    }
#endif

    if (count == 0) return 0;

    bool need_refine = (!std::isinf(q.radius2) && static_cast<double>(top[count - 1].d2_hi) > q.radius2);
    if (!need_refine) {
        for (int i = 0; i + 1 < count; ++i) {
            if (top[i].d2_hi >= top[i + 1].d2_lo) { need_refine = true; break; }
        }
    }
    if (!need_refine) {
        for (int i = 0; i < extra_cnt; ++i) {
            if (static_cast<double>(extra[i].d2_lo) <= tau_lim) { need_refine = true; break; }
        }
    }
    if (!need_refine) {
        for (int i = 0; i < count; ++i) out[i] = top[i].id;
        return static_cast<size_t>(count);
    }

    ExactHit hits[74];
    int nhits = 0;
    for (int i = 0; i < count; ++i) {
        const Point& p = orig_pts[pool.cold_orig[top[i].slot]];
        double d2 = dist2(q.center, p);
        if (d2 <= q.radius2) hits[nhits++] = {d2, p.id};
    }
    for (int i = 0; i < extra_cnt; ++i) {
        if (static_cast<double>(extra[i].d2_lo) > tau_lim) continue;
        const Point& p = orig_pts[pool.cold_orig[extra[i].slot]];
        double d2 = dist2(q.center, p);
        if (d2 <= q.radius2) hits[nhits++] = {d2, p.id};
    }
    int ret = std::min(nhits, 10);
    std::partial_sort(hits, hits + ret, hits + nhits, [](const ExactHit& a, const ExactHit& b) {
        return a.d2 < b.d2 || (a.d2 == b.d2 && a.id < b.id);
    });
    for (int i = 0; i < ret; ++i) out[i] = hits[i].id;
    return static_cast<size_t>(ret);
}

// ============================================================================
// BVH4 Search (for Medium/Local Terms & Rare Uncertified Atlas Fallback)
// ============================================================================

static size_t search_subindex_bvh(const SubIndex& idx, const Point* orig_pts,
                                  const g4::Query& q, uint32_t out[10]) {
    if (idx.root == EMPTY_CHILD) return 0;
    if (idx.blocks.empty()) {
        // Atlas-backed SubIndex dropped HotBlock4s -> exact double BVH4 fallback
        return search_subindex_exact(idx, orig_pts, q, out);
    }

    Cand top[10];
    int count = 0;
    Cand extra[64];
    int extra_cnt = 0;
    bool need_exact_bvh = false;

    double tau_lim = q.radius2;
    float box_prune = tau_to_box_prune(tau_lim);

    float qx_lo = f32_down(q.center.x), qx_hi = f32_up(q.center.x);
    float qy_lo = f32_down(q.center.y), qy_hi = f32_up(q.center.y);
    float qz_lo = f32_down(q.center.z), qz_hi = f32_up(q.center.z);

#if NEON_SIMD
    float32x4_t vqx_lo = vdupq_n_f32(qx_lo), vqx_hi = vdupq_n_f32(qx_hi);
    float32x4_t vqy_lo = vdupq_n_f32(qy_lo), vqy_hi = vdupq_n_f32(qy_hi);
    float32x4_t vqz_lo = vdupq_n_f32(qz_lo), vqz_hi = vdupq_n_f32(qz_hi);
    float32x4_t vzero = vdupq_n_f32(0.0f);
#endif

    auto consider_point = [&](float d2_hat, float e, uint32_t id, uint32_t slot) {
        float d_hat = std::sqrt(d2_hat);
        float err = (2.0f * e) * d_hat + e * e + 1e-5f * d2_hat + 1e-30f;
        float d2_lo = (d2_hat > err) ? (d2_hat - err) : 0.0f;
        if (static_cast<double>(d2_lo) > tau_lim) return;
        float d2_hi = d2_hat + err;

        if (count < 10) {
            int pos = count++;
            while (pos > 0 && d2_hi < top[pos - 1].d2_hi) { top[pos] = top[pos - 1]; --pos; }
            top[pos] = {d2_lo, d2_hi, id, slot};
            if (count == 10 && static_cast<double>(top[9].d2_hi) < tau_lim) {
                tau_lim = static_cast<double>(top[9].d2_hi);
                box_prune = tau_to_box_prune(tau_lim);
            }
        } else if (d2_hi < top[9].d2_hi) {
            Cand ev = top[9];
            int pos = 9;
            while (pos > 0 && d2_hi < top[pos - 1].d2_hi) { top[pos] = top[pos - 1]; --pos; }
            top[pos] = {d2_lo, d2_hi, id, slot};
            if (static_cast<double>(top[9].d2_hi) < tau_lim) {
                tau_lim = static_cast<double>(top[9].d2_hi);
                box_prune = tau_to_box_prune(tau_lim);
            }
            if (static_cast<double>(ev.d2_lo) <= tau_lim) {
                if (extra_cnt < 64) extra[extra_cnt++] = ev;
                else need_exact_bvh = true;
            }
        } else {
            if (extra_cnt < 64) extra[extra_cnt++] = {d2_lo, d2_hi, id, slot};
            else need_exact_bvh = true;
        }
    };

    struct StackItem { uint32_t node; float d2; };
    StackItem stack[256];
    int sp = 0;
    uint32_t cur = idx.root;

    for (;;) {
        if (cur & LEAF_FLAG) {
            const LeafMeta& lf = idx.leaves[cur & LEAF_MASK];
            const float ox = static_cast<float>(q.center.x - lf.ox);
            const float oy = static_cast<float>(q.center.y - lf.oy);
            const float oz = static_cast<float>(q.center.z - lf.oz);
            const float e = lf.err_r;
            float cutoff = fast_leaf_cutoff(tau_lim, e);

            const uint32_t nblocks = (lf.count + 3u) >> 2;
            const HotBlock4* blk = idx.blocks.data() + lf.block_off;

#if NEON_SIMD
            float32x4_t vox = vdupq_n_f32(ox), voy = vdupq_n_f32(oy), voz = vdupq_n_f32(oz);
            float32x4_t vsx = vdupq_n_f32(lf.sx), vsy = vdupq_n_f32(lf.sy), vsz = vdupq_n_f32(lf.sz);
            float32x4_t vcut = vdupq_n_f32(cutoff);

            for (uint32_t b = 0; b < nblocks; ++b) {
                const HotBlock4& hb = blk[b];
                float32x4_t fx = vcvtq_f32_u32(vmovl_u16(vld1_u16(hb.qx)));
                float32x4_t fy = vcvtq_f32_u32(vmovl_u16(vld1_u16(hb.qy)));
                float32x4_t fz = vcvtq_f32_u32(vmovl_u16(vld1_u16(hb.qz)));
                float32x4_t dx = vmlsq_f32(vox, fx, vsx);
                float32x4_t dy = vmlsq_f32(voy, fy, vsy);
                float32x4_t dz = vmlsq_f32(voz, fz, vsz);
                float32x4_t vd2 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
                if (vmaxvq_u32(vcleq_f32(vd2, vcut)) != 0) {
                    float d2s[4];
                    vst1q_f32(d2s, vd2);
                    uint32_t lim = std::min<uint32_t>(4u, lf.count - b * 4u);
                    uint32_t slot_base = (lf.block_off + b) * 4u;
                    for (uint32_t l = 0; l < lim; ++l) {
                        if (d2s[l] <= cutoff) {
                            consider_point(d2s[l], e, hb.id[l], slot_base + l);
                            if (need_exact_bvh) return search_subindex_exact(idx, orig_pts, q, out);
                            cutoff = fast_leaf_cutoff(tau_lim, e);
                            vcut = vdupq_n_f32(cutoff);
                        }
                    }
                }
            }
#else
            for (uint32_t b = 0; b < nblocks; ++b) {
                const HotBlock4& hb = blk[b];
                uint32_t lim = std::min<uint32_t>(4u, lf.count - b * 4u);
                uint32_t slot_base = (lf.block_off + b) * 4u;
                for (uint32_t l = 0; l < lim; ++l) {
                    float dx = ox - static_cast<float>(hb.qx[l]) * lf.sx;
                    float dy = oy - static_cast<float>(hb.qy[l]) * lf.sy;
                    float dz = oz - static_cast<float>(hb.qz[l]) * lf.sz;
                    float d2 = (dx * dx + dy * dy) + dz * dz;
                    if (d2 <= cutoff) {
                        consider_point(d2, e, hb.id[l], slot_base + l);
                        if (need_exact_bvh) return search_subindex_exact(idx, orig_pts, q, out);
                        cutoff = fast_leaf_cutoff(tau_lim, e);
                    }
                }
            }
#endif
        } else {
            const BVH4Node& nd = idx.nodes[cur];
            float d2s[4];
#if NEON_SIMD
            float32x4_t dx = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(nd.minx), vqx_hi),
                                                 vsubq_f32(vqx_lo, vld1q_f32(nd.maxx))), vzero);
            float32x4_t dy = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(nd.miny), vqy_hi),
                                                 vsubq_f32(vqy_lo, vld1q_f32(nd.maxy))), vzero);
            float32x4_t dz = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(nd.minz), vqz_hi),
                                                 vsubq_f32(vqz_lo, vld1q_f32(nd.maxz))), vzero);
            float32x4_t vd2 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
            vst1q_f32(d2s, vd2);
#else
            for (int c = 0; c < 4; ++c) {
                float dx = std::max(0.0f, std::max(nd.minx[c] - qx_hi, qx_lo - nd.maxx[c]));
                float dy = std::max(0.0f, std::max(nd.miny[c] - qy_hi, qy_lo - nd.maxy[c]));
                float dz = std::max(0.0f, std::max(nd.minz[c] - qz_hi, qz_lo - nd.maxz[c]));
                d2s[c] = (dx * dx + dy * dy) + dz * dz;
            }
#endif
            StackItem kids[4];
            int nk = 0;
            for (int c = 0; c < 4; ++c) {
                if (nd.child[c] != EMPTY_CHILD && d2s[c] <= box_prune) kids[nk++] = {nd.child[c], d2s[c]};
            }
            if (nk > 0) {
                for (int i = 1; i < nk; ++i) {
                    StackItem key = kids[i];
                    int j = i - 1;
                    while (j >= 0 && kids[j].d2 > key.d2) { kids[j + 1] = kids[j]; --j; }
                    kids[j + 1] = key;
                }
                for (int i = nk - 1; i >= 1; --i) stack[sp++] = kids[i];
                cur = kids[0].node;
                continue;
            }
        }

        bool found = false;
        while (sp > 0) {
            StackItem it = stack[--sp];
            if (it.d2 <= box_prune) { cur = it.node; found = true; break; }
        }
        if (!found) break;
    }

    if (count == 0) return 0;

    bool need_refine = (!std::isinf(q.radius2) && static_cast<double>(top[count - 1].d2_hi) > q.radius2);
    if (!need_refine) {
        for (int i = 0; i + 1 < count; ++i) {
            if (top[i].d2_hi >= top[i + 1].d2_lo) { need_refine = true; break; }
        }
    }
    if (!need_refine && extra_cnt > 0) {
        for (int i = 0; i < extra_cnt; ++i) {
            if (static_cast<double>(extra[i].d2_lo) <= tau_lim) { need_refine = true; break; }
        }
    }
    if (!need_refine) {
        for (int i = 0; i < count; ++i) out[i] = top[i].id;
        return static_cast<size_t>(count);
    }

    ExactHit hits[74];
    int nhits = 0;
    for (int i = 0; i < count; ++i) {
        const Point& p = orig_pts[idx.cold_orig_idx[top[i].slot]];
        double d2 = dist2(q.center, p);
        if (d2 <= q.radius2) hits[nhits++] = {d2, p.id};
    }
    for (int i = 0; i < extra_cnt; ++i) {
        if (static_cast<double>(extra[i].d2_lo) > tau_lim) continue;
        const Point& p = orig_pts[idx.cold_orig_idx[extra[i].slot]];
        double d2 = dist2(q.center, p);
        if (d2 <= q.radius2) hits[nhits++] = {d2, p.id};
    }

    int ret = std::min(nhits, 10);
    std::partial_sort(hits, hits + ret, hits + nhits, [](const ExactHit& a, const ExactHit& b) {
        return a.d2 < b.d2 || (a.d2 == b.d2 && a.id < b.id);
    });
    for (int i = 0; i < ret; ++i) out[i] = hits[i].id;
    return static_cast<size_t>(ret);
}

static inline size_t search_subindex(const SubIndex& idx, const Point* orig_pts,
                                     const g4::Query& q, uint32_t out[10]) {
    if (!idx.atlas.empty()) {
        double n2 = (q.center.x * q.center.x + q.center.y * q.center.y) + q.center.z * q.center.z;
        if (std::fabs(n2 - 1.0) < 1e-9) {
            uint32_t face, iu, iv;
            project_cube(q.center, face, iu, iv);
            const Atlas& at = idx.atlas;
            uint32_t gx = iu >> at.grid_shift;
            uint32_t gy = iv >> at.grid_shift;
            uint32_t cur = at.roots[(face * at.grid_n + gy) * at.grid_n + gx];
            const uint32_t* nodes = at.nodes.data();
            while ((cur & ATLAS_LEAF_FLAG) == 0) {
                uint32_t axis = (cur >> 30) & 1u;
                uint32_t shift = (cur >> 25) & 31u;
                uint32_t base = cur & 0x01FFFFFFu;
                uint32_t bit = ((axis ? iv : iu) >> shift) & 1u;
                cur = nodes[base + bit];
            }
            if (cur != ATLAS_FALLBACK_CELL) {
                return eval_atlas_runs(at, cur & 0x7FFFFFFFu, orig_pts, q, out);
            }
        }
    }
    return search_subindex_bvh(idx, orig_pts, q, out);
}

// ============================================================================
// Filter-Aware Routing Engine
// ============================================================================

// TermRoute encoded in TermSlot::route:
//   bits 30..31 = kind:
//     0 = alias main_idx (df == n)
//     1 = SmallTermPool leaf (df <= SMALL_TERM_MAX)
//     2 = SubIndex in term_subindexes (df > SMALL_TERM_MAX)
static constexpr uint32_t ROUTE_MAIN  = 0u << 30;
static constexpr uint32_t ROUTE_SMALL = 1u << 30;
static constexpr uint32_t ROUTE_SUB   = 2u << 30;
static constexpr uint32_t ROUTE_MASK  = 0x3FFFFFFFu;

struct TermSlot {
    uint64_t hash;
    const char* ptr;
    uint32_t len;
    uint32_t route;
};

struct Engine {
    const Point* orig_pts = nullptr;
    size_t n_pts = 0;

    SubIndex main_idx;
    SmallTermPool small_pool;
    std::vector<SubIndex> term_subindexes;

    std::vector<TermSlot> term_table;
    uint32_t term_mask = 0;

    bool find_term_route(std::string_view term, uint32_t& out_route) const {
        if (term_table.empty()) return false;
        uint64_t h = hash_token(term);
        uint32_t pos = static_cast<uint32_t>(h) & term_mask;
        const char* data = term.data();
        uint32_t len = static_cast<uint32_t>(term.size());
        for (;;) {
            const TermSlot& s = term_table[pos];
            if (s.hash == 0) return false;
            if (s.hash == h && s.len == len && (len == 0 || std::memcmp(s.ptr, data, len) == 0)) {
                out_route = s.route;
                return true;
            }
            pos = (pos + 1u) & term_mask;
        }
    }

    size_t total_extra_bytes() const {
        size_t b = sizeof(Engine)
                 + main_idx.extra_bytes()
                 + small_pool.extra_bytes()
                 + term_table.capacity() * sizeof(TermSlot)
                 + term_subindexes.capacity() * sizeof(SubIndex);
        for (const auto& ti : term_subindexes) b += ti.extra_bytes();
        return b;
    }
};

static uint32_t pick_grid_n(size_t n) {
    if (n < 4096) return 8;
    if (n < 32768) return 16;
    if (n < 262144) return 64;
    return 128;
}

static Engine* build_engine(const Point* pts, const g4::Tags* tags, size_t n) {
    Engine* eng = new Engine();
    eng->orig_pts = pts;
    eng->n_pts = n;

    // 1. Build Main BVH4 + Shared-Row Certified Atlas
    std::vector<uint32_t> order(n);
    for (size_t i = 0; i < n; ++i) order[i] = static_cast<uint32_t>(i);
    bool build_main_atlas = (n >= 64);
    build_subindex(eng->main_idx, pts, order.data(), static_cast<uint32_t>(n),
                   MAIN_LEAF_SIZE, !build_main_atlas);
    if (build_main_atlas) {
        uint32_t gn = pick_grid_n(n);
        uint32_t max_nodes = static_cast<uint32_t>(std::min<size_t>(n * 2, 1200000));
        build_atlas(eng->main_idx, pts, n, gn, max_nodes);
    }
    eng->main_idx.shrink();

    // 2. Discover unique terms and build posting lists (deduplicated per point)
    uint32_t cap = 1024;
    std::vector<TermSlot> table(cap, TermSlot{0, nullptr, 0, 0});
    uint32_t mask = cap - 1;
    uint32_t n_terms = 0;

    std::vector<uint32_t> term_counts;
    term_counts.reserve(4096);

    struct PostingPair { uint32_t term_id; uint32_t pt_idx; };
    std::vector<PostingPair> pairs;
    pairs.reserve(n * 3);

    auto get_or_insert = [&](std::string_view tok) -> uint32_t {
        if ((n_terms + 1u) * 2u >= cap) {
            uint32_t new_cap = cap * 2u;
            uint32_t new_mask = new_cap - 1u;
            std::vector<TermSlot> new_table(new_cap, TermSlot{0, nullptr, 0, 0});
            for (const auto& s : table) {
                if (s.hash != 0) {
                    uint32_t p = static_cast<uint32_t>(s.hash) & new_mask;
                    while (new_table[p].hash != 0) p = (p + 1u) & new_mask;
                    new_table[p] = s;
                }
            }
            table.swap(new_table);
            cap = new_cap;
            mask = new_mask;
        }
        uint64_t h = hash_token(tok);
        uint32_t pos = static_cast<uint32_t>(h) & mask;
        const char* data = tok.data();
        uint32_t len = static_cast<uint32_t>(tok.size());
        for (;;) {
            TermSlot& s = table[pos];
            if (s.hash == 0) {
                uint32_t id = n_terms++;
                s = TermSlot{h, data, len, id};
                term_counts.push_back(0);
                return id;
            }
            if (s.hash == h && s.len == len && (len == 0 || std::memcmp(s.ptr, data, len) == 0)) {
                return s.route;
            }
            pos = (pos + 1u) & mask;
        }
    };

    for (size_t i = 0; i < n; ++i) {
        const auto& w = tags[i].words;
        uint32_t tids[3];
        int nt = 0;
        for (int j = 0; j < 3; ++j) {
            bool dup = false;
            for (int k = 0; k < j; ++k) {
                if (w[j] == w[k]) { dup = true; break; }
            }
            if (dup) continue;
            tids[nt++] = get_or_insert(w[j]);
        }
        for (int j = 0; j < nt; ++j) {
            ++term_counts[tids[j]];
            pairs.push_back({tids[j], static_cast<uint32_t>(i)});
        }
    }

    // 3. Bucket postings by term_id in O(P)
    std::vector<uint32_t> offsets(n_terms + 1, 0);
    for (uint32_t t = 0; t < n_terms; ++t) offsets[t + 1] = offsets[t] + term_counts[t];
    std::vector<uint32_t> postings(offsets[n_terms]);
    std::vector<uint32_t> cursor = offsets;
    for (const auto& pr : pairs) postings[cursor[pr.term_id]++] = pr.pt_idx;
    { std::vector<PostingPair>().swap(pairs); }

    // 4. Filter-aware routing assignment:
    //    - df == n              -> ROUTE_MAIN (0 extra bytes!)
    //    - df <= SMALL_TERM_MAX -> ROUTE_SMALL (flat SmallTermPool, zero SubIndex overhead!)
    //    - df > SMALL_TERM_MAX  -> ROUTE_SUB (per-term BVH4, + Atlas if df >= 10% of n and >= 4096)
    std::vector<uint32_t> term_routes(n_terms, 0);
    uint32_t n_sub = 0;
    for (uint32_t t = 0; t < n_terms; ++t) {
        if (term_counts[t] < n && term_counts[t] > SMALL_TERM_MAX) ++n_sub;
    }
    eng->term_subindexes.resize(n_sub);
    uint32_t sub_cur = 0;

    for (uint32_t t = 0; t < n_terms; ++t) {
        uint32_t cnt = term_counts[t];
        uint32_t* plist = postings.data() + offsets[t];
        if (cnt == n) {
            term_routes[t] = ROUTE_MAIN;
        } else if (cnt <= SMALL_TERM_MAX) {
            BBox box = compute_box(pts, plist, 0, cnt);
            uint32_t lid = pack_quantized_leaf(eng->small_pool.leaves, eng->small_pool.blocks,
                                               eng->small_pool.cold_orig, pts, plist, cnt, box, true);
            term_routes[t] = ROUTE_SMALL | lid;
        } else {
            uint32_t sid = sub_cur++;
            bool want_atlas = (cnt >= 4096 && cnt * 10 >= n);
            build_subindex(eng->term_subindexes[sid], pts, plist, cnt, TERM_LEAF_SIZE, !want_atlas);
            if (want_atlas) {
                uint32_t gn = pick_grid_n(cnt);
                uint32_t max_nodes = static_cast<uint32_t>(std::min<size_t>(cnt, 300000));
                build_atlas(eng->term_subindexes[sid], pts, n, gn, max_nodes);
            }
            eng->term_subindexes[sid].shrink();
            term_routes[t] = ROUTE_SUB | sid;
        }
    }
    eng->small_pool.shrink();

    // Patch final routes into term_table
    for (auto& s : table) {
        if (s.hash != 0) s.route = term_routes[s.route];
    }
    eng->term_table = std::move(table);
    eng->term_table.shrink_to_fit();
    eng->term_mask = mask;

    return eng;
}

} // namespace g4_neon

namespace g4 {

void* create(const Point* pts, const Tags* tags, size_t n) {
    return g4_neon::build_engine(pts, tags, n);
}

size_t search(void* handle, const Query& q, uint32_t out[10]) {
    if (q.radius2 < 0.0 || std::isnan(q.radius2)) return 0;
    const auto* eng = static_cast<const g4_neon::Engine*>(handle);
    if (q.term.empty()) {
        return g4_neon::search_subindex(eng->main_idx, eng->orig_pts, q, out);
    }
    uint32_t route = 0;
    if (!eng->find_term_route(q.term, route)) return 0;
    uint32_t kind = route & ~g4_neon::ROUTE_MASK;
    uint32_t idx = route & g4_neon::ROUTE_MASK;
    if (kind == g4_neon::ROUTE_SMALL) {
        return g4_neon::eval_small_term(eng->small_pool, idx, eng->orig_pts, q, out);
    }
    if (kind == g4_neon::ROUTE_SUB) {
        return g4_neon::search_subindex(eng->term_subindexes[idx], eng->orig_pts, q, out);
    }
    return g4_neon::search_subindex(eng->main_idx, eng->orig_pts, q, out);
}

size_t bytes(void* handle) {
    const auto* eng = static_cast<const g4_neon::Engine*>(handle);
    return eng->total_extra_bytes();
}

void release(void* handle) {
    delete static_cast<g4_neon::Engine*>(handle);
}

} // namespace g4
