#pragma once
// Point-Neon: Compact 20-bit SIMD Candidate Atlas for exact nearest-10 on the unit sphere.
// Key design pillars:
//   1. Packed 20-bit stereographic candidate records (5B coords + 4B ID = 9B/cand, 20B head):
//      - Mean 51-candidate record fits in 484B <= 512B (4 M4 cache lines, vs 5-6 in Atlas Opus).
//      - Max 64-candidate record fits in 596B <= 640B (5 M4 cache lines, never 6).
//      - 128-byte cache-line straddle avoidance keeps records on minimal cache lines.
//   2. Per-face level-compressed root trie:
//      - Empty faces cost 8B; populated faces resolve uniform queries in 1 single trie load.
//   3. Split locate + early prefetch:
//      - Morton key & trie lookup run before stereographic division, overlapping FP div with DRAM.
//   4. Branchless NEON sorting networks (R=8 for <=32, R=16 for <=64) + direct 64-bit lane
//      extraction (eliminating 128b->32b store-to-load forwarding stalls on ID gather).
//   5. Corner-covering width expansion + NEON-vectorized EXACT fallback + vectorized builder.
#include "networks.h"
#include "geom.h"
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <queue>
#include <stdexcept>
#include <vector>

#ifndef PNEON_MAX_LIST
#define PNEON_MAX_LIST 64   // 64 cands with 20-bit coords => max 596B <= 5 cache lines (640B)
#endif
#ifndef PNEON_BYTES
#define PNEON_BYTES 84      // soft record budget, bytes per point
#endif
#ifndef PNEON_WORK
#define PNEON_WORK 600      // construction budget, candidates examined per point
#endif
#ifndef PNEON_TIGHT
#define PNEON_TIGHT 4       // subcell levels for candidate tightening
#endif
#ifndef PNEON_FILL
#define PNEON_FILL 40       // level-compressed trie fanout threshold
#endif
#ifndef PNEON_MAX_TOP
#define PNEON_MAX_TOP 15    // max root trie bits per face
#endif
#ifndef PNEON_ALIGN_CL
#define PNEON_ALIGN_CL 1    // avoid gratuitous 128B cache-line straddling
#endif

namespace pneon {

using std::vector;

// ------------------------------------------------------------------- formats
// 32-bit trie entry:
//   bit 31 == 0 : INNER node. bits [30:26] = log2(fanout) (1..16),
//                 bits [25:0] = child base / 2.
//   bit 31 == 1 : LEAF node. bits [30:28] = LeafKind (0..7),
//                 bits [27:0] = record byte offset / 16 (up to 4 GB arena).
enum LeafKind : u32 {
    LEAF_FAST32 = 0, // <= 32 candidates (8 rows, <= 308B = 3 cache lines)
    LEAF_FAST64 = 1, // <= 64 candidates (16 rows, <= 596B = 5 cache lines)
    LEAF_EXACT  = 2,
    LEAF_TREE   = 3,
};

constexpr u32 kLeafBit = 1u << 31;
constexpr u32 kOffMask = (1u << 28) - 1;

PNEON_INLINE u32 makeLeaf(LeafKind kind, u32 off16) {
    return kLeafBit | (u32(kind) << 28) | off16;
}

// Compact 20-byte header for FAST records (accessed via memcpy):
//   bytes [0..15]  = double s, t (origin / width)
//   bytes [16..19] = u32 meta:
//     bits [6:0]  = candidate count (1..64)
//     bit  7      = distinctFlag (equal 20-bit coords => identical 3D points)
//     bits [15:8] = k such that inverse = 2^k (width = 2^-k, k in 2..26)
constexpr size_t kHeadBytes = 20;
constexpr u32 kCountMask = 127u;
constexpr u32 kDistinctFlag = 128u;

// Fast-path error model in units of width.
// 20-bit coords => quantization <= 2^-21 per axis (<= 2^-20.5 2D), query rounding <= 2^-22
// at maxOffset = 4 => root key error delta < 2^-20.2, so 4 * delta < 2^-18 = kErrLinear.
constexpr float kErrLinear = 0x1p-18f;
constexpr float kErrRel = 0x1.8p-17f;
constexpr u32 kPadding = 0x7f000000u;
constexpr double kMinWidth = 0x1p-26;
constexpr double kMaxWidth = 0.25;
constexpr double kMaxOffset = 4.0;

constexpr int kMaxList = PNEON_MAX_LIST;
static_assert(kMaxList <= 64);

struct Hit {
    double d;
    u32 id;
    bool operator<(const Hit& o) const { return d < o.d || (d == o.d && id < o.id); }
};

struct Top {
    Hit h[10];
    int n = 0;
    PNEON_INLINE void add(Hit v) {
        if (n == 10) {
            if (!(v < h[9])) return;
        } else {
            ++n;
        }
        int i = n - 1;
        while (i && v < h[i - 1]) {
            h[i] = h[i - 1];
            --i;
        }
        h[i] = v;
    }
    double worst() const { return n == 10 ? h[9].d : DBL_MAX; }
};

// 4 x 20-bit unsigned values packed into 10 bytes (little-endian).
alignas(16) constexpr u8 kUnpack20[16] = {
    0, 1, 2, 255,  2, 3, 4, 255,  5, 6, 7, 255,  7, 8, 9, 255
};
alignas(16) constexpr int32_t kShift20[4] = {12, 8, 12, 8};

struct SlotTable64 {
    alignas(128) u32 top6[64];
    alignas(128) u32 top5[32];
    constexpr SlotTable64() : top6(), top5() {
        for (u32 i = 0; i < 64; i++) top6[i] = i << 26;
        for (u32 i = 0; i < 32; i++) top5[i] = i << 27;
    }
};
constexpr SlotTable64 kSlotTable;

// --------------------------------------------------------------------- index
struct Box {
    double lo[3], hi[3];
};

struct Index {
    const Point* points = nullptr;
    size_t n = 0;
    u32 faceBase[6] = {};
    u8 faceShift[6] = {};
    vector<u32> trie;
    u8* arena = nullptr;
    size_t arenaBytes = 0;
    vector<u32> slots;
    int slotShift = 0;
    vector<u32> order;
    vector<Box> boxes;

    // Build stats
    size_t cells[4] = {};
    size_t listed = 0;
    double seconds = 0, work = 0;

    ~Index() { free(arena); }

    size_t bytes() const {
        return sizeof(*this)
             + (trie.capacity() + slots.capacity() + order.capacity()) * 4
             + arenaBytes
             + boxes.capacity() * sizeof(Box);
    }

    const Point& row(u32 id) const {
        size_t mask = slots.size() - 1;
        size_t i = (id * 0x9E3779B97F4A7C15ull) >> slotShift;
        for (;; i = (i + 1) & mask) {
            if (points[slots[i]].id == id) return points[slots[i]];
        }
    }

    PNEON_INLINE u32 find(u32 face, u64 key) const {
        const u32* t = trie.data();
        int sh = faceShift[face];
        u32 e = t[faceBase[face] + (key >> sh)];
        if (__builtin_expect((e & kLeafBit) != 0, 1)) return e;
        key <<= (64 - sh);
        do {
            int bits = e >> 26;
            e = t[size_t(e & 0x3ffffffu) * 2 + (key >> (64 - bits))];
            key <<= bits;
        } while (!(e & kLeafBit));
        return e;
    }

    template <int R>
    static PNEON_INLINE void distances(const u8* r, float64x2_t st, u32 meta, float32x4_t d[R]) {
        double hs, ht;
        memcpy(&hs, r, 8);
        memcpy(&ht, r + 8, 8);
        u32 k = (meta >> 8) & 0xffu;
        u32 expBits = (127u + k) << 23;
        u32 wBits = (127u - k) << 23;
        float invScalar, wScalar;
        memcpy(&invScalar, &expBits, 4);
        memcpy(&wScalar, &wBits, 4);

        float64x2_t origin = {hs, ht};
        float32x2_t q = vcvt_f32_f64(vfmaq_n_f64(vnegq_f64(origin), st, double(invScalar)));
        float32x2_t f = vcvt_f32_f64(st);
        float32x2_t slope = vmul_n_f32(vadd_f32(f, f), wScalar);
        float32x2_t ff = vmul_f32(f, f);
        float32x4_t one = vdupq_lane_f32(vadd_f32(vdup_n_f32(1.0f), vpadd_f32(ff, ff)), 0);
        float32x4_t qs = vdupq_lane_f32(q, 0);
        float32x4_t qt = vdupq_lane_f32(q, 1);
        float wwScalar = wScalar * wScalar;
        uint8x16_t shuf = vld1q_u8(kUnpack20);
        int32x4_t sh20 = vld1q_s32(kShift20);
        uint32x4_t mask20 = vdupq_n_u32(0xfffff000u);
        const u8* c = r + kHeadBytes;

#pragma clang loop unroll(full)
        for (int i = 0; i < R; i++, c += 20) {
            uint32x4_t rs = vandq_u32(vshlq_u32(vreinterpretq_u32_u8(vqtbl1q_u8(vld1q_u8(c), shuf)), sh20), mask20);
            uint32x4_t rt = vandq_u32(vshlq_u32(vreinterpretq_u32_u8(vqtbl1q_u8(vld1q_u8(c + 10), shuf)), sh20), mask20);
            float32x4_t ps = vcvtq_n_f32_u32(rs, 32);
            float32x4_t pt = vcvtq_n_f32_u32(rt, 32);
            float32x4_t x = vsubq_f32(ps, qs);
            float32x4_t y = vsubq_f32(pt, qt);
            float32x4_t g = vfmaq_f32(vmulq_f32(x, x), y, y);
            float32x4_t w = vfmaq_lane_f32(vfmaq_lane_f32(one, x, slope, 0), y, slope, 1);
            d[i] = vdivq_f32(g, vfmaq_n_f32(w, g, wwScalar));
        }
    }

    template <int R>
    static PNEON_INLINE bool fastTier(const u8* r, float64x2_t st, u32 out[10]) {
        constexpr int kLaneShift = (R > 8) ? 26 : 27;
        constexpr u32 kLaneMask = (R > 8) ? 63u : 31u;

        u32 meta;
        memcpy(&meta, r + 16, 4);
        u32 m = meta & kCountMask;

        float32x4_t d[R];
        distances<R>(r, st, meta, d);

        const u32* slot = (R > 8) ? kSlotTable.top6 : kSlotTable.top5;
        asm("" : "+r"(slot));
        V last = vdupq_n_u32((m - 1) << kLaneShift);
        V pad = vdupq_n_u32(kPadding);
        V low = vdupq_n_u32(kLaneMask);
        V k[R], s[3];

#pragma clang loop unroll(full)
        for (int i = 0; i < R; i++) {
            V lane = vld1q_u32(slot + 4 * i);
            V bits = vbslq_u32(vcgtq_u32(lane, last), pad, vreinterpretq_u32_f32(d[i]));
            k[i] = vsriq_n_u32(bits, lane, kLaneShift);
        }

        smallest12<R>(k, s);

        const u8* ids = r + kHeadBytes + 5 * ((m + 3) & ~3u);
        V idx0 = vandq_u32(s[0], low);
        V idx1 = vandq_u32(s[1], low);
        V idx2 = vandq_u32(s[2], low);

        // Direct lane extraction avoids 128b->32b store-to-load forwarding stalls.
        u64 p0 = vgetq_lane_u64(vreinterpretq_u64_u32(idx0), 0);
        u64 p1 = vgetq_lane_u64(vreinterpretq_u64_u32(idx0), 1);
        u64 p2 = vgetq_lane_u64(vreinterpretq_u64_u32(idx1), 0);
        u64 p3 = vgetq_lane_u64(vreinterpretq_u64_u32(idx1), 1);
        u64 p4 = vgetq_lane_u64(vreinterpretq_u64_u32(idx2), 0);

        memcpy(out + 0, ids + ((p0 & 0xffffffffu) << 2), 4);
        memcpy(out + 1, ids + ((p0 >> 32) << 2), 4);
        memcpy(out + 2, ids + ((p1 & 0xffffffffu) << 2), 4);
        memcpy(out + 3, ids + ((p1 >> 32) << 2), 4);
        memcpy(out + 4, ids + ((p2 & 0xffffffffu) << 2), 4);
        memcpy(out + 5, ids + ((p2 >> 32) << 2), 4);
        memcpy(out + 6, ids + ((p3 & 0xffffffffu) << 2), 4);
        memcpy(out + 7, ids + ((p3 >> 32) << 2), 4);
        memcpy(out + 8, ids + ((p4 & 0xffffffffu) << 2), 4);
        memcpy(out + 9, ids + ((p4 >> 32) << 2), 4);

        V next[3] = {
            vextq_u32(s[0], s[1], 1),
            vextq_u32(s[1], s[2], 1),
            vextq_u32(s[2], s[2], 1)
        };
        V good[3];
#pragma clang loop unroll(full)
        for (int i = 0; i < 3; i++) {
            float32x4_t lo = vreinterpretq_f32_u32(vbicq_u32(s[i], low));
            float32x4_t hi = vreinterpretq_f32_u32(vbicq_u32(next[i], low));
            float32x4_t gap = vfmaq_n_f32(vnegq_f32(lo), hi, 1.0f - kErrRel);
            good[i] = vandq_u32(
                vcgtzq_f32(gap),
                vcgtq_f32(vmulq_f32(gap, gap), vmulq_n_f32(hi, kErrLinear * kErrLinear)));
        }
        V ok = vandq_u32(
            vandq_u32(good[0], good[1]),
            vcombine_u32(vget_low_u32(good[2]), vdup_n_u32(~0u)));
        return vminvq_u32(ok) != 0;
    }

    PNEON_INLINE void query(const Point& q, u32 out[10]) const {
        LocKey lk = locateKey(q);
        u32 e = find(lk.face, lk.key);
        const u8* r = arena + size_t(e & kOffMask) * 16;
        u32 kind = (e >> 28) & 7u;

        if (__builtin_expect(kind == LEAF_FAST64, 1)) {
            __builtin_prefetch(r);
            __builtin_prefetch(r + 128);
            __builtin_prefetch(r + 256);
            __builtin_prefetch(r + 384);
            __builtin_prefetch(r + 512);
            float64x2_t st = locateST(lk);
            if (__builtin_expect(!fastTier<16>(r, st, out), 0)) careful(r, st, q, out);
        } else if (__builtin_expect(kind == LEAF_FAST32, 1)) {
            __builtin_prefetch(r);
            __builtin_prefetch(r + 128);
            __builtin_prefetch(r + 256);
            float64x2_t st = locateST(lk);
            if (__builtin_expect(!fastTier<8>(r, st, out), 0)) careful(r, st, q, out);
        } else {
            exact(kind, r, q, out);
        }
    }

    PNEON_COLD void careful(const u8* r, float64x2_t st, const Point& q, u32 out[10]) const {
        u32 meta;
        memcpy(&meta, r + 16, 4);
        u32 m = meta & kCountMask;
        bool distinct = (meta & kDistinctFlag) != 0;
        float d[64];
        if (m <= 32) {
            float32x4_t d4[8]; distances<8>(r, st, meta, d4); memcpy(d, d4, sizeof d4);
        } else {
            float32x4_t d4[16]; distances<16>(r, st, meta, d4); memcpy(d, d4, sizeof d4);
        }

        const u8* c = r + kHeadBytes;
        const u8* ids = c + 5 * ((m + 3) & ~3u);
        auto getId = [&](u32 i) { u32 v; memcpy(&v, ids + 4 * i, 4); return v; };
        auto getCode20 = [&](u32 i, int axis) -> u32 {
            const u8* row = c + (i / 4) * 20 + axis * 10;
            u32 lane = i & 3u;
            u32 off = (lane >> 1) * 5 + ((lane & 1u) ? 2 : 0);
            u32 raw = u32(row[off]) | (u32(row[off + 1]) << 8) | (u32(row[off + 2]) << 16);
            return (lane & 1u) ? ((raw >> 4) & 0xfffffu) : (raw & 0xfffffu);
        };
        auto sameCode = [&](u32 i, u32 j) {
            return getCode20(i, 0) == getCode20(j, 0) && getCode20(i, 1) == getCode20(j, 1);
        };

        u32 at[64];
        for (u32 i = 0; i < m; i++) at[i] = i;
        std::sort(at, at + m, [&](u32 i, u32 j) { return d[i] < d[j]; });

        for (u32 i = 0; i < 10;) {
            u32 j = i + 1;
            bool dup = distinct;
            for (; j < m; j++) {
                float hi = d[at[j]];
                if (hi - d[at[j - 1]] > kErrLinear * std::sqrt(hi) + kErrRel * hi) break;
                dup = dup && sameCode(at[i], at[j]);
            }
            Hit g[64];
            for (u32 k = i; k < j; k++) {
                u32 v = getId(at[k]);
                g[k - i] = {(dup || j == i + 1) ? 0.0 : dist2(row(v), q), v};
            }
            std::sort(g, g + (j - i));
            for (u32 k = i; k < j && k < 10; k++) out[k] = g[k - i].id;
            i = j;
        }
    }

    PNEON_COLD void exact(u32 kind, const u8* r, const Point& q, u32 out[10]) const {
        Top top;
        if (kind == LEAF_EXACT) {
            u64 m;
            memcpy(&m, r, 8);
            const double* x = reinterpret_cast<const double*>(r + 8);
            const double* y = x + m;
            const double* z = y + m;
            const u32* id = reinterpret_cast<const u32*>(z + m);
            float64x2_t qx = vdupq_n_f64(q.x), qy = vdupq_n_f64(q.y), qz = vdupq_n_f64(q.z);
            size_t i = 0;
            for (; i + 1 < m; i += 2) {
                float64x2_t dx = vsubq_f64(vld1q_f64(x + i), qx);
                float64x2_t dy = vsubq_f64(vld1q_f64(y + i), qy);
                float64x2_t dz = vsubq_f64(vld1q_f64(z + i), qz);
                float64x2_t d = vaddq_f64(vaddq_f64(vmulq_f64(dx, dx), vmulq_f64(dy, dy)), vmulq_f64(dz, dz));
                double d0 = vgetq_lane_f64(d, 0), d1 = vgetq_lane_f64(d, 1);
                if (d0 <= top.worst()) top.add({d0, id[i]});
                if (d1 <= top.worst()) top.add({d1, id[i + 1]});
            }
            for (; i < m; i++) {
                top.add({dist2({x[i], y[i], z[i], 0}, q), id[i]});
            }
        } else if (!order.empty()) {
            descend(1, 0, n, q, top);
        } else {
            for (size_t i = 0; i < n; i++) top.add({dist2(points[i], q), points[i].id});
        }
        for (int i = 0; i < 10; i++) out[i] = top.h[i].id;
    }

    static double boxLower(const Box& b, const Point& q) {
        double s[3];
        const double* c = &q.x;
        for (int i = 0; i < 3; i++) {
            s[i] = std::max(0.0, std::max(b.lo[i] - c[i], c[i] - b.hi[i]));
        }
        return (s[0] * s[0] + s[1] * s[1]) + s[2] * s[2];
    }

    void descend(size_t node, size_t lo, size_t hi, const Point& q, Top& top) const {
        if (hi - lo <= 16) {
            for (size_t i = lo; i < hi; i++) {
                const Point& p = points[order[i]];
                top.add({dist2(p, q), p.id});
            }
            return;
        }
        size_t mid = lo + (hi - lo) / 2;
        double l = boxLower(boxes[2 * node], q);
        double r = boxLower(boxes[2 * node + 1], q);
        bool flip = r < l;
        for (int s = 0; s < 2; s++) {
            bool right = flip != (s == 1);
            if ((right ? r : l) > top.worst()) continue;
            if (right) descend(2 * node + 1, mid, hi, q, top);
            else descend(2 * node, lo, mid, q, top);
        }
    }

    void plant(size_t node, size_t lo, size_t hi) {
        if (boxes.size() <= node) boxes.resize(node + 1);
        Box b{{9, 9, 9}, {-9, -9, -9}};
        for (size_t i = lo; i < hi; i++) {
            for (int a = 0; a < 3; a++) {
                double v = (&points[order[i]].x)[a];
                b.lo[a] = std::min(b.lo[a], v);
                b.hi[a] = std::max(b.hi[a], v);
            }
        }
        boxes[node] = b;
        if (hi - lo <= 16) return;
        int axis = 0;
        for (int a = 1; a < 3; a++) {
            if (b.hi[a] - b.lo[a] > b.hi[axis] - b.lo[axis]) axis = a;
        }
        size_t mid = lo + (hi - lo) / 2;
        std::nth_element(order.begin() + lo, order.begin() + mid, order.begin() + hi,
                         [&](u32 i, u32 j) { return (&points[i].x)[axis] < (&points[j].x)[axis]; });
        plant(2 * node, lo, mid);
        plant(2 * node + 1, mid, hi);
    }
};

// ------------------------------------------------------------------- builder
struct Builder {
    using D2 = float64x2_t;

    struct List {
        vector<double> x, y, z;
        vector<u32> row;
        vector<u8> own;
        size_t size() const { return row.size(); }
        void clear() { x.clear(); y.clear(); z.clear(); row.clear(); own.clear(); }
        void add(const List& s, size_t i) {
            x.push_back(s.x[i]); y.push_back(s.y[i]); z.push_back(s.z[i]);
            row.push_back(s.row[i]); own.push_back(s.own[i]);
        }
        void add(const Point& p, u32 r) {
            x.push_back(p.x); y.push_back(p.y); z.push_back(p.z);
            row.push_back(r); own.push_back(0);
        }
    };

    struct Node { u32 kid[2]; };
    static constexpr u32 kHotLeaf = ~0u;
    static constexpr u32 kColdLeaf = ~0u - 1;
    static constexpr int kMaxDepth = 56;
    static constexpr size_t kSlack = 1024;

    Index& ix;
    const Point* points;
    size_t n;
    vector<Node> nodes;
    vector<u8> data[2];
    size_t filled[2] = {}, used = 0, done = 0;
    vector<List> stack;
    vector<double> dist;
    vector<std::pair<double, u32>> sorted;
    vector<double> keptDist;
    vector<u32> kept;
    bool needTree = false;
    double diagonal = 0, tenth = 1;
    size_t softBytes = 0, hardBytes = 0, maxWork = 0;

    struct Pending {
        double gain;
        u32 node;
        Cell cell;
        vector<u32> rows;
        bool operator<(const Pending& o) const { return gain < o.gain; }
    };
    std::priority_queue<Pending> later;

    List sub[PNEON_TIGHT + 2];
    vector<u32> stamp;
    u32 mark = 0;
    size_t met = 0;

    explicit Builder(Index& i) : ix(i), points(i.points), n(i.n), stack(kMaxDepth + 2) {}

    void reduce(const Cell& cell, const List& in, const vector<u8>& own, List& out) {
        size_t m = in.size();
        Point c[4];
        cellCorners(cell, c);
        double diag = std::max(dist2(c[0], c[2]), dist2(c[1], c[3]));
        dist.resize(4 * m + 4);

        double best[10];
        std::fill(best, best + 10, 1e9);

        D2 cx01 = {c[0].x, c[1].x}, cy01 = {c[0].y, c[1].y}, cz01 = {c[0].z, c[1].z};
        D2 cx23 = {c[2].x, c[3].x}, cy23 = {c[2].y, c[3].y}, cz23 = {c[2].z, c[3].z};

        const double* px = in.x.data();
        const double* py = in.y.data();
        const double* pz = in.z.data();
        double* dp = dist.data();

        for (size_t i = 0; i < m; i++) {
            D2 vx = vdupq_n_f64(px[i]), vy = vdupq_n_f64(py[i]), vz = vdupq_n_f64(pz[i]);
            D2 dx0 = vsubq_f64(vx, cx01), dy0 = vsubq_f64(vy, cy01), dz0 = vsubq_f64(vz, cz01);
            D2 dx1 = vsubq_f64(vx, cx23), dy1 = vsubq_f64(vy, cy23), dz1 = vsubq_f64(vz, cz23);
            D2 d0 = vfmaq_f64(vfmaq_f64(vmulq_f64(dx0, dx0), dy0, dy0), dz0, dz0);
            D2 d1 = vfmaq_f64(vfmaq_f64(vmulq_f64(dx1, dx1), dy1, dy1), dz1, dz1);
            vst1q_f64(dp + 4 * i, d0);
            vst1q_f64(dp + 4 * i + 2, d1);
            double top = vmaxvq_f64(vmaxq_f64(d0, d1));
            if (top < best[9]) {
                int k = 9;
                while (k && top < best[k - 1]) { best[k] = best[k - 1]; k--; }
                best[k] = top;
            }
        }

        const double rel = 1.0 + 1e-14, abs = 1e-14 * diag;
        double limit = best[9] * rel + abs;
        diagonal = diag;
        tenth = best[9];
        out.clear();
        sorted.clear();

        for (size_t i = 0; i < m; i++) {
            const double* d = dp + 4 * i;
            double low = std::min(std::min(d[0], d[1]), std::min(d[2], d[3]));
            if (low > limit) continue;
            sorted.push_back({d[0] + d[1] + d[2] + d[3], u32(i)});
        }

        if (sorted.size() > 400) {
            for (auto& s : sorted) {
                out.add(in, s.second);
                out.own.back() = own[s.second];
            }
            return;
        }

        std::sort(sorted.begin(), sorted.end(), [&](auto& a, auto& b) {
            return a.first < b.first || (a.first == b.first && points[in.row[a.second]].id < points[in.row[b.second]].id);
        });

        keptDist.clear();
        kept.clear();
        D2 scale = vdupq_n_f64(rel), add = vdupq_n_f64(abs);
        for (auto& s : sorted) {
            const double* d = dp + 4 * s.second;
            D2 a = vld1q_f64(d), b = vld1q_f64(d + 2);
            int count = 0;
            size_t k = kept.size();
            for (size_t j = 0; j < k && count < 10; j++) {
                D2 e = vfmaq_f64(add, vld1q_f64(&keptDist[4 * j]), scale);
                D2 f = vfmaq_f64(add, vld1q_f64(&keptDist[4 * j + 2]), scale);
                uint64x2_t less = vandq_u64(vcltq_f64(e, a), vcltq_f64(f, b));
                if (vgetq_lane_u64(less, 0) & vgetq_lane_u64(less, 1)) {
                    count++;
                } else if (in.x[kept[j]] == in.x[s.second] &&
                           in.y[kept[j]] == in.y[s.second] &&
                           in.z[kept[j]] == in.z[s.second]) {
                    count++;
                }
            }
            if (count >= 10) continue;
            kept.push_back(s.second);
            keptDist.insert(keptDist.end(), d, d + 4);
            out.add(in, s.second);
            out.own.back() = own[s.second];
        }
    }

    static size_t fastBytes(size_t m) {
        size_t m4 = (m + 3) & ~size_t(3);
        return kHeadBytes + 5 * m4 + 4 * m;
    }
    static size_t exactBytes(size_t m) { return 8 + 28 * m; }

    u32 place(size_t bytes, bool cold) {
        bytes = (bytes + 15) & ~size_t(15);
        size_t at = filled[cold];
#if PNEON_ALIGN_CL
        size_t rem = at & 127u;
        if (rem != 0) {
            size_t linesNow = ((rem + bytes) + 127u) >> 7;
            size_t linesOpt = (bytes + 127u) >> 7;
            if (linesNow > linesOpt && (128u - rem) <= 64u) {
                at = (at + 127u) & ~size_t(127);
            }
        }
#endif
        size_t end = at + bytes;
        size_t delta = end - filled[cold];
        if ((used + delta) / 16 > kOffMask) throw std::length_error("point-neon arena too large");
        filled[cold] = end;
        used += delta;
        if (data[cold].size() < filled[cold] + kSlack) {
            data[cold].resize(std::max(filled[cold] + kSlack, data[cold].size() * 3 / 2));
        }
        return u32(at / 16);
    }

    bool leafFast(const Cell& c, const List& l, bool cold, u32& entry) {
        u32 rows[64];
        size_t m = l.size();
        std::copy(l.row.begin(), l.row.end(), rows);

        auto plane = [&](const Point& p, double out[2]) {
            const double* v = &p.x;
            int axis = c.face / 2;
            double t = 1.0 + ((c.face & 1) ? -v[axis] : v[axis]);
            out[0] = v[kAxes[axis][0]] / t;
            out[1] = v[kAxes[axis][1]] / t;
            return t > 0.5;
        };

        double lo[2] = {9, 9}, hi[2] = {-9, -9}, pos[64][2];
        for (size_t i = 0; i < m; i++) {
            if (!plane(points[rows[i]], pos[i])) return false;
            for (int k = 0; k < 2; k++) {
                lo[k] = std::min(lo[k], pos[i][k]);
                hi[k] = std::max(hi[k], pos[i][k]);
            }
        }

        double candSpan = std::max(hi[0] - lo[0], hi[1] - lo[1]) * (1.0 + 0x1p-22);
        Point corner[4];
        cellCorners(c, corner);
        double cornerSpan = 0.0;
        for (auto& k : corner) {
            double p[2];
            if (!plane(k, p)) return false;
            cornerSpan = std::max(cornerSpan, std::max(std::fabs(p[0] - lo[0]), std::fabs(p[1] - lo[1])));
        }
        double span = std::max(std::max(candSpan, cornerSpan / kMaxOffset), kMinWidth);
        int exp = int(std::ceil(std::log2(span)));
        double width = std::exp2(exp);
        if (width > kMaxWidth) return false;
        int invExp = -exp;
        if (invExp < 2 || invExp > 26) return false;

        size_t savedFilled = filled[cold], savedUsed = used;
        u32 at = place(fastBytes(m), cold);
        u8* q = &data[cold][size_t(at) * 16];

        double hs = lo[0] / width, ht = lo[1] / width;
        u32 meta = u32(m) | kDistinctFlag | (u32(invExp) << 8);
        u32 code[64][2];
        size_t m4 = (m + 3) & ~size_t(3);
        memset(q + kHeadBytes, 0, 5 * m4);
        for (size_t i = 0; i < m; i++) {
            for (int k = 0; k < 2; k++) {
                double v = std::nearbyint((pos[i][k] - lo[k]) / width * 0x1p20);
                code[i][k] = u32(std::min(v, 0x1p20 - 1.0));
            }
            memcpy(q + kHeadBytes + 5 * m4 + 4 * i, &points[rows[i]].id, 4);
        }
        for (size_t i = 0; i < m4; i += 4) {
            for (int k = 0; k < 2; k++) {
                u32 v0 = (i + 0 < m) ? code[i + 0][k] : 0;
                u32 v1 = (i + 1 < m) ? code[i + 1][k] : 0;
                u32 v2 = (i + 2 < m) ? code[i + 2][k] : 0;
                u32 v3 = (i + 3 < m) ? code[i + 3][k] : 0;
                u8* b = q + kHeadBytes + (i / 4) * 20 + k * 10;
                b[0] = u8(v0);
                b[1] = u8(v0 >> 8);
                b[2] = u8((v0 >> 16) | ((v1 & 0xfu) << 4));
                b[3] = u8(v1 >> 4);
                b[4] = u8(v1 >> 12);
                b[5] = u8(v2);
                b[6] = u8(v2 >> 8);
                b[7] = u8((v2 >> 16) | ((v3 & 0xfu) << 4));
                b[8] = u8(v3 >> 4);
                b[9] = u8(v3 >> 12);
            }
        }
        for (size_t i = 0; i < m; i++) {
            for (size_t j = 0; j < i; j++) {
                if (code[i][0] == code[j][0] && code[i][1] == code[j][1]) {
                    auto& s = points[rows[i]];
                    auto& t = points[rows[j]];
                    if (s.x != t.x || s.y != t.y || s.z != t.z) meta &= ~kDistinctFlag;
                }
            }
        }
        memcpy(q, &hs, 8);
        memcpy(q + 8, &ht, 8);
        memcpy(q + 16, &meta, 4);

        LeafKind kind = (m <= 32) ? LEAF_FAST32 : LEAF_FAST64;
        Rect r = cellRect(c);
        int bad = 0, probes = 0;
        double x[2];
        u32 out[10];
        for (size_t i = 0; i < l.size() && probes < 5; i++) {
            if (!l.own[i]) continue;
            bad += !(kind == LEAF_FAST32
                ? Index::fastTier<8>(q, vld1q_f64(pos[i]), out)
                : Index::fastTier<16>(q, vld1q_f64(pos[i]), out));
            probes++;
        }
        for (int i = 0; probes < 5 && i < 5; i++) {
            if (!i && probes) break;
            double a = r.a0 + (0.1 + 0.2 * i) * (r.a1 - r.a0);
            double b = r.b0 + (0.1 + 0.2 * ((i * 3) % 5)) * (r.b1 - r.b0);
            plane(liftFace(c.face, a, b, std::sqrt(std::max(0.3, 1.0 - a * a - b * b))), x);
            bad += !(kind == LEAF_FAST32
                ? Index::fastTier<8>(q, vld1q_f64(x), out)
                : Index::fastTier<16>(q, vld1q_f64(x), out));
            probes++;
        }
        if (2 * bad > probes && (meta & kDistinctFlag)) {
            bool twins = false;
            for (size_t i = 0; i < m; i++) {
                for (size_t j = 0; j < i; j++) {
                    twins |= (code[i][0] == code[j][0] && code[i][1] == code[j][1]);
                }
            }
            if (!twins) {
                filled[cold] = savedFilled;
                used = savedUsed;
                return false;
            }
        }
        entry = makeLeaf(kind, at);
        ix.cells[kind]++;
        ix.listed += m;
        return true;
    }

    Node leaf(const Cell& c, const List& l) {
        u32 entry;
        size_t m = l.size();
        bool cold = !owns(l);
        u32 tag = cold ? kColdLeaf : kHotLeaf;
        if (m > size_t(kMaxList) || used > hardBytes) return tree();
        if (leafFast(c, l, cold, entry)) return {{tag, entry}};
        u32 at = place(exactBytes(m), cold);
        u8* q = &data[cold][size_t(at) * 16];
        u64 count = m;
        memcpy(q, &count, 8);
        memcpy(q + 8, l.x.data(), 8 * m);
        memcpy(q + 8 + 8 * m, l.y.data(), 8 * m);
        memcpy(q + 8 + 16 * m, l.z.data(), 8 * m);
        for (size_t i = 0; i < m; i++) {
            memcpy(q + 8 + 24 * m + 4 * i, &points[l.row[i]].id, 4);
        }
        ix.cells[LEAF_EXACT]++;
        return {{tag, makeLeaf(LEAF_EXACT, at)}};
    }

    Node tree() {
        needTree = true;
        ix.cells[LEAF_TREE]++;
        return {{kHotLeaf, makeLeaf(LEAF_TREE, 0)}};
    }

    void defer(u32 node, const Cell& c, const List& l) {
        double area = diagonal;
        double mass = 10.0 * area / (3.14 * tenth) + 0.1 * n * area / 12.6;
        later.push({mass / l.size(), node, c, l.row});
    }

    static void claim(const Cell& c, int s, const List& parent, vector<u8>& own) {
        Rect r = cellRect(halfCell(c, 0));
        int axis = kAxes[c.face / 2][c.depth & 1];
        const vector<double>& x = (axis == 0) ? parent.x : (axis == 1 ? parent.y : parent.z);
        double cut = (c.depth & 1) ? r.b1 : r.a1;
        own.resize(parent.size());
        for (size_t i = 0; i < own.size(); i++) {
            own[i] = parent.own[i] & ((x[i] >= cut) == (s == 1));
        }
    }

    bool survey(const Cell& c, const List& l, int levels) {
        if (!levels || c.depth >= kMaxDepth) {
            for (u32 r : l.row) if (stamp[r] != mark) { stamp[r] = mark; met++; }
            return met <= size_t(kMaxList);
        }
        for (int s = 0; s < 2; s++) {
            Cell k = halfCell(c, s);
            if (!cellReachable(k)) continue;
            reduce(k, l, l.own, sub[levels]);
            if (!survey(k, sub[levels], levels - 1)) return false;
        }
        return true;
    }

    bool tighten(const Cell& c, List& l) {
        if (stamp.empty()) stamp.resize(n);
        ++mark;
        met = 0;
        if (!survey(c, l, PNEON_TIGHT)) return false;
        List& t = sub[0];
        t.clear();
        for (size_t i = 0; i < l.size(); i++) {
            if (stamp[l.row[i]] == mark) t.add(l, i);
        }
        std::swap(l, t);
        return true;
    }

    static bool owns(const List& l) {
        return std::find(l.own.begin(), l.own.end(), 1) != l.own.end();
    }

    u32 fresh() {
        nodes.push_back({{kHotLeaf, makeLeaf(LEAF_TREE, 0)}});
        return u32(nodes.size() - 1);
    }

    void grow(u32 me, const Cell& c, const List& parent, vector<u8>& own) {
        if (!cellReachable(c)) return;
        List& l = stack[c.depth];
        done += parent.size();
        reduce(c, parent, own, l);
        bool mine = owns(l);
        if (mine && l.size() > 10 && l.size() <= size_t(kMaxList) * 4 / 3) tighten(c, l);
        if (l.size() > size_t(kMaxList) && c.depth < kMaxDepth && used < hardBytes && done < maxWork) {
            if (!mine) {
                defer(me, c, l);
                return;
            }
            for (int s = 0; s < 2; s++) {
                claim(c, s, l, own);
                u32 kid = fresh();
                if (!s) nodes[me].kid[0] = kid;
                else nodes[me].kid[1] = kid;
                grow(kid, halfCell(c, s), l, own);
            }
        } else {
            nodes[me] = leaf(c, l);
        }
    }

    void fill() {
        List in, out;
        vector<u8> own;
        while (!later.empty()) {
            Pending p = later.top();
            later.pop();
            if (used >= softBytes || done >= maxWork || p.cell.depth == kMaxDepth) {
                nodes[p.node] = tree();
                continue;
            }
            in.clear();
            for (u32 r : p.rows) in.add(points[r], r);
            own.assign(in.size(), 0);
            for (int s = 0; s < 2; s++) {
                Cell k = halfCell(p.cell, s);
                u32 kid = fresh();
                nodes[p.node].kid[s] = kid;
                if (!cellReachable(k)) continue;
                done += in.size();
                reduce(k, in, own, out);
                if (out.size() > size_t(kMaxList)) defer(kid, k, out);
                else nodes[kid] = leaf(k, out);
            }
        }
    }

    bool isLeaf(u32 v) const { return nodes[v].kid[0] >= kColdLeaf; }

    size_t countSubtree(u32 v) const {
        if (isLeaf(v)) return 1;
        return 1 + countSubtree(nodes[v].kid[0]) + countSubtree(nodes[v].kid[1]);
    }

    u32 coldShift16 = 0;
    u32 entryOf(u32 v) const {
        u32 e = nodes[v].kid[1];
        if (nodes[v].kid[0] == kColdLeaf) {
            u32 kind = (e >> 28) & 7u;
            u32 off = (e & kOffMask) + coldShift16;
            return makeLeaf(LeafKind(kind), off);
        }
        return e;
    }

    void emit(u32 node, size_t slot) {
        if (isLeaf(node)) {
            ix.trie[slot] = entryOf(node);
            return;
        }
        vector<u32> level{node}, next;
        int bits = 0;
        for (int b = 1; b <= 16; b++) {
            next.clear();
            size_t freshCnt = 0;
            for (u32 v : level) {
                for (int s = 0; s < 2; s++) {
                    bool lf = isLeaf(v);
                    next.push_back(lf ? v : nodes[v].kid[s]);
                    freshCnt += !lf;
                }
            }
            if (b > 1 && freshCnt * PNEON_FILL < next.size()) break;
            level.swap(next);
            bits = b;
        }
        size_t base = ix.trie.size();
        if (base / 2 > 0x3ffffffu) throw std::length_error("point-neon trie too large");
        ix.trie.resize(base + level.size());
        ix.trie[slot] = (u32(bits) << 26) | u32(base / 2);
        for (size_t i = 0; i < level.size();) {
            size_t j = i + 1;
            while (j < level.size() && level[j] == level[i]) j++;
            if (isLeaf(level[i])) {
                std::fill(ix.trie.begin() + base + i, ix.trie.begin() + base + j, entryOf(level[i]));
            } else {
                emit(level[i], base + i);
            }
            i = j;
        }
    }

    void run() {
        List all;
        all.x.reserve(n); all.y.reserve(n); all.z.reserve(n);
        all.row.reserve(n); all.own.reserve(n);
        for (size_t i = 0; i < n; i++) all.add(points[i], u32(i));

        softBytes = size_t(PNEON_BYTES) * n + 65536;
        hardBytes = 2 * softBytes;
        maxWork = size_t(PNEON_WORK) * (n + std::min<size_t>(n, 100000));

        u32 root[6];
        vector<u8> face(n), own(n);
        for (size_t i = 0; i < n; i++) face[i] = u8(locateKey(points[i]).face);
        for (u32 f = 0; f < 6; f++) {
            for (size_t i = 0; i < n; i++) own[i] = (face[i] == f);
            root[f] = fresh();
            own.resize(n);
            grow(root[f], {f, 0, 0}, all, own);
            own.resize(n);
        }
        fill();

        ix.work = double(done) / n;
        all = {};
        stack.clear();
        stack.shrink_to_fit();

        size_t hotAligned = (filled[0] + 127u) & ~size_t(127);
        coldShift16 = u32(hotAligned / 16);

        int faceTop[6];
        size_t rootTotal = 0;
        for (u32 f = 0; f < 6; f++) {
            size_t subCnt = countSubtree(root[f]);
            int top = 1;
            while (top < PNEON_MAX_TOP && (size_t(1) << top) <= subCnt * 2) top++;
            faceTop[f] = top;
            ix.faceBase[f] = u32(rootTotal);
            ix.faceShift[f] = u8(64 - top);
            rootTotal += (size_t(1) << top);
        }
        ix.trie.assign(rootTotal, 0);
        for (u32 f = 0; f < 6; f++) {
            int top = faceTop[f];
            size_t base = ix.faceBase[f];
            for (size_t i = 0; i < (size_t(1) << top); i++) {
                u32 v = root[f];
                for (int b = top - 1; b >= 0 && !isLeaf(v); b--) {
                    v = nodes[v].kid[(i >> b) & 1];
                }
                emit(v, base + i);
            }
        }

        int bits = 4;
        while ((size_t(1) << bits) < n + n / 4) bits++;
        ix.slotShift = 64 - bits;
        ix.slots.assign(size_t(1) << bits, ~0u);
        size_t mask = ix.slots.size() - 1;
        for (size_t i = 0; i < n; i++) {
            size_t s = (points[i].id * 0x9E3779B97F4A7C15ull) >> ix.slotShift;
            while (ix.slots[s] != ~0u) s = (s + 1) & mask;
            ix.slots[s] = u32(i);
        }

        if (needTree) {
            ix.order.resize(n);
            for (size_t i = 0; i < n; i++) ix.order[i] = u32(i);
            ix.plant(1, 0, n);
        }

        size_t totalArena = hotAligned + filled[1];
        ix.arenaBytes = (totalArena + kSlack + 16383u) & ~size_t(16383);
        ix.arena = static_cast<u8*>(aligned_alloc(16384, ix.arenaBytes));
        if (!ix.arena) throw std::bad_alloc();
        if (filled[0]) memcpy(ix.arena, data[0].data(), filled[0]);
        if (hotAligned > filled[0]) memset(ix.arena + filled[0], 0, hotAligned - filled[0]);
        if (filled[1]) memcpy(ix.arena + hotAligned, data[1].data(), filled[1]);
        memset(ix.arena + totalArena, 0, ix.arenaBytes - totalArena);
        data[0] = {};
        data[1] = {};

#ifndef PNEON_NO_WARM
        u64 sum = 0;
        for (size_t i = (totalArena + 127) / 128; i--;) sum += ix.arena[i * 128];
        asm volatile("" : : "r"(sum));
#endif
        nodes = {};
        ix.trie = vector<u32>(ix.trie);
    }
};

inline Index* make(const Point* p, size_t n) {
    auto start = std::chrono::steady_clock::now();
    auto ix = std::make_unique<Index>();
    ix->points = p;
    ix->n = n;
    Builder(*ix).run();
    ix->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (getenv("PNEON_STATS")) {
        size_t totalFast = ix->cells[0] + ix->cells[1];
        fprintf(stderr,
                "pneon n=%zu build=%.2fs work/pt=%.0f B/pt=%.1f (arena %.1f trie %.1f) "
                "fast=%zu [32:%zu 64:%zu] exact=%zu tree=%zu mean=%.1f\n",
                n, ix->seconds, ix->work, double(ix->bytes()) / n,
                double(ix->arenaBytes) / n, 4.0 * ix->trie.size() / n,
                totalFast, ix->cells[0], ix->cells[1],
                ix->cells[LEAF_EXACT], ix->cells[LEAF_TREE],
                double(ix->listed) / std::max<size_t>(1, totalFast));
    }
    return ix.release();
}

} // namespace pneon
