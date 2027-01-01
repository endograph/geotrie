#include "api.h"

#include <algorithm>
#include <arm_neon.h>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

namespace {

constexpr uint32_t FAN = 8;
constexpr uint32_t LEAF = 32;

inline float round_down_f(double x) {
    float f = static_cast<float>(x);
    return static_cast<double>(f) > x ? std::nextafterf(f, -INFINITY) : f;
}

inline float round_up_f(double x) {
    float f = static_cast<float>(x);
    return static_cast<double>(f) < x ? std::nextafterf(f, INFINITY) : f;
}

inline uint32_t f32_to_u32(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

inline float u32_to_f32(uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

// 256-byte (2 Apple M4 cache lines) 8-way direct float32 AABB node.
struct alignas(128) Node8 {
    float lo[3][FAN];       // 96 B
    float hi[3][FAN];       // 96 B
    uint32_t child[FAN];    // 32 B
    uint8_t is_leaf_mask;   //  1 B
    uint8_t count;          //  1 B
    uint16_t pad[15];       // 30 B -> 256 B
};
static_assert(sizeof(Node8) == 256, "Node8 must be 256 bytes");

// 256-byte (exact 2 Apple M4 cache lines) hot u16 leaf (up to 32 points).
struct alignas(128) HotLeaf {
    uint16_t qx[LEAF];      // 64 B
    uint16_t qy[LEAF];      // 64 B
    uint16_t qz[LEAF];      // 64 B
    double lo[3];           // 24 B
    float s[3];             // 12 B
    float h_bound;          //  4 B
    uint32_t base_pt;       //  4 B
    uint32_t count;         //  4 B
    uint32_t pad[4];        // 16 B -> 256 B
};
static_assert(sizeof(HotLeaf) == 256, "HotLeaf must be 256 bytes");

// Grid cell descriptor (8 bytes):
// kind == 0: empty
// kind == 1: single HotLeaf (ref = leaf_idx)
// kind == 2: local 8-way mini-tree (ref = node_idx)
// kind == 3: 2nd-level SubGrid (ref = subgrid_idx)
struct GridCell {
    uint32_t ref;
    uint32_t kind_and_border; // top 2 bits = kind, bit 29 = skip_fast, low 29 bits = border_idx (0x1FFFFFFF = interior)
};

// 2nd-level 1D or 2D sub-grid for dense cells (urban cities & road segments).
struct SubGrid {
    double lo0, step0, inv_step0;
    double lo1, step1, inv_step1;
    uint32_t cells_off;     // offset into subgrid_cells[]
    uint32_t fallback_root; // 8-way mini-tree root over this cell's leaves
    uint16_t nx, ny;
    uint8_t a0, a1;
};

struct alignas(64) BorderNbrs {
    float lo[3][8];
    float hi[3][8];
    uint32_t nbr[8];
    uint8_t count;
};

struct BBox {
    double lo[3];
    double hi[3];
};

struct BuildItem {
    float x, y, z;
    uint32_t orig;
};

struct LeafRef {
    float cx, cy, cz;
    uint32_t leaf_idx;
};

struct Index {
    const Point* points;
    Node8* nodes;
    HotLeaf* leaves;
    uint32_t* leaf_ids;
    uint32_t* leaf_orig;
    GridCell* grid;
    BorderNbrs* borders;
    SubGrid* subgrids;
    uint32_t* subgrid_cells; // 0xFFFFFFFF = empty, bit31=0 -> leaf_idx, bit31=1 -> node_idx
    double* wall_c;
    double* wall_inv_norm2;
    uint32_t num_nodes;
    uint32_t num_leaves;
    uint32_t global_root;
    uint32_t G;
    double half_G;
    double border_safe_r2;
};

static void* alloc_aligned(size_t align, size_t bytes) {
    size_t sz = (bytes + align - 1) & ~(align - 1);
    if (sz == 0) sz = align;
    void* p = nullptr;
    if (posix_memalign(&p, align, sz) != 0) return nullptr;
    return p;
}

static inline void cube_project(double x, double y, double z,
                                uint32_t G, double half_G,
                                uint32_t& face, uint32_t& ix, uint32_t& iy,
                                double& w, double& a, double& b) {
    double ax = std::fabs(x), ay = std::fabs(y), az = std::fabs(z);
    if (ax >= ay && ax >= az) {
        face = x >= 0.0 ? 0u : 1u;
        w = ax; a = y; b = z;
    } else if (ay >= az) {
        face = y >= 0.0 ? 2u : 3u;
        w = ay; a = x; b = z;
    } else {
        face = z >= 0.0 ? 4u : 5u;
        w = az; a = x; b = y;
    }
    double inv_w = w > 0.0 ? (1.0 / w) : 0.0;
    double u = a * inv_w;
    double v = b * inv_w;
    int32_t gx = static_cast<int32_t>(std::floor((u + 1.0) * half_G));
    int32_t gy = static_cast<int32_t>(std::floor((v + 1.0) * half_G));
    if (gx < 0) gx = 0; else if (gx >= static_cast<int32_t>(G)) gx = static_cast<int32_t>(G) - 1;
    if (gy < 0) gy = 0; else if (gy >= static_cast<int32_t>(G)) gy = static_cast<int32_t>(G) - 1;
    ix = static_cast<uint32_t>(gx);
    iy = static_cast<uint32_t>(gy);
}

static inline void cube_unproject(uint32_t face, double u, double v, double& x, double& y, double& z) {
    switch (face) {
        case 0: x =  1.0; y = u; z = v; break;
        case 1: x = -1.0; y = u; z = v; break;
        case 2: y =  1.0; x = u; z = v; break;
        case 3: y = -1.0; x = u; z = v; break;
        case 4: z =  1.0; x = u; y = v; break;
        default: z = -1.0; x = u; y = v; break;
    }
    double inv = 1.0 / std::sqrt(x * x + y * y + z * z);
    x *= inv; y *= inv; z *= inv;
}

static BBox compute_bbox(const Point* pts, const BuildItem* items, uint32_t begin, uint32_t end) {
    BBox b;
    b.lo[0] = b.lo[1] = b.lo[2] = INFINITY;
    b.hi[0] = b.hi[1] = b.hi[2] = -INFINITY;
    for (uint32_t i = begin; i < end; i++) {
        const Point& p = pts[items[i].orig];
        if (p.x < b.lo[0]) b.lo[0] = p.x;
        if (p.x > b.hi[0]) b.hi[0] = p.x;
        if (p.y < b.lo[1]) b.lo[1] = p.y;
        if (p.y > b.hi[1]) b.hi[1] = p.y;
        if (p.z < b.lo[2]) b.lo[2] = p.z;
        if (p.z > b.hi[2]) b.hi[2] = p.z;
    }
    return b;
}

static uint32_t sliding_midpoint_items(BuildItem* items, uint32_t begin, uint32_t end) {
    float lo[3] = {INFINITY, INFINITY, INFINITY};
    float hi[3] = {-INFINITY, -INFINITY, -INFINITY};
    for (uint32_t i = begin; i < end; i++) {
        const BuildItem& it = items[i];
        if (it.x < lo[0]) lo[0] = it.x;
        if (it.x > hi[0]) hi[0] = it.x;
        if (it.y < lo[1]) lo[1] = it.y;
        if (it.y > hi[1]) hi[1] = it.y;
        if (it.z < lo[2]) lo[2] = it.z;
        if (it.z > hi[2]) hi[2] = it.z;
    }
    int axis = 0;
    float best_span = hi[0] - lo[0];
    if (hi[1] - lo[1] > best_span) { best_span = hi[1] - lo[1]; axis = 1; }
    if (hi[2] - lo[2] > best_span) { best_span = hi[2] - lo[2]; axis = 2; }

    uint32_t n = end - begin;
    if (best_span <= 0.0f) return begin + n / 2;

    float mid_val = 0.5f * (lo[axis] + hi[axis]);
    BuildItem* sp = std::partition(items + begin, items + end, [axis, mid_val](const BuildItem& it) {
        return (axis == 0 ? it.x : (axis == 1 ? it.y : it.z)) < mid_val;
    });
    uint32_t mid = static_cast<uint32_t>(sp - items);
    uint32_t min_side = std::max(1u, n / 16u);
    if (mid - begin < min_side || end - mid < min_side) {
        mid = begin + n / 2;
        std::nth_element(items + begin, items + mid, items + end, [axis](const BuildItem& a, const BuildItem& b) {
            return (axis == 0 ? a.x : (axis == 1 ? a.y : a.z)) < (axis == 0 ? b.x : (axis == 1 ? b.y : b.z));
        });
    }
    return mid;
}

static uint32_t sliding_midpoint_leaves(LeafRef* refs, uint32_t begin, uint32_t end) {
    float lo[3] = {INFINITY, INFINITY, INFINITY};
    float hi[3] = {-INFINITY, -INFINITY, -INFINITY};
    for (uint32_t i = begin; i < end; i++) {
        const LeafRef& it = refs[i];
        if (it.cx < lo[0]) lo[0] = it.cx;
        if (it.cx > hi[0]) hi[0] = it.cx;
        if (it.cy < lo[1]) lo[1] = it.cy;
        if (it.cy > hi[1]) hi[1] = it.cy;
        if (it.cz < lo[2]) lo[2] = it.cz;
        if (it.cz > hi[2]) hi[2] = it.cz;
    }
    int axis = 0;
    float best_span = hi[0] - lo[0];
    if (hi[1] - lo[1] > best_span) { best_span = hi[1] - lo[1]; axis = 1; }
    if (hi[2] - lo[2] > best_span) { best_span = hi[2] - lo[2]; axis = 2; }

    uint32_t n = end - begin;
    if (best_span <= 0.0f) return begin + n / 2;

    float mid_val = 0.5f * (lo[axis] + hi[axis]);
    LeafRef* sp = std::partition(refs + begin, refs + end, [axis, mid_val](const LeafRef& it) {
        return (axis == 0 ? it.cx : (axis == 1 ? it.cy : it.cz)) < mid_val;
    });
    uint32_t mid = static_cast<uint32_t>(sp - refs);
    uint32_t min_side = std::max(1u, n / 16u);
    if (mid - begin < min_side || end - mid < min_side) {
        mid = begin + n / 2;
        std::nth_element(refs + begin, refs + mid, refs + end, [axis](const LeafRef& a, const LeafRef& b) {
            return (axis == 0 ? a.cx : (axis == 1 ? a.cy : a.cz)) < (axis == 0 ? b.cx : (axis == 1 ? b.cy : b.cz));
        });
    }
    return mid;
}

struct Builder {
    const Point* points;
    BuildItem* items;
    std::vector<Node8> nodes;
    std::vector<HotLeaf> leaves;
    std::vector<BBox> leaf_bbs;
    std::vector<uint32_t> leaf_ids;
    std::vector<uint32_t> leaf_orig;
    std::vector<SubGrid> subgrids;
    std::vector<uint32_t> subgrid_cells;

    uint32_t make_leaf(uint32_t begin, uint32_t end, BBox& out_bb) {
        uint32_t cnt = end - begin;
        BBox bb = compute_bbox(points, items, begin, end);
        out_bb = bb;

        uint32_t lidx = static_cast<uint32_t>(leaves.size());
        leaves.emplace_back();
        leaf_bbs.push_back(bb);
        HotLeaf& leaf = leaves.back();
        std::memset(&leaf, 0, sizeof(HotLeaf));
        leaf.base_pt = static_cast<uint32_t>(leaf_ids.size());
        leaf.count = cnt;

        for (int a = 0; a < 3; a++) {
            leaf.lo[a] = bb.lo[a];
            double span = bb.hi[a] - bb.lo[a];
            leaf.s[a] = span > 0.0 ? round_up_f(span / 65535.0) : 0.0f;
        }

        double max_ex = 0.0, max_ey = 0.0, max_ez = 0.0;
        for (uint32_t i = 0; i < cnt; i++) {
            uint32_t orig = items[begin + i].orig;
            const Point& p = points[orig];
            leaf_ids.push_back(p.id);
            leaf_orig.push_back(orig);

            uint16_t qx = leaf.s[0] > 0.0f ? static_cast<uint16_t>(std::clamp(std::nearbyint((p.x - leaf.lo[0]) / static_cast<double>(leaf.s[0])), 0.0, 65535.0)) : 0;
            uint16_t qy = leaf.s[1] > 0.0f ? static_cast<uint16_t>(std::clamp(std::nearbyint((p.y - leaf.lo[1]) / static_cast<double>(leaf.s[1])), 0.0, 65535.0)) : 0;
            uint16_t qz = leaf.s[2] > 0.0f ? static_cast<uint16_t>(std::clamp(std::nearbyint((p.z - leaf.lo[2]) / static_cast<double>(leaf.s[2])), 0.0, 65535.0)) : 0;
            leaf.qx[i] = qx;
            leaf.qy[i] = qy;
            leaf.qz[i] = qz;

            double ex = std::fabs((leaf.lo[0] + static_cast<double>(static_cast<float>(qx) * leaf.s[0])) - p.x);
            double ey = std::fabs((leaf.lo[1] + static_cast<double>(static_cast<float>(qy) * leaf.s[1])) - p.y);
            double ez = std::fabs((leaf.lo[2] + static_cast<double>(static_cast<float>(qz) * leaf.s[2])) - p.z);
            if (ex > max_ex) max_ex = ex;
            if (ey > max_ey) max_ey = ey;
            if (ez > max_ez) max_ez = ez;
        }
        for (uint32_t i = cnt; i < LEAF; i++) {
            leaf.qx[i] = leaf.qx[0];
            leaf.qy[i] = leaf.qy[0];
            leaf.qz[i] = leaf.qz[0];
        }
        double h = std::sqrt(max_ex * max_ex + max_ey * max_ey + max_ez * max_ez);
        leaf.h_bound = round_up_f(h * (1.0 + 1e-5) + 1e-15);
        return lidx;
    }

    uint32_t build_cell_tree(uint32_t begin, uint32_t end, BBox& out_bb) {
        std::pair<uint32_t, uint32_t> subs[8];
        uint32_t nsub = 1;
        subs[0] = {begin, end};

        while (nsub < FAN) {
            int best = -1;
            uint32_t best_sz = LEAF;
            for (uint32_t i = 0; i < nsub; i++) {
                uint32_t sz = subs[i].second - subs[i].first;
                if (sz > best_sz) { best_sz = sz; best = static_cast<int>(i); }
            }
            if (best < 0) break;
            uint32_t b = subs[best].first, e = subs[best].second;
            uint32_t mid = sliding_midpoint_items(items, b, e);
            subs[best] = {b, mid};
            subs[nsub++] = {mid, e};
        }

        uint32_t node_idx = static_cast<uint32_t>(nodes.size());
        nodes.emplace_back();

        Node8 nd{};
        nd.count = static_cast<uint8_t>(nsub);
        nd.is_leaf_mask = 0;
        out_bb.lo[0] = out_bb.lo[1] = out_bb.lo[2] = INFINITY;
        out_bb.hi[0] = out_bb.hi[1] = out_bb.hi[2] = -INFINITY;

        for (uint32_t c = 0; c < nsub; c++) {
            uint32_t b = subs[c].first, e = subs[c].second;
            BBox cbb;
            if (e - b <= LEAF) {
                nd.child[c] = make_leaf(b, e, cbb);
                nd.is_leaf_mask |= static_cast<uint8_t>(1u << c);
            } else {
                nd.child[c] = build_cell_tree(b, e, cbb);
            }
            for (int a = 0; a < 3; a++) {
                nd.lo[a][c] = round_down_f(cbb.lo[a]);
                nd.hi[a][c] = round_up_f(cbb.hi[a]);
                if (cbb.lo[a] < out_bb.lo[a]) out_bb.lo[a] = cbb.lo[a];
                if (cbb.hi[a] > out_bb.hi[a]) out_bb.hi[a] = cbb.hi[a];
            }
        }
        for (uint32_t c = nsub; c < FAN; c++) {
            for (int a = 0; a < 3; a++) {
                nd.lo[a][c] = INFINITY;
                nd.hi[a][c] = -INFINITY;
            }
        }
        nodes[node_idx] = nd;
        return node_idx;
    }

    uint32_t build_over_leaves(LeafRef* refs, uint32_t begin, uint32_t end, BBox& out_bb) {
        std::pair<uint32_t, uint32_t> subs[8];
        uint32_t nsub = 1;
        subs[0] = {begin, end};

        while (nsub < FAN) {
            int best = -1;
            uint32_t best_sz = 1;
            for (uint32_t i = 0; i < nsub; i++) {
                uint32_t sz = subs[i].second - subs[i].first;
                if (sz > best_sz) { best_sz = sz; best = static_cast<int>(i); }
            }
            if (best < 0) break;
            uint32_t b = subs[best].first, e = subs[best].second;
            uint32_t mid = sliding_midpoint_leaves(refs, b, e);
            subs[best] = {b, mid};
            subs[nsub++] = {mid, e};
        }

        uint32_t node_idx = static_cast<uint32_t>(nodes.size());
        nodes.emplace_back();

        Node8 nd{};
        nd.count = static_cast<uint8_t>(nsub);
        nd.is_leaf_mask = 0;
        out_bb.lo[0] = out_bb.lo[1] = out_bb.lo[2] = INFINITY;
        out_bb.hi[0] = out_bb.hi[1] = out_bb.hi[2] = -INFINITY;

        for (uint32_t c = 0; c < nsub; c++) {
            uint32_t b = subs[c].first, e = subs[c].second;
            BBox cbb;
            if (e - b == 1) {
                uint32_t lidx = refs[b].leaf_idx;
                nd.child[c] = lidx;
                nd.is_leaf_mask |= static_cast<uint8_t>(1u << c);
                cbb = leaf_bbs[lidx];
            } else {
                nd.child[c] = build_over_leaves(refs, b, e, cbb);
            }
            for (int a = 0; a < 3; a++) {
                nd.lo[a][c] = round_down_f(cbb.lo[a]);
                nd.hi[a][c] = round_up_f(cbb.hi[a]);
                if (cbb.lo[a] < out_bb.lo[a]) out_bb.lo[a] = cbb.lo[a];
                if (cbb.hi[a] > out_bb.hi[a]) out_bb.hi[a] = cbb.hi[a];
            }
        }
        for (uint32_t c = nsub; c < FAN; c++) {
            for (int a = 0; a < 3; a++) {
                nd.lo[a][c] = INFINITY;
                nd.hi[a][c] = -INFINITY;
            }
        }
        nodes[node_idx] = nd;
        return node_idx;
    }

    // Build a 2nd-level 1D or 2D SubGrid for a dense cell (cnt > 64),
    // plus a local 8-way fallback tree over its leaves (ZERO duplicate leaves!).
    uint32_t build_subgrid(uint32_t begin, uint32_t end, BBox& out_bb) {
        uint32_t cnt = end - begin;
        BBox bb = compute_bbox(points, items, begin, end);
        out_bb = bb;

        // Use 2nd-98th percentile sample along all 3 axes so a few sparse background outliers
        // inside a city cell cannot distort axis choice or collapse the city into one sub-cell!
        // Clamping outliers into boundary buckets 0 and n-1 keeps all interior wall planes exact.
        auto coord_of = [](const Point& p, uint8_t a) { return a == 0 ? p.x : (a == 1 ? p.y : p.z); };
        double tlo[3] = {bb.lo[0], bb.lo[1], bb.lo[2]};
        double thi[3] = {bb.hi[0], bb.hi[1], bb.hi[2]};
        if (cnt >= 256) {
            constexpr uint32_t S = 256;
            double samp[3][S];
            uint32_t stride = cnt / S;
            for (uint32_t i = 0; i < S; i++) {
                const Point& p = points[items[begin + i * stride].orig];
                samp[0][i] = p.x; samp[1][i] = p.y; samp[2][i] = p.z;
            }
            for (int a = 0; a < 3; a++) {
                std::sort(samp[a], samp[a] + S);
                if (samp[a][S - 5] > samp[a][4]) {
                    tlo[a] = samp[a][4];
                    thi[a] = samp[a][S - 5];
                }
            }
        }
        double spans[3] = {thi[0] - tlo[0], thi[1] - tlo[1], thi[2] - tlo[2]};
        uint8_t ord[3] = {0, 1, 2};
        if (spans[ord[1]] > spans[ord[0]]) std::swap(ord[0], ord[1]);
        if (spans[ord[2]] > spans[ord[1]]) std::swap(ord[1], ord[2]);
        if (spans[ord[1]] > spans[ord[0]]) std::swap(ord[0], ord[1]);
        uint8_t a0 = ord[0], a1 = ord[1];

        double lo0 = tlo[a0], hi0 = thi[a0];
        double lo1 = tlo[a1], hi1 = thi[a1];
        double cspan0 = hi0 - lo0;
        double cspan1 = hi1 - lo1;

        uint16_t nx, ny;
        if (cspan0 <= 0.0) {
            return UINT32_MAX;
        } else if (cspan1 <= 0.03 * cspan0) {
            uint32_t m = std::clamp(cnt / 18u, 4u, 2048u);
            nx = static_cast<uint16_t>(m);
            ny = 1;
        } else {
            double ratio = std::clamp(cspan0 / cspan1, 1.0, 8.0);
            double total = std::max(16.0, static_cast<double>(cnt) / 18.0);
            uint32_t my = std::clamp(static_cast<uint32_t>(std::sqrt(total / ratio)), 4u, 64u);
            uint32_t mx = std::clamp(static_cast<uint32_t>(my * ratio), 4u, 64u);
            nx = static_cast<uint16_t>(mx);
            ny = static_cast<uint16_t>(my);
        }

        double step0 = cspan0 / nx, inv0 = 1.0 / step0;
        double step1 = ny > 1 ? (cspan1 / ny) : 1.0, inv1 = ny > 1 ? (1.0 / step1) : 0.0;

        uint32_t total_sc = static_cast<uint32_t>(nx) * ny;
        std::vector<uint32_t> sc_cnt(total_sc, 0);
        std::vector<uint32_t> sc_id(cnt);
        for (uint32_t i = 0; i < cnt; i++) {
            const Point& p = points[items[begin + i].orig];
            int sx = static_cast<int>(std::floor((coord_of(p, a0) - lo0) * inv0));
            sx = std::clamp(sx, 0, static_cast<int>(nx) - 1);
            int sy = ny > 1 ? std::clamp(static_cast<int>(std::floor((coord_of(p, a1) - lo1) * inv1)), 0, static_cast<int>(ny) - 1) : 0;
            uint32_t id = static_cast<uint32_t>(sy) * nx + static_cast<uint32_t>(sx);
            sc_id[i] = id;
            sc_cnt[id]++;
        }

        std::vector<uint32_t> sc_off(total_sc + 1, 0);
        for (uint32_t c = 0; c < total_sc; c++) sc_off[c + 1] = sc_off[c] + sc_cnt[c];
        std::vector<BuildItem> tmp(cnt);
        std::vector<uint32_t> wp(sc_off.begin(), sc_off.begin() + total_sc);
        for (uint32_t i = 0; i < cnt; i++) tmp[wp[sc_id[i]]++] = items[begin + i];
        std::memcpy(items + begin, tmp.data(), sizeof(BuildItem) * cnt);

        uint32_t cells_off = static_cast<uint32_t>(subgrid_cells.size());
        subgrid_cells.resize(cells_off + total_sc, 0xFFFFFFFFu);

        uint32_t leaf_start = static_cast<uint32_t>(leaves.size());
        for (uint32_t c = 0; c < total_sc; c++) {
            uint32_t cc = sc_cnt[c];
            if (cc == 0) continue;
            uint32_t sb = begin + sc_off[c];
            BBox sbb;
            if (cc <= LEAF) {
                uint32_t lidx = make_leaf(sb, sb + cc, sbb);
                subgrid_cells[cells_off + c] = lidx;
            } else {
                uint32_t nidx = build_cell_tree(sb, sb + cc, sbb);
                subgrid_cells[cells_off + c] = 0x80000000u | nidx;
            }
        }
        uint32_t leaf_end = static_cast<uint32_t>(leaves.size());
        uint32_t nl = leaf_end - leaf_start;
        uint32_t fb_root;
        if (nl == 1) {
            fb_root = 0x80000000u | leaf_start; // single leaf marker
        } else {
            std::vector<LeafRef> lrefs(nl);
            for (uint32_t i = 0; i < nl; i++) {
                uint32_t lidx = leaf_start + i;
                const BBox& lbb = leaf_bbs[lidx];
                lrefs[i] = {static_cast<float>(0.5 * (lbb.lo[0] + lbb.hi[0])),
                            static_cast<float>(0.5 * (lbb.lo[1] + lbb.hi[1])),
                            static_cast<float>(0.5 * (lbb.lo[2] + lbb.hi[2])), lidx};
            }
            BBox fbb;
            fb_root = build_over_leaves(lrefs.data(), 0, nl, fbb);
        }

        uint32_t sg_idx = static_cast<uint32_t>(subgrids.size());
        subgrids.push_back({lo0, step0, inv0, lo1, step1, inv1, cells_off, fb_root, nx, ny, a0, a1});
        return sg_idx;
    }
};

struct Frame {
    float32x4_t lb0;
    float32x4_t lb1;
    uint32_t alive;
    uint32_t node_idx;
};

static inline void compute_node8_lb(const Node8& node,
                                    float32x4_t qdx, float32x4_t qux,
                                    float32x4_t qdy, float32x4_t quy,
                                    float32x4_t qdz, float32x4_t quz,
                                    float32x4_t& lb0, float32x4_t& lb1) {
    const float32x4_t zero = vdupq_n_f32(0.0f);
    const float32x4_t shave = vdupq_n_f32(1.0f - 1e-5f);

    float32x4_t dx0 = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(node.lo[0]), qux),
                                          vsubq_f32(qdx, vld1q_f32(node.hi[0]))), zero);
    float32x4_t dy0 = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(node.lo[1]), quy),
                                          vsubq_f32(qdy, vld1q_f32(node.hi[1]))), zero);
    float32x4_t dz0 = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(node.lo[2]), quz),
                                          vsubq_f32(qdz, vld1q_f32(node.hi[2]))), zero);
    lb0 = vmulq_f32(vfmaq_f32(vfmaq_f32(vmulq_f32(dx0, dx0), dy0, dy0), dz0, dz0), shave);

    float32x4_t dx1 = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(node.lo[0] + 4), qux),
                                          vsubq_f32(qdx, vld1q_f32(node.hi[0] + 4))), zero);
    float32x4_t dy1 = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(node.lo[1] + 4), quy),
                                          vsubq_f32(qdy, vld1q_f32(node.hi[1] + 4))), zero);
    float32x4_t dz1 = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(node.lo[2] + 4), quz),
                                          vsubq_f32(qdz, vld1q_f32(node.hi[2] + 4))), zero);
    lb1 = vmulq_f32(vfmaq_f32(vfmaq_f32(vmulq_f32(dx1, dx1), dy1, dy1), dz1, dz1), shave);
}

static inline uint32_t mask8_le_reg(float32x4_t lb0, float32x4_t lb1, float limit) {
    float32x4_t vlim = vdupq_n_f32(limit);
    static constexpr uint32_t bits0[4] = {1, 2, 4, 8};
    static constexpr uint32_t bits1[4] = {16, 32, 64, 128};
    uint32x4_t m0 = vandq_u32(vcleq_f32(lb0, vlim), vld1q_u32(bits0));
    uint32x4_t m1 = vandq_u32(vcleq_f32(lb1, vlim), vld1q_u32(bits1));
    return vaddvq_u32(vorrq_u32(m0, m1));
}

static inline void kill_lane(float32x4_t& lb0, float32x4_t& lb1, uint32_t c) {
    static constexpr uint32_t lane_mask[8][4] = {
        {0xFFFFFFFFu, 0, 0, 0}, {0, 0xFFFFFFFFu, 0, 0}, {0, 0, 0xFFFFFFFFu, 0}, {0, 0, 0, 0xFFFFFFFFu},
        {0xFFFFFFFFu, 0, 0, 0}, {0, 0xFFFFFFFFu, 0, 0}, {0, 0, 0xFFFFFFFFu, 0}, {0, 0, 0, 0xFFFFFFFFu}
    };
    float32x4_t vinf = vdupq_n_f32(INFINITY);
    if (c < 4) lb0 = vbslq_f32(vld1q_u32(lane_mask[c]), vinf, lb0);
    else lb1 = vbslq_f32(vld1q_u32(lane_mask[c]), vinf, lb1);
}

static inline uint32_t nearest8_reg(float32x4_t lb0, float32x4_t lb1, uint32_t alive) {
    float m = vminvq_f32(vminq_f32(lb0, lb1));
    return static_cast<uint32_t>(__builtin_ctz(mask8_le_reg(lb0, lb1, m) & alive));
}

static inline uint32_t mask16_le(const float* d2, float limit) {
    const float32x4_t lim = vdupq_n_f32(limit);
    static constexpr uint8_t bit[16] = {1,2,4,8,16,32,64,128, 1,2,4,8,16,32,64,128};
    const uint8x16_t w = vld1q_u8(bit);
    float32x4x4_t v = vld1q_f32_x4(d2);
    uint16x8_t a = vuzp1q_u16(vreinterpretq_u16_u32(vcleq_f32(v.val[0], lim)),
                              vreinterpretq_u16_u32(vcleq_f32(v.val[1], lim)));
    uint16x8_t b = vuzp1q_u16(vreinterpretq_u16_u32(vcleq_f32(v.val[2], lim)),
                              vreinterpretq_u16_u32(vcleq_f32(v.val[3], lim)));
    uint8x16_t m = vandq_u8(vuzp1q_u8(vreinterpretq_u8_u16(a), vreinterpretq_u8_u16(b)), w);
    return static_cast<uint32_t>(vaddv_u8(vget_low_u8(m))) |
           (static_cast<uint32_t>(vaddv_u8(vget_high_u8(m))) << 8);
}

static inline uint32_t mask32_le(const float* d2, float limit) {
    return mask16_le(d2, limit) | (mask16_le(d2 + 16, limit) << 16);
}

static inline void cas64(uint64_t* a, int i, int j) {
    uint64_t x = a[i], y = a[j];
    a[i] = x < y ? x : y;
    a[j] = x < y ? y : x;
}

static inline void sort10_u64(uint64_t a[10]) {
    cas64(a, 0, 5); cas64(a, 1, 6); cas64(a, 2, 7); cas64(a, 3, 8); cas64(a, 4, 9);
    cas64(a, 0, 3); cas64(a, 5, 8); cas64(a, 1, 4); cas64(a, 6, 9);
    cas64(a, 0, 2); cas64(a, 3, 6); cas64(a, 7, 9);
    cas64(a, 0, 1); cas64(a, 2, 4); cas64(a, 5, 7); cas64(a, 8, 9);
    cas64(a, 1, 2); cas64(a, 3, 5); cas64(a, 4, 6); cas64(a, 7, 8);
    cas64(a, 1, 3); cas64(a, 4, 7); cas64(a, 2, 5); cas64(a, 6, 8);
    cas64(a, 2, 3); cas64(a, 4, 5); cas64(a, 6, 7);
    cas64(a, 3, 4); cas64(a, 5, 6);
}

[[gnu::noinline]] static void nearest_exact_fallback(const Index* ix, const Point& q, float init_limit, uint32_t out[10]) {
    double best_d[10];
    uint32_t best_id[10];
    for (int i = 0; i < 10; i++) { best_d[i] = INFINITY; best_id[i] = UINT32_MAX; }
    double tau = INFINITY;
    uint32_t max_id = UINT32_MAX;
    int max_idx = 0;
    float limit_f = init_limit;

    auto push = [&](double d, uint32_t id) {
        if (d < tau || (d == tau && id < max_id)) {
            best_d[max_idx] = d;
            best_id[max_idx] = id;
            double md = best_d[0]; uint32_t mid = best_id[0]; int mi = 0;
            for (int k = 1; k < 10; k++) {
                if (best_d[k] > md || (best_d[k] == md && best_id[k] > mid)) {
                    md = best_d[k]; mid = best_id[k]; mi = k;
                }
            }
            tau = md; max_id = mid; max_idx = mi;
            if (!std::isinf(tau)) {
                float f = static_cast<float>(tau);
                float uf = f + (std::fabs(f) * 1.2e-7f + 1e-37f);
                if (uf < limit_f) limit_f = uf;
            }
        }
    };

    auto scan_exact = [&](uint32_t leaf_idx) {
        const HotLeaf& leaf = ix->leaves[leaf_idx];
        uint32_t base = leaf.base_pt, cnt = leaf.count;
        for (uint32_t i = 0; i < cnt; i++) {
            double d = dist2(q, ix->points[ix->leaf_orig[base + i]]);
            if (d <= tau) push(d, ix->leaf_ids[base + i]);
        }
    };

    if (ix->global_root == UINT32_MAX) {
        scan_exact(0);
    } else {
        const float qfx = static_cast<float>(q.x), qfy = static_cast<float>(q.y), qfz = static_cast<float>(q.z);
        const float ex = std::fabs(qfx) * 1.2e-7f + 1e-37f;
        const float ey = std::fabs(qfy) * 1.2e-7f + 1e-37f;
        const float ez = std::fabs(qfz) * 1.2e-7f + 1e-37f;
        const float32x4_t qdx = vdupq_n_f32(qfx - ex), qux = vdupq_n_f32(qfx + ex);
        const float32x4_t qdy = vdupq_n_f32(qfy - ey), quy = vdupq_n_f32(qfy + ey);
        const float32x4_t qdz = vdupq_n_f32(qfz - ez), quz = vdupq_n_f32(qfz + ez);

        Frame stack[32];
        int lvl = 0;
        stack[0].node_idx = ix->global_root;
        compute_node8_lb(ix->nodes[ix->global_root], qdx, qux, qdy, quy, qdz, quz, stack[0].lb0, stack[0].lb1);
        stack[0].alive = (1u << ix->nodes[ix->global_root].count) - 1u;

        while (lvl >= 0) {
            Frame& f = stack[lvl];
            f.alive &= mask8_le_reg(f.lb0, f.lb1, limit_f);
            if (!f.alive) { lvl--; continue; }
            uint32_t c = nearest8_reg(f.lb0, f.lb1, f.alive);
            f.alive &= ~(1u << c);
            kill_lane(f.lb0, f.lb1, c);

            const Node8& node = ix->nodes[f.node_idx];
            uint32_t child = node.child[c];
            if (node.is_leaf_mask & (1u << c)) {
                scan_exact(child);
            } else {
                lvl++;
                stack[lvl].node_idx = child;
                compute_node8_lb(ix->nodes[child], qdx, qux, qdy, quy, qdz, quz, stack[lvl].lb0, stack[lvl].lb1);
                stack[lvl].alive = (1u << ix->nodes[child].count) - 1u;
            }
        }
    }

    for (int i = 1; i < 10; i++) {
        double kd = best_d[i]; uint32_t kid = best_id[i];
        int j = i - 1;
        while (j >= 0 && (best_d[j] > kd || (best_d[j] == kd && best_id[j] > kid))) {
            best_d[j + 1] = best_d[j]; best_id[j + 1] = best_id[j]; j--;
        }
        best_d[j + 1] = kd; best_id[j + 1] = kid;
    }
    for (int i = 0; i < 10; i++) out[i] = best_id[i];
}

constexpr float C_REL = 2.1e-4f;
constexpr float INV_C = 5.1e3f;
constexpr float UP_MULT = 1.0f + C_REL;
constexpr float DN_MULT = 1.0f - C_REL;
constexpr float INV_DN = 1.0f / (1.0f - C_REL);

struct SearchState {
    uint64_t best[10];
    uint64_t tau_key;
    float tau_f;
    float max_eabs;
    float node_limit;
    float min_evicted_d2;
    int max_idx;
    int filled;

    inline void reset() {
        tau_key = 0x7F800000FFFFFFFFULL;
        tau_f = INFINITY;
        max_eabs = 0.0f;
        // Missing grid neighbors have infinite bounds. Keep the cutoff finite even before ten hits.
        node_limit = std::numeric_limits<float>::max();
        min_evicted_d2 = INFINITY;
        max_idx = 0;
        filled = 0;
    }

    inline void update_limits() {
        tau_f = u32_to_f32(static_cast<uint32_t>(tau_key >> 32));
        node_limit = std::min(std::numeric_limits<float>::max(), tau_f * UP_MULT + max_eabs);
    }
};

static inline void scan_hot_leaf(const Index* ix, uint32_t leaf_idx,
                                 double qx, double qy, double qz, SearchState& st) {
    const HotLeaf& leaf = ix->leaves[leaf_idx];
    const float tx = static_cast<float>(qx - leaf.lo[0]);
    const float ty = static_cast<float>(qy - leaf.lo[1]);
    const float tz = static_cast<float>(qz - leaf.lo[2]);
    const float sx = leaf.s[0], sy = leaf.s[1], sz = leaf.s[2];

    const float t_err = (std::fabs(tx) + std::fabs(ty) + std::fabs(tz)) * 2e-7f;
    const float H = leaf.h_bound + t_err + 1e-12f;
    const float eabs = H * H * INV_C + 1e-30f;

    const float32x4_t vtx = vdupq_n_f32(tx), vty = vdupq_n_f32(ty), vtz = vdupq_n_f32(tz);
    const float32x4_t vsx = vdupq_n_f32(sx), vsy = vdupq_n_f32(sy), vsz = vdupq_n_f32(sz);
    alignas(64) float d2[LEAF];

    if (__builtin_expect(st.filled == 10, 1)) {
        const float leaf_limit = (st.node_limit + eabs) * INV_DN;
        const float32x4_t vlim = vdupq_n_f32(leaf_limit);
        uint32x4_t any = vdupq_n_u32(0);

        for (uint32_t i = 0; i < LEAF; i += 8) {
            uint16x8_t qxv = vld1q_u16(leaf.qx + i);
            uint16x8_t qyv = vld1q_u16(leaf.qy + i);
            uint16x8_t qzv = vld1q_u16(leaf.qz + i);

            float32x4_t dx0 = vfmsq_f32(vtx, vcvtq_f32_u32(vmovl_u16(vget_low_u16(qxv))), vsx);
            float32x4_t dy0 = vfmsq_f32(vty, vcvtq_f32_u32(vmovl_u16(vget_low_u16(qyv))), vsy);
            float32x4_t dz0 = vfmsq_f32(vtz, vcvtq_f32_u32(vmovl_u16(vget_low_u16(qzv))), vsz);
            float32x4_t s0 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx0, dx0), dy0, dy0), dz0, dz0);
            vst1q_f32(d2 + i, s0);

            float32x4_t dx1 = vfmsq_f32(vtx, vcvtq_f32_u32(vmovl_high_u16(qxv)), vsx);
            float32x4_t dy1 = vfmsq_f32(vty, vcvtq_f32_u32(vmovl_high_u16(qyv)), vsy);
            float32x4_t dz1 = vfmsq_f32(vtz, vcvtq_f32_u32(vmovl_high_u16(qzv)), vsz);
            float32x4_t s1 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx1, dx1), dy1, dy1), dz1, dz1);
            vst1q_f32(d2 + i + 4, s1);

            any = vorrq_u32(any, vorrq_u32(vcleq_f32(s0, vlim), vcleq_f32(s1, vlim)));
        }
        if (__builtin_expect(vmaxvq_u32(any) == 0, 1)) return;

        bool dirty = false;
        if (eabs > st.max_eabs) { st.max_eabs = eabs; dirty = true; }
        uint32_t valid = leaf.count == 32 ? 0xFFFFFFFFu : ((1u << leaf.count) - 1u);
        uint32_t m = mask32_le(d2, leaf_limit) & valid;
        const uint32_t base = leaf.base_pt;

        while (m) {
            uint32_t i = static_cast<uint32_t>(__builtin_ctz(m));
            m &= m - 1;
            float di2 = d2[i];
            uint64_t key = (static_cast<uint64_t>(f32_to_u32(di2)) << 32) | (base + i);
            if (key < st.tau_key) {
                float ev = u32_to_f32(static_cast<uint32_t>(st.best[st.max_idx] >> 32));
                if (ev < st.min_evicted_d2) st.min_evicted_d2 = ev;
                st.best[st.max_idx] = key;
                uint64_t mx = st.best[0]; int mi = 0;
                for (int k = 1; k < 10; k++) {
                    if (st.best[k] > mx) { mx = st.best[k]; mi = k; }
                }
                st.tau_key = mx; st.max_idx = mi;
                dirty = true;
            } else if (di2 < st.min_evicted_d2) {
                st.min_evicted_d2 = di2;
            }
        }
        if (dirty) st.update_limits();
        return;
    }

    // Initial fill path (filled < 10): prefetch leaf_ids for winning IDs!
    __builtin_prefetch(&ix->leaf_ids[leaf.base_pt], 0, 1);
    if (eabs > st.max_eabs) st.max_eabs = eabs;
    float32x4_t vmin_v = vdupq_n_f32(INFINITY);
    float32x4_t vmax_v = vdupq_n_f32(0.0f);
    for (uint32_t i = 0; i < LEAF; i += 8) {
        uint16x8_t qxv = vld1q_u16(leaf.qx + i);
        uint16x8_t qyv = vld1q_u16(leaf.qy + i);
        uint16x8_t qzv = vld1q_u16(leaf.qz + i);

        float32x4_t dx0 = vfmsq_f32(vtx, vcvtq_f32_u32(vmovl_u16(vget_low_u16(qxv))), vsx);
        float32x4_t dy0 = vfmsq_f32(vty, vcvtq_f32_u32(vmovl_u16(vget_low_u16(qyv))), vsy);
        float32x4_t dz0 = vfmsq_f32(vtz, vcvtq_f32_u32(vmovl_u16(vget_low_u16(qzv))), vsz);
        float32x4_t s0 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx0, dx0), dy0, dy0), dz0, dz0);
        vst1q_f32(d2 + i, s0);

        float32x4_t dx1 = vfmsq_f32(vtx, vcvtq_f32_u32(vmovl_high_u16(qxv)), vsx);
        float32x4_t dy1 = vfmsq_f32(vty, vcvtq_f32_u32(vmovl_high_u16(qyv)), vsy);
        float32x4_t dz1 = vfmsq_f32(vtz, vcvtq_f32_u32(vmovl_high_u16(qzv)), vsz);
        float32x4_t s1 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx1, dx1), dy1, dy1), dz1, dz1);
        vst1q_f32(d2 + i + 4, s1);

        vmin_v = vminq_f32(vmin_v, vminq_f32(s0, s1));
        vmax_v = vmaxq_f32(vmax_v, vmaxq_f32(s0, s1));
    }

    uint32_t valid = leaf.count == 32 ? 0xFFFFFFFFu : ((1u << leaf.count) - 1u);
    uint32_t m = valid;
    if (st.filled == 0 && leaf.count > 14) {
        float lo = vminvq_f32(vmin_v);
        float hi = vmaxvq_f32(vmax_v);
        float c1 = lo + (hi - lo) * 0.35f;
        uint32_t m1 = mask32_le(d2, c1) & valid;
        int p1 = __builtin_popcount(m1);
        if (p1 >= 12) {
            if (p1 > 16) {
                float c1b = lo + (c1 - lo) * (12.5f / static_cast<float>(p1));
                uint32_t m1b = mask32_le(d2, c1b) & valid;
                if (__builtin_popcount(m1b) >= 12) { m1 = m1b; c1 = c1b; }
            }
            m = m1;
            if (c1 < st.min_evicted_d2) st.min_evicted_d2 = c1;
        } else {
            float c2 = lo + (hi - lo) * 0.68f;
            uint32_t m2 = mask32_le(d2, c2) & valid;
            if (__builtin_popcount(m2) >= 12) {
                m = m2;
                if (c2 < st.min_evicted_d2) st.min_evicted_d2 = c2;
            }
        }
    }

    const uint32_t base = leaf.base_pt;
    while (m) {
        uint32_t i = static_cast<uint32_t>(__builtin_ctz(m));
        m &= m - 1;
        float di2 = d2[i];
        uint64_t key = (static_cast<uint64_t>(f32_to_u32(di2)) << 32) | (base + i);
        if (st.filled < 10) {
            st.best[st.filled++] = key;
            if (st.filled == 10) {
                uint64_t mx = st.best[0]; int mi = 0;
                for (int k = 1; k < 10; k++) {
                    if (st.best[k] > mx) { mx = st.best[k]; mi = k; }
                }
                st.tau_key = mx; st.max_idx = mi;
            }
        } else if (key < st.tau_key) {
            float ev = u32_to_f32(static_cast<uint32_t>(st.best[st.max_idx] >> 32));
            if (ev < st.min_evicted_d2) st.min_evicted_d2 = ev;
            st.best[st.max_idx] = key;
            uint64_t mx = st.best[0]; int mi = 0;
            for (int k = 1; k < 10; k++) {
                if (st.best[k] > mx) { mx = st.best[k]; mi = k; }
            }
            st.tau_key = mx; st.max_idx = mi;
        } else if (di2 < st.min_evicted_d2) {
            st.min_evicted_d2 = di2;
        }
    }
    if (st.filled == 10) st.update_limits();
}

static inline void search_tree_hot(const Index* ix, uint32_t root_node,
                                   double qx, double qy, double qz,
                                   float32x4_t qdx, float32x4_t qux,
                                   float32x4_t qdy, float32x4_t quy,
                                   float32x4_t qdz, float32x4_t quz,
                                   SearchState& st) {
    Frame stack[32];
    int lvl = 0;
    stack[0].node_idx = root_node;
    compute_node8_lb(ix->nodes[root_node], qdx, qux, qdy, quy, qdz, quz, stack[0].lb0, stack[0].lb1);
    stack[0].alive = (1u << ix->nodes[root_node].count) - 1u;

    while (lvl >= 0) {
        Frame& f = stack[lvl];
        f.alive &= mask8_le_reg(f.lb0, f.lb1, st.node_limit);
        if (!f.alive) { lvl--; continue; }
        uint32_t c = nearest8_reg(f.lb0, f.lb1, f.alive);
        f.alive &= ~(1u << c);
        kill_lane(f.lb0, f.lb1, c);

        const Node8& node = ix->nodes[f.node_idx];
        uint32_t child = node.child[c];
        if (node.is_leaf_mask & (1u << c)) {
            if (f.alive) {
                uint32_t c2 = nearest8_reg(f.lb0, f.lb1, f.alive);
                if (node.is_leaf_mask & (1u << c2)) {
                    __builtin_prefetch(&ix->leaves[node.child[c2]], 0, 1);
                }
            }
            scan_hot_leaf(ix, child, qx, qy, qz, st);
        } else {
            lvl++;
            stack[lvl].node_idx = child;
            compute_node8_lb(ix->nodes[child], qdx, qux, qdy, quy, qdz, quz, stack[lvl].lb0, stack[lvl].lb1);
            stack[lvl].alive = (1u << ix->nodes[child].count) - 1u;
        }
    }
}

static inline void visit_subcell(const Index* ix, uint32_t entry,
                                 double qx, double qy, double qz,
                                 float32x4_t qdx, float32x4_t qux,
                                 float32x4_t qdy, float32x4_t quy,
                                 float32x4_t qdz, float32x4_t quz,
                                 SearchState& st) {
    if (entry == 0xFFFFFFFFu) return;
    if ((entry & 0x80000000u) == 0) {
        scan_hot_leaf(ix, entry, qx, qy, qz, st);
    } else {
        search_tree_hot(ix, entry & 0x7FFFFFFFu, qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
    }
}

static inline void visit_subgrid_fallback(const Index* ix, const SubGrid& sg,
                                          double qx, double qy, double qz,
                                          float32x4_t qdx, float32x4_t qux,
                                          float32x4_t qdy, float32x4_t quy,
                                          float32x4_t qdz, float32x4_t quz,
                                          SearchState& st) {
    if (sg.fallback_root & 0x80000000u) {
        scan_hot_leaf(ix, sg.fallback_root & 0x7FFFFFFFu, qx, qy, qz, st);
    } else {
        search_tree_hot(ix, sg.fallback_root, qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
    }
}

// O(1) 2nd-level SubGrid lookup for dense home cells (urban cities & roads!).
static inline void visit_subgrid_home(const Index* ix, uint32_t sg_idx,
                                      double qx, double qy, double qz,
                                      float32x4_t qdx, float32x4_t qux,
                                      float32x4_t qdy, float32x4_t quy,
                                      float32x4_t qdz, float32x4_t quz,
                                      SearchState& st) {
    const SubGrid& sg = ix->subgrids[sg_idx];
    const double q[3] = {qx, qy, qz};
    const double q0 = q[sg.a0];
    const double q1 = q[sg.a1];
    const int nx = sg.nx, ny = sg.ny;
    const uint32_t* cells = ix->subgrid_cells + sg.cells_off;

    int sx = static_cast<int>(std::floor((q0 - sg.lo0) * sg.inv_step0));
    int sy = ny > 1 ? static_cast<int>(std::floor((q1 - sg.lo1) * sg.inv_step1)) : 0;
    sx = std::clamp(sx, 0, nx - 1);
    sy = std::clamp(sy, 0, ny - 1);

    auto sq_pos = [](double v) { return v > 0.0 ? (v * v * (1.0 - 1e-11)) : 0.0; };
    const double dl = sx > 0 ? sq_pos(q0 - (sg.lo0 + sx * sg.step0)) : INFINITY;
    const double dr = sx + 1 < nx ? sq_pos((sg.lo0 + (sx + 1) * sg.step0) - q0) : INFINITY;

    if (ny == 1) {
        // 1D fast path (roads!): direct bucket + at most 1-2 adjacent buckets!
        visit_subcell(ix, cells[sx], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
        if (st.filled == 10 && static_cast<double>(st.node_limit) < dl && static_cast<double>(st.node_limit) < dr) {
            return;
        }
        if (dl < dr) {
            if (sx > 0 && dl <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[sx - 1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
            if (sx + 1 < nx && dr <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[sx + 1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
        } else {
            if (sx + 1 < nx && dr <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[sx + 1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
            if (sx > 0 && dl <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[sx - 1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
        }
        const double ol = sx > 1 ? sq_pos(q0 - (sg.lo0 + (sx - 1) * sg.step0)) : INFINITY;
        const double or_ = sx + 2 < nx ? sq_pos((sg.lo0 + (sx + 2) * sg.step0) - q0) : INFINITY;
        if (st.filled == 10 && static_cast<double>(st.node_limit) < ol && static_cast<double>(st.node_limit) < or_) {
            return;
        }
        st.reset();
        visit_subgrid_fallback(ix, sg, qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
        return;
    }

    // 2D fast path (urban cities!): direct 2D sub-cell + nearest-first 3x3!
    const double db = sy > 0 ? sq_pos(q1 - (sg.lo1 + sy * sg.step1)) : INFINITY;
    const double dt = sy + 1 < ny ? sq_pos((sg.lo1 + (sy + 1) * sg.step1) - q1) : INFINITY;
    const int row = sy * nx;

    visit_subcell(ix, cells[row + sx], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
    if (st.filled == 10) {
        double lim = static_cast<double>(st.node_limit);
        if (lim < dl && lim < dr && lim < db && lim < dt) return;
    }

    const int h1_ok = (dl < dr) ? (sx > 0) : (sx + 1 < nx);
    const int h2_ok = (dl < dr) ? (sx + 1 < nx) : (sx > 0);
    const int h1 = (dl < dr) ? (row + sx - 1) : (row + sx + 1);
    const int h2 = (dl < dr) ? (row + sx + 1) : (row + sx - 1);
    const double dh1 = (dl < dr) ? dl : dr;
    const double dh2 = (dl < dr) ? dr : dl;
    const int v1_ok = (db < dt) ? (sy > 0) : (sy + 1 < ny);
    const int v2_ok = (db < dt) ? (sy + 1 < ny) : (sy > 0);
    const int v1 = (db < dt) ? (row - nx + sx) : (row + nx + sx);
    const int v2 = (db < dt) ? (row + nx + sx) : (row - nx + sx);
    const double dv1 = (db < dt) ? db : dt;
    const double dv2 = (db < dt) ? dt : db;

    if (dh1 < dv1) {
        if (h1_ok && dh1 <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[h1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
        if (v1_ok && dv1 <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[v1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
    } else {
        if (v1_ok && dv1 <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[v1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
        if (h1_ok && dh1 <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[h1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
    }
    if (h2_ok && dh2 <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[h2], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
    if (v2_ok && dv2 <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[v2], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);

    if (sx > 0 && sy > 0 && dl + db <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[row - nx + sx - 1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
    if (sx + 1 < nx && sy > 0 && dr + db <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[row - nx + sx + 1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
    if (sx > 0 && sy + 1 < ny && dl + dt <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[row + nx + sx - 1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
    if (sx + 1 < nx && sy + 1 < ny && dr + dt <= static_cast<double>(st.node_limit)) visit_subcell(ix, cells[row + nx + sx + 1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);

    if (st.filled == 10) {
        double lim = static_cast<double>(st.node_limit);
        const double ol = sx > 1 ? sq_pos(q0 - (sg.lo0 + (sx - 1) * sg.step0)) : INFINITY;
        const double or_ = sx + 2 < nx ? sq_pos((sg.lo0 + (sx + 2) * sg.step0) - q0) : INFINITY;
        const double ob = sy > 1 ? sq_pos(q1 - (sg.lo1 + (sy - 1) * sg.step1)) : INFINITY;
        const double ot = sy + 2 < ny ? sq_pos((sg.lo1 + (sy + 2) * sg.step1) - q1) : INFINITY;
        if (lim < ol && lim < or_ && lim < ob && lim < ot) return;
    }

    st.reset();
    visit_subgrid_fallback(ix, sg, qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
}

static inline void visit_grid_cell(const Index* ix, const GridCell& cell,
                                   double qx, double qy, double qz,
                                   float32x4_t qdx, float32x4_t qux,
                                   float32x4_t qdy, float32x4_t quy,
                                   float32x4_t qdz, float32x4_t quz,
                                   SearchState& st) {
    uint32_t kind = cell.kind_and_border >> 30;
    if (kind == 0) return;
    if (__builtin_expect(kind == 1, 1)) {
        scan_hot_leaf(ix, cell.ref, qx, qy, qz, st);
    } else if (kind == 2) {
        search_tree_hot(ix, cell.ref, qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
    } else {
        if (st.filled == 0) {
            visit_subgrid_home(ix, cell.ref, qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
        } else {
            visit_subgrid_fallback(ix, ix->subgrids[cell.ref], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
        }
    }
}

static inline void prefetch_grid_cell(const Index* ix, const GridCell& cell) {
    uint32_t kind = cell.kind_and_border >> 30;
    if (kind == 1) __builtin_prefetch(&ix->leaves[cell.ref], 0, 1);
    else if (kind == 2) __builtin_prefetch(&ix->nodes[cell.ref], 0, 2);
    else if (kind == 3) __builtin_prefetch(&ix->subgrids[cell.ref], 0, 2);
}

static inline void finalize_or_fallback(const Index* ix, const Point& q, SearchState& st, uint32_t out[10]) {
    sort10_u64(st.best);
    float d[10];
    for (int i = 0; i < 10; i++) d[i] = u32_to_f32(static_cast<uint32_t>(st.best[i] >> 32));

    if (__builtin_expect(d[9] * UP_MULT + st.max_eabs < st.min_evicted_d2 * DN_MULT - st.max_eabs, 1)) {
        bool ordered = true;
        for (int i = 0; i < 9; i++) {
            if (d[i] * UP_MULT + st.max_eabs >= d[i + 1] * DN_MULT - st.max_eabs) {
                ordered = false;
                break;
            }
        }
        if (__builtin_expect(ordered, 1)) {
            for (int i = 0; i < 10; i++) out[i] = ix->leaf_ids[static_cast<uint32_t>(st.best[i])];
            return;
        }
        double ed[10];
        uint32_t eid[10];
        for (int i = 0; i < 10; i++) {
            uint32_t pt = static_cast<uint32_t>(st.best[i]);
            ed[i] = dist2(q, ix->points[ix->leaf_orig[pt]]);
            eid[i] = ix->leaf_ids[pt];
        }
        for (int i = 1; i < 10; i++) {
            double kd = ed[i]; uint32_t kid = eid[i];
            int j = i - 1;
            while (j >= 0 && (ed[j] > kd || (ed[j] == kd && eid[j] > kid))) {
                ed[j + 1] = ed[j]; eid[j + 1] = eid[j]; j--;
            }
            ed[j + 1] = kd; eid[j + 1] = kid;
        }
        for (int i = 0; i < 10; i++) out[i] = eid[i];
        return;
    }

    nearest_exact_fallback(ix, q, st.node_limit, out);
}

} // namespace

extern "C" void* build(const Point* points, size_t n) {
    auto* ix = new Index{};
    ix->points = points;

    uint32_t G = static_cast<uint32_t>(std::sqrt(static_cast<double>(n) / 130.0));
    G = std::clamp(G, 4u, 96u);
    ix->G = G;
    ix->half_G = 0.5 * static_cast<double>(G);
    ix->border_safe_r2 = 0.50 / (static_cast<double>(G) * static_cast<double>(G));

    const uint32_t num_cells = 6u * G * G;
    ix->grid = static_cast<GridCell*>(alloc_aligned(128, sizeof(GridCell) * num_cells));
    ix->wall_c = static_cast<double*>(alloc_aligned(64, sizeof(double) * (G + 1)));
    ix->wall_inv_norm2 = static_cast<double*>(alloc_aligned(64, sizeof(double) * (G + 1)));
    for (uint32_t i = 0; i <= G; i++) {
        double c = -1.0 + 2.0 * static_cast<double>(i) / static_cast<double>(G);
        ix->wall_c[i] = c;
        ix->wall_inv_norm2[i] = (1.0 - 1e-11) / (1.0 + c * c);
    }

    std::vector<uint32_t> cell_counts(num_cells, 0);
    std::vector<uint32_t> pt_cell(n);
    for (size_t i = 0; i < n; i++) {
        uint32_t face, gx, gy;
        double w, a, b;
        cube_project(points[i].x, points[i].y, points[i].z, G, ix->half_G, face, gx, gy, w, a, b);
        uint32_t cid = (face * G + gy) * G + gx;
        pt_cell[i] = cid;
        cell_counts[cid]++;
    }

    std::vector<uint32_t> cell_off(num_cells + 1, 0);
    for (uint32_t c = 0; c < num_cells; c++) cell_off[c + 1] = cell_off[c] + cell_counts[c];

    std::vector<BuildItem> items(n);
    std::vector<uint32_t> write_pos(cell_off.begin(), cell_off.begin() + num_cells);
    for (size_t i = 0; i < n; i++) {
        uint32_t pos = write_pos[pt_cell[i]]++;
        items[pos] = {static_cast<float>(points[i].x),
                      static_cast<float>(points[i].y),
                      static_cast<float>(points[i].z),
                      static_cast<uint32_t>(i)};
    }

    Builder builder;
    builder.points = points;
    builder.items = items.data();
    builder.leaves.reserve(n / 18 + 64);
    builder.leaf_bbs.reserve(n / 18 + 64);
    builder.nodes.reserve(n / 100 + 64);
    builder.leaf_ids.reserve(n);
    builder.leaf_orig.reserve(n);

    std::vector<BorderNbrs> border_vec;
    border_vec.reserve(24 * G);
    std::vector<uint32_t> cell_bidx(num_cells, 0x1FFFFFFFu);

    for (uint32_t f = 0; f < 6; f++) {
        for (uint32_t gy = 0; gy < G; gy++) {
            for (uint32_t gx = 0; gx < G; gx++) {
                uint32_t cid = (f * G + gy) * G + gx;
                bool is_border = (gx == 0 || gx + 1 == G || gy == 0 || gy + 1 == G);
                if (!is_border) continue;
                uint32_t bidx = static_cast<uint32_t>(border_vec.size());
                cell_bidx[cid] = bidx;
                BorderNbrs bn{};
                double step = 2.0 / static_cast<double>(G);
                double u0 = -1.0 + static_cast<double>(gx) * step;
                double u1 = u0 + step;
                double v0 = -1.0 + static_cast<double>(gy) * step;
                double v1 = v0 + step;
                double pts_uv[8][2] = {
                    {u0, v0}, {u1, v0}, {u0, v1}, {u1, v1},
                    {0.5*(u0+u1), v0}, {0.5*(u0+u1), v1}, {u0, 0.5*(v0+v1)}, {u1, 0.5*(v0+v1)}
                };
                const double eps = 1e-4 * step;
                for (int pi = 0; pi < 8; pi++) {
                    double bx, by, bz;
                    cube_unproject(f, pts_uv[pi][0], pts_uv[pi][1], bx, by, bz);
                    for (int sx = -1; sx <= 1; sx += 2) {
                        for (int sy = -1; sy <= 1; sy += 2) {
                            for (int sz = -1; sz <= 1; sz += 2) {
                                uint32_t nf, ngx, ngy;
                                double tw, ta, tb;
                                cube_project(bx + sx * eps, by + sy * eps, bz + sz * eps,
                                             G, ix->half_G, nf, ngx, ngy, tw, ta, tb);
                                uint32_t ncid = (nf * G + ngy) * G + ngx;
                                if (ncid != cid) {
                                    bool dup = false;
                                    for (uint8_t k = 0; k < bn.count; k++) if (bn.nbr[k] == ncid) { dup = true; break; }
                                    if (!dup && bn.count < 8) bn.nbr[bn.count++] = ncid;
                                }
                            }
                        }
                    }
                }
                border_vec.push_back(bn);
            }
        }
    }

    // Require home cell >= 5 pts and 3x3 >= 12 pts for fast path so urban background cells
    // jump directly to global_root without scanning neighbor city subtrees!
    std::vector<uint8_t> fast_ok(num_cells, 0);
    std::vector<uint8_t> fast_needed(num_cells, 0);
    for (uint32_t f = 0; f < 6; f++) {
        for (uint32_t gy = 0; gy < G; gy++) {
            for (uint32_t gx = 0; gx < G; gx++) {
                uint32_t cid = (f * G + gy) * G + gx;
                if (cell_counts[cid] < 5) continue;
                uint32_t sum = cell_counts[cid];
                uint32_t bidx = cell_bidx[cid];
                if (bidx == 0x1FFFFFFFu) {
                    for (int dy = -1; dy <= 1; dy++)
                        for (int dx = -1; dx <= 1; dx++)
                            if (dx || dy) sum += cell_counts[(f * G + (gy + dy)) * G + (gx + dx)];
                } else {
                    const BorderNbrs& bn = border_vec[bidx];
                    for (uint8_t k = 0; k < bn.count; k++) sum += cell_counts[bn.nbr[k]];
                }
                if (sum >= 12) {
                    fast_ok[cid] = 1;
                    fast_needed[cid] = 1;
                    if (bidx == 0x1FFFFFFFu) {
                        for (int dy = -1; dy <= 1; dy++)
                            for (int dx = -1; dx <= 1; dx++)
                                if (dx || dy) fast_needed[(f * G + (gy + dy)) * G + (gx + dx)] = 1;
                    } else {
                        const BorderNbrs& bn = border_vec[bidx];
                        for (uint8_t k = 0; k < bn.count; k++) fast_needed[bn.nbr[k]] = 1;
                    }
                }
            }
        }
    }

    std::vector<BBox> cell_bbs(num_cells);
    for (uint32_t c = 0; c < num_cells; c++) {
        cell_bbs[c].lo[0] = cell_bbs[c].lo[1] = cell_bbs[c].lo[2] = INFINITY;
        cell_bbs[c].hi[0] = cell_bbs[c].hi[1] = cell_bbs[c].hi[2] = -INFINITY;
    }

    std::vector<BuildItem> sparse_items;
    for (uint32_t cid = 0; cid < num_cells; cid++) {
        uint32_t cnt = cell_counts[cid];
        uint32_t b = cell_off[cid];
        uint32_t bidx = cell_bidx[cid];
        uint32_t skip_bit = fast_ok[cid] ? 0u : (1u << 29);

        if (cnt == 0) {
            ix->grid[cid] = {0, skip_bit | bidx};
        } else if (!fast_needed[cid]) {
            sparse_items.insert(sparse_items.end(), items.begin() + b, items.begin() + b + cnt);
            ix->grid[cid] = {0, (1u << 29) | bidx};
        } else if (cnt <= LEAF) {
            BBox cbb;
            uint32_t lidx = builder.make_leaf(b, b + cnt, cbb);
            cell_bbs[cid] = cbb;
            ix->grid[cid] = {lidx, (1u << 30) | skip_bit | bidx};
        } else if (cnt > 96) {
            BBox cbb;
            uint32_t sg_idx = builder.build_subgrid(b, b + cnt, cbb);
            cell_bbs[cid] = cbb;
            if (sg_idx != UINT32_MAX) {
                ix->grid[cid] = {sg_idx, (3u << 30) | skip_bit | bidx};
            } else {
                uint32_t sub_root = builder.build_cell_tree(b, b + cnt, cbb);
                ix->grid[cid] = {sub_root, (2u << 30) | skip_bit | bidx};
            }
        } else {
            BBox cbb;
            uint32_t sub_root = builder.build_cell_tree(b, b + cnt, cbb);
            cell_bbs[cid] = cbb;
            ix->grid[cid] = {sub_root, (2u << 30) | skip_bit | bidx};
        }
    }

    if (!sparse_items.empty()) {
        BuildItem* saved = builder.items;
        builder.items = sparse_items.data();
        BBox sbb;
        if (sparse_items.size() <= LEAF) {
            builder.make_leaf(0, static_cast<uint32_t>(sparse_items.size()), sbb);
        } else {
            builder.build_cell_tree(0, static_cast<uint32_t>(sparse_items.size()), sbb);
        }
        builder.items = saved;
    }

    for (auto& bn : border_vec) {
        for (uint8_t k = 0; k < bn.count; k++) {
            const BBox& cbb = cell_bbs[bn.nbr[k]];
            for (int a = 0; a < 3; a++) {
                bn.lo[a][k] = round_down_f(cbb.lo[a]);
                bn.hi[a][k] = round_up_f(cbb.hi[a]);
            }
        }
        for (uint8_t k = bn.count; k < 8; k++) {
            for (int a = 0; a < 3; a++) {
                bn.lo[a][k] = INFINITY;
                bn.hi[a][k] = -INFINITY;
            }
        }
    }

    uint32_t num_leaves = static_cast<uint32_t>(builder.leaves.size());
    if (num_leaves == 1) {
        ix->global_root = UINT32_MAX;
    } else {
        std::vector<LeafRef> lrefs(num_leaves);
        for (uint32_t l = 0; l < num_leaves; l++) {
            const BBox& bb = builder.leaf_bbs[l];
            lrefs[l] = {static_cast<float>(0.5 * (bb.lo[0] + bb.hi[0])),
                        static_cast<float>(0.5 * (bb.lo[1] + bb.hi[1])),
                        static_cast<float>(0.5 * (bb.lo[2] + bb.hi[2])), l};
        }
        BBox gbb;
        ix->global_root = builder.build_over_leaves(lrefs.data(), 0, num_leaves, gbb);
    }

    ix->num_nodes = static_cast<uint32_t>(builder.nodes.size());
    ix->num_leaves = num_leaves;
    ix->nodes = ix->num_nodes ? static_cast<Node8*>(alloc_aligned(128, sizeof(Node8) * ix->num_nodes)) : nullptr;
    ix->leaves = static_cast<HotLeaf*>(alloc_aligned(128, sizeof(HotLeaf) * num_leaves));
    ix->leaf_ids = static_cast<uint32_t*>(alloc_aligned(128, sizeof(uint32_t) * n));
    ix->leaf_orig = static_cast<uint32_t*>(alloc_aligned(128, sizeof(uint32_t) * n));
    ix->borders = static_cast<BorderNbrs*>(alloc_aligned(64, sizeof(BorderNbrs) * border_vec.size()));
    ix->subgrids = builder.subgrids.empty() ? nullptr : static_cast<SubGrid*>(alloc_aligned(64, sizeof(SubGrid) * builder.subgrids.size()));
    ix->subgrid_cells = builder.subgrid_cells.empty() ? nullptr : static_cast<uint32_t*>(alloc_aligned(64, sizeof(uint32_t) * builder.subgrid_cells.size()));

    if (ix->num_nodes) std::memcpy(ix->nodes, builder.nodes.data(), sizeof(Node8) * ix->num_nodes);
    std::memcpy(ix->leaves, builder.leaves.data(), sizeof(HotLeaf) * num_leaves);
    std::memcpy(ix->leaf_ids, builder.leaf_ids.data(), sizeof(uint32_t) * n);
    std::memcpy(ix->leaf_orig, builder.leaf_orig.data(), sizeof(uint32_t) * n);
    std::memcpy(ix->borders, border_vec.data(), sizeof(BorderNbrs) * border_vec.size());
    if (ix->subgrids) std::memcpy(ix->subgrids, builder.subgrids.data(), sizeof(SubGrid) * builder.subgrids.size());
    if (ix->subgrid_cells) std::memcpy(ix->subgrid_cells, builder.subgrid_cells.data(), sizeof(uint32_t) * builder.subgrid_cells.size());
    return ix;
}

extern "C" void destroy(void* index) {
    auto* ix = static_cast<Index*>(index);
    if (!ix) return;
    std::free(ix->nodes);
    std::free(ix->leaves);
    std::free(ix->leaf_ids);
    std::free(ix->leaf_orig);
    std::free(ix->grid);
    std::free(ix->borders);
    std::free(ix->subgrids);
    std::free(ix->subgrid_cells);
    std::free(ix->wall_c);
    std::free(ix->wall_inv_norm2);
    delete ix;
}

extern "C" void nearest(void* index, const Point& q, uint32_t out[10]) {
    const auto* ix = static_cast<const Index*>(index);
    if (__builtin_expect(ix->global_root == UINT32_MAX, 0)) {
        nearest_exact_fallback(ix, q, INFINITY, out);
        return;
    }

    const double qx = q.x, qy = q.y, qz = q.z;
    const float qfx = static_cast<float>(qx), qfy = static_cast<float>(qy), qfz = static_cast<float>(qz);
    const float ex = std::fabs(qfx) * 1.2e-7f + 1e-37f;
    const float ey = std::fabs(qfy) * 1.2e-7f + 1e-37f;
    const float ez = std::fabs(qfz) * 1.2e-7f + 1e-37f;
    const float32x4_t qdx = vdupq_n_f32(qfx - ex), qux = vdupq_n_f32(qfx + ex);
    const float32x4_t qdy = vdupq_n_f32(qfy - ey), quy = vdupq_n_f32(qfy + ey);
    const float32x4_t qdz = vdupq_n_f32(qfz - ez), quz = vdupq_n_f32(qfz + ez);

    SearchState st;
    st.reset();

    const uint32_t G = ix->G;
    uint32_t face, gx, gy;
    double w, a, b;
    cube_project(qx, qy, qz, G, ix->half_G, face, gx, gy, w, a, b);

    const uint32_t row_base = face * G * G + gy * G;
    const GridCell& home = ix->grid[row_base + gx];
    const uint32_t home_kind = home.kind_and_border >> 30;
    const bool skip_fast = (home.kind_and_border & (1u << 29)) != 0;
    const uint32_t bidx = home.kind_and_border & 0x1FFFFFFFu;

    if (__builtin_expect(home_kind != 0 && !skip_fast, 1)) {
        if (__builtin_expect(bidx == 0x1FFFFFFFu, 1)) {
            auto wall_d2 = [&](double coord, uint32_t wi) {
                double t = coord - ix->wall_c[wi] * w;
                return (t * t) * ix->wall_inv_norm2[wi];
            };
            const double d2_l = wall_d2(a, gx);
            const double d2_r = wall_d2(a, gx + 1);
            const double d2_b = wall_d2(b, gy);
            const double d2_t = wall_d2(b, gy + 1);

            prefetch_grid_cell(ix, home);
            const uint32_t h1 = (d2_l < d2_r) ? (row_base + gx - 1) : (row_base + gx + 1);
            const uint32_t h2 = (d2_l < d2_r) ? (row_base + gx + 1) : (row_base + gx - 1);
            const double dh1 = (d2_l < d2_r) ? d2_l : d2_r;
            const double dh2 = (d2_l < d2_r) ? d2_r : d2_l;
            const uint32_t v1 = (d2_b < d2_t) ? (row_base - G + gx) : (row_base + G + gx);
            const uint32_t v2 = (d2_b < d2_t) ? (row_base + G + gx) : (row_base - G + gx);
            const double dv1 = (d2_b < d2_t) ? d2_b : d2_t;
            const double dv2 = (d2_b < d2_t) ? d2_t : d2_b;
            if (home_kind == 1) {
                prefetch_grid_cell(ix, ix->grid[h1]);
                prefetch_grid_cell(ix, ix->grid[v1]);
            }

            visit_grid_cell(ix, home, qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);

            if (st.filled == 10) {
                double lim = static_cast<double>(st.node_limit);
                if (lim < dh1 && lim < dv1) {
                    finalize_or_fallback(ix, q, st, out);
                    return;
                }
            }

            if (dh1 < dv1) {
                if (dh1 <= static_cast<double>(st.node_limit)) visit_grid_cell(ix, ix->grid[h1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
                if (dv1 <= static_cast<double>(st.node_limit)) visit_grid_cell(ix, ix->grid[v1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
            } else {
                if (dv1 <= static_cast<double>(st.node_limit)) visit_grid_cell(ix, ix->grid[v1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
                if (dh1 <= static_cast<double>(st.node_limit)) visit_grid_cell(ix, ix->grid[h1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
            }
            if (dh2 <= static_cast<double>(st.node_limit)) visit_grid_cell(ix, ix->grid[h2], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
            if (dv2 <= static_cast<double>(st.node_limit)) visit_grid_cell(ix, ix->grid[v2], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);

            if (d2_l <= static_cast<double>(st.node_limit) && d2_b <= static_cast<double>(st.node_limit))
                visit_grid_cell(ix, ix->grid[row_base - G + gx - 1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
            if (d2_r <= static_cast<double>(st.node_limit) && d2_b <= static_cast<double>(st.node_limit))
                visit_grid_cell(ix, ix->grid[row_base - G + gx + 1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
            if (d2_l <= static_cast<double>(st.node_limit) && d2_t <= static_cast<double>(st.node_limit))
                visit_grid_cell(ix, ix->grid[row_base + G + gx - 1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
            if (d2_r <= static_cast<double>(st.node_limit) && d2_t <= static_cast<double>(st.node_limit))
                visit_grid_cell(ix, ix->grid[row_base + G + gx + 1], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);

            if (st.filled == 10) {
                double lim = static_cast<double>(st.node_limit);
                const double ol = wall_d2(a, gx - 1);
                const double or_ = wall_d2(a, gx + 2);
                const double ob = wall_d2(b, gy - 1);
                const double ot = wall_d2(b, gy + 2);
                if (lim < ol && lim < or_ && lim < ob && lim < ot) {
                    finalize_or_fallback(ix, q, st, out);
                    return;
                }
            }
            st.reset();
        } else {
            const BorderNbrs& bn = ix->borders[bidx];
            prefetch_grid_cell(ix, home);

            const float32x4_t zero = vdupq_n_f32(0.0f);
            const float32x4_t shave = vdupq_n_f32(1.0f - 1e-5f);
            float32x4_t dx0 = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(bn.lo[0]), qux), vsubq_f32(qdx, vld1q_f32(bn.hi[0]))), zero);
            float32x4_t dy0 = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(bn.lo[1]), quy), vsubq_f32(qdy, vld1q_f32(bn.hi[1]))), zero);
            float32x4_t dz0 = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(bn.lo[2]), quz), vsubq_f32(qdz, vld1q_f32(bn.hi[2]))), zero);
            float32x4_t lb0 = vmulq_f32(vfmaq_f32(vfmaq_f32(vmulq_f32(dx0, dx0), dy0, dy0), dz0, dz0), shave);

            float32x4_t dx1 = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(bn.lo[0] + 4), qux), vsubq_f32(qdx, vld1q_f32(bn.hi[0] + 4))), zero);
            float32x4_t dy1 = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(bn.lo[1] + 4), quy), vsubq_f32(qdy, vld1q_f32(bn.hi[1] + 4))), zero);
            float32x4_t dz1 = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(bn.lo[2] + 4), quz), vsubq_f32(qdz, vld1q_f32(bn.hi[2] + 4))), zero);
            float32x4_t lb1 = vmulq_f32(vfmaq_f32(vfmaq_f32(vmulq_f32(dx1, dx1), dy1, dy1), dz1, dz1), shave);

            visit_grid_cell(ix, home, qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
            uint32_t alive = (1u << bn.count) - 1u;
            while (alive) {
                alive &= mask8_le_reg(lb0, lb1, st.node_limit);
                if (!alive) break;
                uint32_t c = nearest8_reg(lb0, lb1, alive);
                alive &= ~(1u << c);
                kill_lane(lb0, lb1, c);
                visit_grid_cell(ix, ix->grid[bn.nbr[c]], qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
            }
            if (st.filled == 10 && static_cast<double>(st.node_limit) < ix->border_safe_r2) {
                finalize_or_fallback(ix, q, st, out);
                return;
            }
            st.reset();
        }
    }

    search_tree_hot(ix, ix->global_root, qx, qy, qz, qdx, qux, qdy, quy, qdz, quz, st);
    finalize_or_fallback(ix, q, st, out);
}
