#pragma once

#include "geom.hpp"

#include <algorithm>
#include <cerrno>
#include <climits>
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

#if defined(__ARM_NEON) && !defined(REGION_NEON_SCALAR)
#include <arm_neon.h>
#define REGION_NEON_USE_SIMD 1
#else
#define REGION_NEON_USE_SIMD 0
#endif

namespace region_neon {

static constexpr char INDEX_MAGIC[8] = {'G', 'T', 'R', '3', 'N', 'E', 'O', 'N'};
static constexpr uint32_t INDEX_VERSION = 1;
static constexpr uint32_t LEAF_FLAG = 0x80000000u;
static constexpr uint32_t EMPTY_ROOT = 0xFFFFFFFFu;
static constexpr uint32_t LEAF_CAP = 16;
static constexpr uint32_t CHUNK_SEGS = 16;

// Geometry reference packed into uint64_t:
//   0 => exact by 4D AABB (Point P or Box V)
//   non-zero:
//     bits 62..63: kind (1 = L, 2 = G, 3 = T)
//     bit  61:     is_chunked (1 if object split into multiple primitives)
//     bits 40..60: count (up to 2,097,151 vertices/samples)
//     bits 0..39:  word_offset into int32_t geom_pool
static constexpr uint32_t KIND_L = 1;
static constexpr uint32_t KIND_G = 2;
static constexpr uint32_t KIND_T = 3;

inline uint64_t pack_geom_ref(uint32_t kind, bool chunked, uint32_t count, uint64_t word_offset) noexcept {
    return (static_cast<uint64_t>(kind & 3u) << 62) |
           (static_cast<uint64_t>(chunked ? 1u : 0u) << 61) |
           (static_cast<uint64_t>(count & 0x1FFFFFu) << 40) |
           (word_offset & 0xFFFFFFFFFFULL);
}

inline uint32_t geom_kind(uint64_t g) noexcept { return static_cast<uint32_t>((g >> 62) & 3u); }
inline bool geom_is_chunked(uint64_t g) noexcept { return ((g >> 61) & 1u) != 0; }
inline uint32_t geom_count(uint64_t g) noexcept { return static_cast<uint32_t>((g >> 40) & 0x1FFFFFu); }
inline uint64_t geom_offset(uint64_t g) noexcept { return g & 0xFFFFFFFFFFULL; }

struct alignas(64) IndexHeader {
    char magic[8];
    uint32_t version;
    uint32_t flags;
    uint32_t num_objects;
    uint32_t num_prims;
    uint32_t num_nodes;
    uint32_t num_leaves;
    uint32_t root_ref;
    uint32_t has_chunked;
    uint64_t nodes_offset;
    uint64_t leaves_offset;
    uint64_t geom_offset;
    uint64_t geom_words;
    uint64_t file_size;
    uint8_t reserved[48];
};
static_assert(sizeof(IndexHeader) == 128, "IndexHeader must be 128 bytes");

// 8-way 4D bounding box node (288 bytes, 32-byte aligned).
// First 128 bytes hold X/Y bounds (1 M4 cache line); next 128 bytes hold Z/T bounds.
struct alignas(32) Node8 {
    int32_t xlo[8];
    int32_t xhi[8];
    int32_t ylo[8];
    int32_t yhi[8];
    int32_t zlo[8];
    int32_t zhi[8];
    int32_t tlo[8];
    int32_t thi[8];
    uint32_t child[8];
};
static_assert(sizeof(Node8) == 288, "Node8 must be 288 bytes");

// 16-entry SoA leaf block (704 bytes, 64-byte aligned).
// Empty lanes have xlo = INT32_MAX, xhi = INT32_MIN so SIMD never matches them.
struct alignas(64) LeafBlock16 {
    int32_t xlo[16];
    int32_t xhi[16];
    int32_t ylo[16];
    int32_t yhi[16];
    int32_t zlo[16];
    int32_t zhi[16];
    int32_t tlo[16];
    int32_t thi[16];
    uint32_t id[16];
    uint64_t geom[16];
};
static_assert(sizeof(LeafBlock16) == 704, "LeafBlock16 must be 704 bytes");

struct BBox4 {
    int32_t lo[4];
    int32_t hi[4];

    static BBox4 empty() noexcept {
        return {{INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX},
                {INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN}};
    }

    void expand(const BBox4& o) noexcept {
        for (int a = 0; a < 4; ++a) {
            if (o.lo[a] < lo[a]) lo[a] = o.lo[a];
            if (o.hi[a] > hi[a]) hi[a] = o.hi[a];
        }
    }

    double sah_cost_rel(const double inv_span[4]) const noexcept {
        if (lo[0] > hi[0]) return 0.0;
        constexpr double EPS = 0.02;
        double c = 1.0;
        for (int a = 0; a < 4; ++a) {
            if (inv_span[a] > 0.0) {
                c *= static_cast<double>(hi[a] - lo[a]) * inv_span[a] + EPS;
            }
        }
        return c;
    }
};

struct Prim {
    BBox4 box;
    int32_t cen[4];
    uint32_t id;
    uint64_t geom;
};

struct Builder {
    std::vector<Prim> prims;
    std::vector<int32_t> geom_pool;
    uint32_t num_objects = 0;
    bool has_chunked = false;

    void add_point(uint32_t id, int32_t x, int32_t y) {
        ++num_objects;
        Prim p;
        p.box = {{x, y, 0, NEG_INF_TIME}, {x, y, 0, INF_TIME}};
        p.cen[0] = x;
        p.cen[1] = y;
        p.cen[2] = 0;
        p.cen[3] = 0;
        p.id = id;
        p.geom = 0;
        prims.push_back(p);
    }

    void add_box(uint32_t id, int32_t xlo, int32_t ylo, int32_t zlo,
                 int32_t xhi, int32_t yhi, int32_t zhi) {
        ++num_objects;
        if (xlo > xhi) std::swap(xlo, xhi);
        if (ylo > yhi) std::swap(ylo, yhi);
        if (zlo > zhi) std::swap(zlo, zhi);
        Prim p;
        p.box = {{xlo, ylo, zlo, NEG_INF_TIME}, {xhi, yhi, zhi, INF_TIME}};
        p.cen[0] = xlo + ((xhi - xlo) >> 1);
        p.cen[1] = ylo + ((yhi - ylo) >> 1);
        p.cen[2] = zlo + ((zhi - zlo) >> 1);
        p.cen[3] = 0;
        p.id = id;
        p.geom = 0;
        prims.push_back(p);
    }

    void add_polyline(uint32_t id, const int32_t* xy, uint32_t count) {
        ++num_objects;
        if (count == 0) return;
        uint64_t base = geom_pool.size();
        geom_pool.insert(geom_pool.end(), xy, xy + 2 * count);

        uint32_t nsegs = count > 1 ? count - 1 : 0;
        if (nsegs <= CHUNK_SEGS) {
            int32_t xlo = xy[0], xhi = xy[0], ylo = xy[1], yhi = xy[1];
            for (uint32_t i = 1; i < count; ++i) {
                int32_t x = xy[2 * i], y = xy[2 * i + 1];
                if (x < xlo) xlo = x;
                if (x > xhi) xhi = x;
                if (y < ylo) ylo = y;
                if (y > yhi) yhi = y;
            }
            Prim p;
            p.box = {{xlo, ylo, 0, NEG_INF_TIME}, {xhi, yhi, 0, INF_TIME}};
            p.cen[0] = xlo + ((xhi - xlo) >> 1);
            p.cen[1] = ylo + ((yhi - ylo) >> 1);
            p.cen[2] = 0;
            p.cen[3] = 0;
            p.id = id;
            p.geom = pack_geom_ref(KIND_L, false, count, base);
            prims.push_back(p);
            return;
        }

        has_chunked = true;
        for (uint32_t s = 0; s < nsegs; s += CHUNK_SEGS) {
            uint32_t e = std::min(s + CHUNK_SEGS, nsegs);
            uint32_t vcnt = e - s + 1;
            int32_t xlo = xy[2 * s], xhi = xy[2 * s];
            int32_t ylo = xy[2 * s + 1], yhi = xy[2 * s + 1];
            for (uint32_t i = s + 1; i <= e; ++i) {
                int32_t x = xy[2 * i], y = xy[2 * i + 1];
                if (x < xlo) xlo = x;
                if (x > xhi) xhi = x;
                if (y < ylo) ylo = y;
                if (y > yhi) yhi = y;
            }
            Prim p;
            p.box = {{xlo, ylo, 0, NEG_INF_TIME}, {xhi, yhi, 0, INF_TIME}};
            p.cen[0] = xlo + ((xhi - xlo) >> 1);
            p.cen[1] = ylo + ((yhi - ylo) >> 1);
            p.cen[2] = 0;
            p.cen[3] = 0;
            p.id = id;
            p.geom = pack_geom_ref(KIND_L, true, vcnt, base + 2 * s);
            prims.push_back(p);
        }
    }

    void add_polygon(uint32_t id, const int32_t* xy, uint32_t count) {
        ++num_objects;
        if (count == 0) return;
        uint64_t base = geom_pool.size();
        geom_pool.insert(geom_pool.end(), xy, xy + 2 * count);

        int32_t xlo = xy[0], xhi = xy[0], ylo = xy[1], yhi = xy[1];
        for (uint32_t i = 1; i < count; ++i) {
            int32_t x = xy[2 * i], y = xy[2 * i + 1];
            if (x < xlo) xlo = x;
            if (x > xhi) xhi = x;
            if (y < ylo) ylo = y;
            if (y > yhi) yhi = y;
        }
        Prim p;
        p.box = {{xlo, ylo, 0, NEG_INF_TIME}, {xhi, yhi, 0, INF_TIME}};
        p.cen[0] = xlo + ((xhi - xlo) >> 1);
        p.cen[1] = ylo + ((yhi - ylo) >> 1);
        p.cen[2] = 0;
        p.cen[3] = 0;
        p.id = id;
        p.geom = pack_geom_ref(KIND_G, false, count, base);
        prims.push_back(p);
    }

    void add_trajectory(uint32_t id, const int32_t* xyt, uint32_t count) {
        ++num_objects;
        if (count == 0) return;
        uint64_t base = geom_pool.size();
        geom_pool.insert(geom_pool.end(), xyt, xyt + 3 * count);

        uint32_t nsegs = count > 1 ? count - 1 : 0;
        if (nsegs <= CHUNK_SEGS) {
            int32_t xlo = xyt[0], xhi = xyt[0];
            int32_t ylo = xyt[1], yhi = xyt[1];
            int32_t tlo = xyt[2], thi = xyt[3 * (count - 1) + 2];
            for (uint32_t i = 1; i < count; ++i) {
                int32_t x = xyt[3 * i], y = xyt[3 * i + 1];
                if (x < xlo) xlo = x;
                if (x > xhi) xhi = x;
                if (y < ylo) ylo = y;
                if (y > yhi) yhi = y;
            }
            Prim p;
            p.box = {{xlo, ylo, 0, tlo}, {xhi, yhi, 0, thi}};
            p.cen[0] = xlo + ((xhi - xlo) >> 1);
            p.cen[1] = ylo + ((yhi - ylo) >> 1);
            p.cen[2] = 0;
            p.cen[3] = tlo + ((thi - tlo) >> 1);
            p.id = id;
            p.geom = pack_geom_ref(KIND_T, false, count, base);
            prims.push_back(p);
            return;
        }

        has_chunked = true;
        for (uint32_t s = 0; s < nsegs; s += CHUNK_SEGS) {
            uint32_t e = std::min(s + CHUNK_SEGS, nsegs);
            uint32_t scnt = e - s + 1;
            int32_t xlo = xyt[3 * s], xhi = xyt[3 * s];
            int32_t ylo = xyt[3 * s + 1], yhi = xyt[3 * s + 1];
            int32_t tlo = xyt[3 * s + 2], thi = xyt[3 * e + 2];
            for (uint32_t i = s + 1; i <= e; ++i) {
                int32_t x = xyt[3 * i], y = xyt[3 * i + 1];
                if (x < xlo) xlo = x;
                if (x > xhi) xhi = x;
                if (y < ylo) ylo = y;
                if (y > yhi) yhi = y;
            }
            Prim p;
            p.box = {{xlo, ylo, 0, tlo}, {xhi, yhi, 0, thi}};
            p.cen[0] = xlo + ((xhi - xlo) >> 1);
            p.cen[1] = ylo + ((yhi - ylo) >> 1);
            p.cen[2] = 0;
            p.cen[3] = tlo + ((thi - tlo) >> 1);
            p.id = id;
            p.geom = pack_geom_ref(KIND_T, true, scnt, base + 3 * s);
            prims.push_back(p);
        }
    }

    struct BinNode {
        BBox4 box;
        uint32_t left;   // child index if internal; leaf index if leaf
        uint32_t right;  // child index if internal; UINT32_MAX if leaf
        uint32_t count;  // primitive count in subtree
    };

    std::vector<BinNode> bin_nodes;
    std::vector<Node8> nodes;
    std::vector<LeafBlock16> leaves;
    uint32_t root_ref = EMPTY_ROOT;

    uint32_t make_leaf(uint32_t begin, uint32_t end, BBox4& out_box) {
        uint32_t leaf_idx = static_cast<uint32_t>(leaves.size());
        LeafBlock16 lf;
        for (uint32_t i = 0; i < LEAF_CAP; ++i) {
            lf.xlo[i] = INT32_MAX;
            lf.xhi[i] = INT32_MIN;
            lf.ylo[i] = INT32_MAX;
            lf.yhi[i] = INT32_MIN;
            lf.zlo[i] = INT32_MAX;
            lf.zhi[i] = INT32_MIN;
            lf.tlo[i] = INT32_MAX;
            lf.thi[i] = INT32_MIN;
            lf.id[i] = 0;
            lf.geom[i] = 0;
        }
        BBox4 b = BBox4::empty();
        uint32_t n = end - begin;
        for (uint32_t i = 0; i < n; ++i) {
            const Prim& p = prims[begin + i];
            lf.xlo[i] = p.box.lo[0];
            lf.xhi[i] = p.box.hi[0];
            lf.ylo[i] = p.box.lo[1];
            lf.yhi[i] = p.box.hi[1];
            lf.zlo[i] = p.box.lo[2];
            lf.zhi[i] = p.box.hi[2];
            lf.tlo[i] = p.box.lo[3];
            lf.thi[i] = p.box.hi[3];
            lf.id[i] = p.id;
            lf.geom[i] = p.geom;
            b.expand(p.box);
        }
        leaves.push_back(lf);
        out_box = b;
        uint32_t bn_idx = static_cast<uint32_t>(bin_nodes.size());
        bin_nodes.push_back({b, leaf_idx, UINT32_MAX, n});
        return bn_idx;
    }

    uint32_t build_binary(uint32_t begin, uint32_t end, int depth) {
        uint32_t n = end - begin;
        if (n <= LEAF_CAP) {
            BBox4 b;
            return make_leaf(begin, end, b);
        }
        if (depth >= 36) {
            uint32_t mid = begin + (n >> 1);
            uint32_t l = build_binary(begin, mid, depth + 1);
            uint32_t r = build_binary(mid, end, depth + 1);
            BBox4 b = bin_nodes[l].box;
            b.expand(bin_nodes[r].box);
            uint32_t bn_idx = static_cast<uint32_t>(bin_nodes.size());
            bin_nodes.push_back({b, l, r, n});
            return bn_idx;
        }

        int32_t clo[4] = {INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX};
        int32_t chi[4] = {INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN};
        BBox4 parent_box = BBox4::empty();
        for (uint32_t i = begin; i < end; ++i) {
            const Prim& p = prims[i];
            parent_box.expand(p.box);
            for (int a = 0; a < 4; ++a) {
                if (p.cen[a] < clo[a]) clo[a] = p.cen[a];
                if (p.cen[a] > chi[a]) chi[a] = p.cen[a];
            }
        }

        double inv_span[4] = {0.0, 0.0, 0.0, 0.0};
        for (int a = 0; a < 4; ++a) {
            int64_t sp = static_cast<int64_t>(parent_box.hi[a]) - static_cast<int64_t>(parent_box.lo[a]);
            if (sp > 0) inv_span[a] = 1.0 / static_cast<double>(sp);
        }

        constexpr int BINS = 12;
        int best_axis = -1;
        int best_split = -1;
        double best_cost = std::numeric_limits<double>::infinity();

        for (int a = 0; a < 4; ++a) {
            int64_t extent = static_cast<int64_t>(chi[a]) - static_cast<int64_t>(clo[a]);
            if (extent <= 0) continue;

            BBox4 bin_box[BINS];
            uint32_t bin_cnt[BINS];
            for (int b = 0; b < BINS; ++b) {
                bin_box[b] = BBox4::empty();
                bin_cnt[b] = 0;
            }

            double scale = static_cast<double>(BINS) / static_cast<double>(extent + 1);
            int32_t c0 = clo[a];
            for (uint32_t i = begin; i < end; ++i) {
                int b = static_cast<int>((static_cast<int64_t>(prims[i].cen[a]) - c0) * scale);
                if (b < 0) b = 0;
                if (b >= BINS) b = BINS - 1;
                bin_cnt[b]++;
                bin_box[b].expand(prims[i].box);
            }

            BBox4 pref_box[BINS - 1];
            uint32_t pref_cnt[BINS - 1];
            BBox4 cur_box = BBox4::empty();
            uint32_t cur_cnt = 0;
            for (int b = 0; b < BINS - 1; ++b) {
                if (bin_cnt[b] > 0) {
                    cur_cnt += bin_cnt[b];
                    cur_box.expand(bin_box[b]);
                }
                pref_cnt[b] = cur_cnt;
                pref_box[b] = cur_box;
            }

            cur_box = BBox4::empty();
            cur_cnt = 0;
            for (int b = BINS - 1; b >= 1; --b) {
                if (bin_cnt[b] > 0) {
                    cur_cnt += bin_cnt[b];
                    cur_box.expand(bin_box[b]);
                }
                uint32_t lc = pref_cnt[b - 1];
                uint32_t rc = cur_cnt;
                if (lc == 0 || rc == 0) continue;
                double cost = static_cast<double>(lc) * pref_box[b - 1].sah_cost_rel(inv_span) +
                              static_cast<double>(rc) * cur_box.sah_cost_rel(inv_span);
                if (cost < best_cost) {
                    best_cost = cost;
                    best_axis = a;
                    best_split = b;
                }
            }
        }

        uint32_t mid = begin + (n >> 1);
        if (best_axis != -1) {
            int64_t extent = static_cast<int64_t>(chi[best_axis]) - static_cast<int64_t>(clo[best_axis]);
            double scale = static_cast<double>(BINS) / static_cast<double>(extent + 1);
            int32_t c0 = clo[best_axis];
            auto it = std::partition(prims.begin() + begin, prims.begin() + end,
                                     [best_axis, best_split, c0, scale](const Prim& p) {
                                         int b = static_cast<int>(
                                             (static_cast<int64_t>(p.cen[best_axis]) - c0) * scale);
                                         if (b < 0) b = 0;
                                         if (b >= BINS) b = BINS - 1;
                                         return b < best_split;
                                     });
            uint32_t part = static_cast<uint32_t>(it - prims.begin());
            if (part > begin && part < end) {
                mid = part;
            }
        }

        uint32_t l = build_binary(begin, mid, depth + 1);
        uint32_t r = build_binary(mid, end, depth + 1);
        BBox4 b = bin_nodes[l].box;
        b.expand(bin_nodes[r].box);
        uint32_t bn_idx = static_cast<uint32_t>(bin_nodes.size());
        bin_nodes.push_back({b, l, r, n});
        return bn_idx;
    }

    uint32_t collapse_to_node8(uint32_t bn_idx) {
        const BinNode& bn = bin_nodes[bn_idx];
        if (bn.right == UINT32_MAX) {
            return LEAF_FLAG | bn.left;
        }

        uint32_t kids[8];
        uint32_t kcnt = 2;
        kids[0] = bn.left;
        kids[1] = bn.right;

        while (kcnt < 8) {
            int best = -1;
            uint32_t best_prim_cnt = 0;
            for (uint32_t i = 0; i < kcnt; ++i) {
                const BinNode& c = bin_nodes[kids[i]];
                if (c.right != UINT32_MAX && c.count > best_prim_cnt) {
                    best_prim_cnt = c.count;
                    best = static_cast<int>(i);
                }
            }
            if (best < 0) break;
            uint32_t expand_idx = kids[best];
            kids[best] = bin_nodes[expand_idx].left;
            kids[kcnt++] = bin_nodes[expand_idx].right;
        }

        uint32_t node_idx = static_cast<uint32_t>(nodes.size());
        nodes.emplace_back();
        // Initialize unused lanes to never-matching sentinels.
        Node8 n8;
        for (uint32_t i = 0; i < 8; ++i) {
            n8.xlo[i] = INT32_MAX;
            n8.xhi[i] = INT32_MIN;
            n8.ylo[i] = INT32_MAX;
            n8.yhi[i] = INT32_MIN;
            n8.zlo[i] = INT32_MAX;
            n8.zhi[i] = INT32_MIN;
            n8.tlo[i] = INT32_MAX;
            n8.thi[i] = INT32_MIN;
            n8.child[i] = EMPTY_ROOT;
        }
        for (uint32_t i = 0; i < kcnt; ++i) {
            const BBox4& b = bin_nodes[kids[i]].box;
            n8.xlo[i] = b.lo[0];
            n8.xhi[i] = b.hi[0];
            n8.ylo[i] = b.lo[1];
            n8.yhi[i] = b.hi[1];
            n8.zlo[i] = b.lo[2];
            n8.zhi[i] = b.hi[2];
            n8.tlo[i] = b.lo[3];
            n8.thi[i] = b.hi[3];
        }
        nodes[node_idx] = n8;

        for (uint32_t i = 0; i < kcnt; ++i) {
            uint32_t cref = collapse_to_node8(kids[i]);
            nodes[node_idx].child[i] = cref;
        }
        return node_idx;
    }

    void build() {
        nodes.clear();
        leaves.clear();
        bin_nodes.clear();
        if (prims.empty()) {
            root_ref = EMPTY_ROOT;
            return;
        }
        leaves.reserve(prims.size() / 8 + 16);
        bin_nodes.reserve(prims.size() / 4 + 32);
        uint32_t bin_root = build_binary(0, static_cast<uint32_t>(prims.size()), 0);
        nodes.reserve(leaves.size() / 4 + 16);
        root_ref = collapse_to_node8(bin_root);
        bin_nodes.clear();
        bin_nodes.shrink_to_fit();
    }

    static uint64_t align128(uint64_t v) noexcept { return (v + 127ULL) & ~127ULL; }

    bool save(const char* path) const {
        FILE* f = std::fopen(path, "wb");
        if (!f) return false;

        IndexHeader hdr{};
        std::memcpy(hdr.magic, INDEX_MAGIC, 8);
        hdr.version = INDEX_VERSION;
        hdr.flags = 0;
        hdr.num_objects = num_objects;
        hdr.num_prims = static_cast<uint32_t>(prims.size());
        hdr.num_nodes = static_cast<uint32_t>(nodes.size());
        hdr.num_leaves = static_cast<uint32_t>(leaves.size());
        hdr.root_ref = root_ref;
        hdr.has_chunked = has_chunked ? 1u : 0u;

        uint64_t off = sizeof(IndexHeader);
        hdr.nodes_offset = align128(off);
        uint64_t nodes_bytes = static_cast<uint64_t>(nodes.size()) * sizeof(Node8);
        off = hdr.nodes_offset + nodes_bytes;

        hdr.leaves_offset = align128(off);
        uint64_t leaves_bytes = static_cast<uint64_t>(leaves.size()) * sizeof(LeafBlock16);
        off = hdr.leaves_offset + leaves_bytes;

        hdr.geom_offset = align128(off);
        hdr.geom_words = static_cast<uint64_t>(geom_pool.size());
        uint64_t geom_bytes = hdr.geom_words * sizeof(int32_t);
        hdr.file_size = hdr.geom_offset + geom_bytes;

        uint8_t zeros[128] = {};
        auto write_pad = [&](uint64_t cur, uint64_t target) -> bool {
            if (target > cur) {
                return std::fwrite(zeros, 1, static_cast<size_t>(target - cur), f) ==
                       static_cast<size_t>(target - cur);
            }
            return true;
        };

        bool ok = std::fwrite(&hdr, sizeof(hdr), 1, f) == 1;
        ok = ok && write_pad(sizeof(hdr), hdr.nodes_offset);
        if (ok && !nodes.empty()) {
            ok = std::fwrite(nodes.data(), sizeof(Node8), nodes.size(), f) == nodes.size();
        }
        ok = ok && write_pad(hdr.nodes_offset + nodes_bytes, hdr.leaves_offset);
        if (ok && !leaves.empty()) {
            ok = std::fwrite(leaves.data(), sizeof(LeafBlock16), leaves.size(), f) == leaves.size();
        }
        ok = ok && write_pad(hdr.leaves_offset + leaves_bytes, hdr.geom_offset);
        if (ok && !geom_pool.empty()) {
            ok = std::fwrite(geom_pool.data(), sizeof(int32_t), geom_pool.size(), f) ==
                 geom_pool.size();
        }
        if (std::fclose(f) != 0) ok = false;
        return ok;
    }
};

struct QueryScratch {
    std::vector<uint32_t> hits;
    uint32_t seen_id[256] = {};
    uint32_t seen_epoch[256] = {};
    uint32_t cur_epoch = 0;

    void reset() noexcept {
        hits.clear();
        ++cur_epoch;
        if (cur_epoch == 0) {
            std::memset(seen_epoch, 0, sizeof(seen_epoch));
            cur_epoch = 1;
        }
    }
};

struct IndexView {
    const IndexHeader* hdr = nullptr;
    const Node8* nodes = nullptr;
    const LeafBlock16* leaves = nullptr;
    const int32_t* geom_pool = nullptr;

    void query(const Query& q, QueryScratch& scratch) const noexcept {
        scratch.reset();
        if (!hdr || hdr->root_ref == EMPTY_ROOT) return;

#if REGION_NEON_USE_SIMD
        const int32x4_t qxlo = vdupq_n_s32(q.xlo);
        const int32x4_t qxhi = vdupq_n_s32(q.xhi);
        const int32x4_t qylo = vdupq_n_s32(q.ylo);
        const int32x4_t qyhi = vdupq_n_s32(q.yhi);
        const int32x4_t qzlo = vdupq_n_s32(q.zlo);
        const int32x4_t qzhi = vdupq_n_s32(q.zhi);
        const int32x4_t qtlo = vdupq_n_s32(q.tlo);
        const int32x4_t qthi = vdupq_n_s32(q.thi);
        static constexpr uint32_t kW0[4] = {1u, 2u, 4u, 8u};
        static constexpr uint32_t kW1[4] = {16u, 32u, 64u, 128u};
        const uint32x4_t w0 = vld1q_u32(kW0);
        const uint32x4_t w1 = vld1q_u32(kW1);
#endif

        auto test_leaf = [&](uint32_t leaf_idx) noexcept {
            const LeafBlock16& lf = leaves[leaf_idx];
            uint32_t mask16 = 0;

#if REGION_NEON_USE_SIMD
            for (int g = 0; g < 16; g += 4) {
                uint32x4_t mx = vandq_u32(vcleq_s32(vld1q_s32(lf.xlo + g), qxhi),
                                          vcgeq_s32(vld1q_s32(lf.xhi + g), qxlo));
                uint32x4_t my = vandq_u32(vcleq_s32(vld1q_s32(lf.ylo + g), qyhi),
                                          vcgeq_s32(vld1q_s32(lf.yhi + g), qylo));
                uint32x4_t mxy = vandq_u32(mx, my);
                if (vmaxvq_u32(mxy) == 0) continue;
                uint32x4_t mz = vandq_u32(vcleq_s32(vld1q_s32(lf.zlo + g), qzhi),
                                          vcgeq_s32(vld1q_s32(lf.zhi + g), qzlo));
                uint32x4_t mt = vandq_u32(vcleq_s32(vld1q_s32(lf.tlo + g), qthi),
                                          vcgeq_s32(vld1q_s32(lf.thi + g), qtlo));
                uint32x4_t m = vandq_u32(mxy, vandq_u32(mz, mt));
                uint32_t sub = vaddvq_u32(vandq_u32(m, w0));
                mask16 |= (sub << g);
            }
#else
            for (int i = 0; i < 16; ++i) {
                if (lf.xlo[i] <= q.xhi && lf.xhi[i] >= q.xlo &&
                    lf.ylo[i] <= q.yhi && lf.yhi[i] >= q.ylo &&
                    lf.zlo[i] <= q.zhi && lf.zhi[i] >= q.zlo &&
                    lf.tlo[i] <= q.thi && lf.thi[i] >= q.tlo) {
                    mask16 |= (1u << i);
                }
            }
#endif

            while (mask16 != 0) {
                int idx = __builtin_ctz(mask16);
                mask16 &= mask16 - 1;
                uint64_t gref = lf.geom[idx];
                uint32_t oid = lf.id[idx];
                if (gref == 0) {
                    scratch.hits.push_back(oid);
                    continue;
                }
                bool chunked = geom_is_chunked(gref);
                if (chunked) {
                    uint32_t slot = oid & 255u;
                    if (scratch.seen_epoch[slot] == scratch.cur_epoch &&
                        scratch.seen_id[slot] == oid) {
                        continue;
                    }
                }
                uint32_t kind = geom_kind(gref);
                uint32_t cnt = geom_count(gref);
                const int32_t* ptr = geom_pool + geom_offset(gref);
                bool hit = false;
                if (kind == KIND_L) {
                    hit = polyline_intersects_rect(ptr, cnt, q.xlo, q.ylo, q.xhi, q.yhi);
                } else if (kind == KIND_G) {
                    hit = polygon_intersects_rect(ptr, cnt, q.xlo, q.ylo, q.xhi, q.yhi);
                } else {
                    hit = trajectory_intersects_window(ptr, cnt, q.xlo, q.ylo, q.tlo,
                                                       q.xhi, q.yhi, q.thi);
                }
                if (hit) {
                    scratch.hits.push_back(oid);
                    if (chunked) {
                        uint32_t slot = oid & 255u;
                        scratch.seen_epoch[slot] = scratch.cur_epoch;
                        scratch.seen_id[slot] = oid;
                    }
                }
            }
        };

        uint32_t stack[512];
        int sp = 0;
        if (hdr->root_ref & LEAF_FLAG) {
            test_leaf(hdr->root_ref & ~LEAF_FLAG);
        } else {
            stack[sp++] = hdr->root_ref;
        }

        while (sp > 0) {
            const Node8& n = nodes[stack[--sp]];
            uint32_t mask8 = 0;

#if REGION_NEON_USE_SIMD
            uint32x4_t mx0 = vandq_u32(vcleq_s32(vld1q_s32(n.xlo), qxhi),
                                       vcgeq_s32(vld1q_s32(n.xhi), qxlo));
            uint32x4_t my0 = vandq_u32(vcleq_s32(vld1q_s32(n.ylo), qyhi),
                                       vcgeq_s32(vld1q_s32(n.yhi), qylo));
            uint32x4_t mxy0 = vandq_u32(mx0, my0);

            uint32x4_t mx1 = vandq_u32(vcleq_s32(vld1q_s32(n.xlo + 4), qxhi),
                                       vcgeq_s32(vld1q_s32(n.xhi + 4), qxlo));
            uint32x4_t my1 = vandq_u32(vcleq_s32(vld1q_s32(n.ylo + 4), qyhi),
                                       vcgeq_s32(vld1q_s32(n.yhi + 4), qylo));
            uint32x4_t mxy1 = vandq_u32(mx1, my1);

            if (vmaxvq_u32(vorrq_u32(mxy0, mxy1)) == 0) continue;

            uint32x4_t mz0 = vandq_u32(vcleq_s32(vld1q_s32(n.zlo), qzhi),
                                       vcgeq_s32(vld1q_s32(n.zhi), qzlo));
            uint32x4_t mt0 = vandq_u32(vcleq_s32(vld1q_s32(n.tlo), qthi),
                                       vcgeq_s32(vld1q_s32(n.thi), qtlo));
            uint32x4_t hit0 = vandq_u32(mxy0, vandq_u32(mz0, mt0));

            uint32x4_t mz1 = vandq_u32(vcleq_s32(vld1q_s32(n.zlo + 4), qzhi),
                                       vcgeq_s32(vld1q_s32(n.zhi + 4), qzlo));
            uint32x4_t mt1 = vandq_u32(vcleq_s32(vld1q_s32(n.tlo + 4), qthi),
                                       vcgeq_s32(vld1q_s32(n.thi + 4), qtlo));
            uint32x4_t hit1 = vandq_u32(mxy1, vandq_u32(mz1, mt1));

            mask8 = vaddvq_u32(vorrq_u32(vandq_u32(hit0, w0), vandq_u32(hit1, w1)));
#else
            for (int i = 0; i < 8; ++i) {
                if (n.xlo[i] <= q.xhi && n.xhi[i] >= q.xlo &&
                    n.ylo[i] <= q.yhi && n.yhi[i] >= q.ylo &&
                    n.zlo[i] <= q.zhi && n.zhi[i] >= q.zlo &&
                    n.tlo[i] <= q.thi && n.thi[i] >= q.tlo) {
                    mask8 |= (1u << i);
                }
            }
#endif

            while (mask8 != 0) {
                int c = __builtin_ctz(mask8);
                mask8 &= mask8 - 1;
                uint32_t cref = n.child[c];
                if (cref & LEAF_FLAG) {
                    test_leaf(cref & ~LEAF_FLAG);
                } else {
                    stack[sp++] = cref;
                }
            }
        }

        if (scratch.hits.size() > 1) {
            std::sort(scratch.hits.begin(), scratch.hits.end());
            if (hdr->has_chunked) {
                scratch.hits.erase(std::unique(scratch.hits.begin(), scratch.hits.end()),
                                   scratch.hits.end());
            }
        }
    }
};

class MappedIndex {
  public:
    MappedIndex() = default;
    ~MappedIndex() { close(); }
    MappedIndex(const MappedIndex&) = delete;
    MappedIndex& operator=(const MappedIndex&) = delete;

    bool open(const char* path) {
        close();
        fd_ = ::open(path, O_RDONLY);
        if (fd_ < 0) return false;
        struct stat st{};
        if (::fstat(fd_, &st) != 0 || st.st_size < static_cast<off_t>(sizeof(IndexHeader))) {
            close();
            return false;
        }
        size_ = static_cast<size_t>(st.st_size);
        data_ = ::mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd_, 0);
        if (data_ == MAP_FAILED) {
            data_ = nullptr;
            close();
            return false;
        }
        const auto* base = static_cast<const uint8_t*>(data_);
        const auto* hdr = reinterpret_cast<const IndexHeader*>(base);
        if (std::memcmp(hdr->magic, INDEX_MAGIC, 8) != 0 || hdr->version != INDEX_VERSION ||
            hdr->file_size != size_) {
            close();
            return false;
        }
        view_.hdr = hdr;
        view_.nodes = reinterpret_cast<const Node8*>(base + hdr->nodes_offset);
        view_.leaves = reinterpret_cast<const LeafBlock16*>(base + hdr->leaves_offset);
        view_.geom_pool = reinterpret_cast<const int32_t*>(base + hdr->geom_offset);
        return true;
    }

    void close() {
        if (data_) {
            ::munmap(data_, size_);
            data_ = nullptr;
            size_ = 0;
        }
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
        view_ = {};
    }

    const IndexView& view() const noexcept { return view_; }
    size_t file_size() const noexcept { return size_; }

  private:
    int fd_ = -1;
    void* data_ = nullptr;
    size_t size_ = 0;
    IndexView view_{};
};

}  // namespace region_neon
