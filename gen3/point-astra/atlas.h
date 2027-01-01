#pragma once
// Included by entry.cpp (and white-box tests) after api.h and std headers.
#include <memory>
#include "prefix.h"
#include <stdexcept>
#ifndef ATLAS_ROWS
#define ATLAS_ROWS 12      // SIMD rows per list: 8, 12 or 16
#endif
#ifndef ATLAS_BYTES
#define ATLAS_BYTES 90     // record budget, bytes per point
#endif
#ifndef ATLAS_WORK
#define ATLAS_WORK 600     // construction budget, candidates examined per point
#endif
#ifndef ATLAS_TIGHT
#define ATLAS_TIGHT 4      // levels of subcells used to tighten a final list
#endif
#ifndef ATLAS_FILL
#define ATLAS_FILL 40      // widen a trie node while 1 in this many slots is distinct
#endif
#define ATLAS_INLINE inline __attribute__((always_inline))
#define ATLAS_COLD __attribute__((noinline, cold))
namespace atlas {
using std::vector;
using u8 = uint8_t; using u32 = uint32_t; using u64 = uint64_t;

// ---------------------------------------------------------------- geometry
// A direction belongs to the cube face of its largest |component|. The face
// frame is (a,b,m): two minor components and |major|.

// (s,t) are stereographic coordinates (a,b)/(1+m); key interleaves the bits of
// (a,b) itself, a first, most significant bit first.
struct Place { float64x2_t st; u32 face; u64 key; };

// Minor components stay below sqrt(1/2). The factor keeps the top below 2^32.
constexpr double cellScale = 0x1p31 * 1.4142135623730951 * (1 - 0x1p-30);
alignas(8) constexpr u8 axes[3][2] = {{1, 2}, {2, 0}, {0, 1}};

ATLAS_INLINE Place locate(const Point& q) {
    // Magnitudes compare correctly as integers, avoiding FP to GPR transfers.
    const double* c = &q.x;
    u64 x, y, z;
    memcpy(&x, c, 8); memcpy(&y, c + 1, 8); memcpy(&z, c + 2, 8);
    u64 ax = x << 1, ay = y << 1, az = z << 1;
    u32 i = ay > ax; u64 best = ay > ax ? ay : ax, sign = ay > ax ? y : x;
    i = az > best ? 2 : i; sign = az > best ? z : sign;
    float64x2_t ab = vcombine_f64(vld1_f64(c + axes[i][0]), vld1_f64(c + axes[i][1]));
    float64x2_t m = vabsq_f64(vld1q_dup_f64(c + i));
    uint64x2_t g = vcvtq_u64_f64(vfmaq_n_f64(vdupq_n_f64(0x1p31), ab, cellScale));
    // Carryless squaring spreads the bits.
    uint64x2_t lo = vreinterpretq_u64_p128(vmull_p64(vgetq_lane_p64(vreinterpretq_p64_u64(g), 0), vgetq_lane_p64(vreinterpretq_p64_u64(g), 0)));
    uint64x2_t hi = vreinterpretq_u64_p128(vmull_high_p64(vreinterpretq_p64_u64(g), vreinterpretq_p64_u64(g)));
    u64 key = vgetq_lane_u64(vorrq_u64(vaddq_u64(lo, lo), hi), 0);
    return {vdivq_f64(ab, vaddq_f64(m, vdupq_n_f64(1))), i * 2 + u32(sign >> 63), key};
}

// ----------------------------------------------------------------- formats
// Trie entry, 32 bits. Tag in the top two bits.
enum : u32 { INNER = 0, FAST = 1, EXACT = 2, TREE = 3 };
constexpr u32 lowbits = (1u << 30) - 1;
// INNER: 5 bits log2(fanout), 25 bits child base / 2. Others: record offset / 8.

// FAST record. Coordinates are 24-bit offsets along (s,t) from an origin, in
// units of width * 2^-24. Position errors stay below 2^-25 width per axis.
// Header, then per four candidates 12 bytes of a and 12 of b, then the IDs.
struct Head { double s, t; float inverse; u32 count; }; // origin / width, 1 / width (a power of two)
static_assert(sizeof(Head) == 24);
constexpr u32 countMask = 127, distinctFlag = 128; // equal codes <=> equal points

// EXACT record: u64 count, x[n], y[n], z[n], then ids.

// Fast-path error model in units of width (see README for the derivation).
// Root keys carry at most delta = 2^-21.2 absolute error from positions plus a
// few roundings. So keys d < e are certainly ordered if e - d > errLinear sqrt(e) + errRel e.
// since 4 delta < errLinear. Evaluated without a root as (e(1-errRel) - d)^2 > errLinear^2 e.
constexpr float errLinear = 0x1p-19f, errRel = 0x1.8p-17f;
constexpr u32 padding = 0x7f000000; // finite, so its margins never become NaN
constexpr double minWidth = 0x1p-26, maxWidth = .25, maxOffset = 4;

struct Hit {
    double d; u32 id;
    bool operator<(const Hit& o) const { return d < o.d || (d == o.d && id < o.id); }
};
struct Top {
    Hit h[10]; int n = 0;
    ATLAS_INLINE void add(Hit v) {
        if (n == 10) { if (!(v < h[9])) return; } else ++n;
        int i = n - 1;
        while (i && v < h[i - 1]) { h[i] = h[i - 1]; --i; }
        h[i] = v;
    }
    double worst() const { return n == 10 ? h[9].d : DBL_MAX; }
};

// ---------------------------------------------------------- sorting network
using V = uint32x4_t; using u64x = uint64x2_t;
ATLAS_INLINE void cx(V& a, V& b) { V t = vminq_u32(a, b); b = vmaxq_u32(a, b); a = t; }
alignas(16) constexpr u8 backward[16] = {12,13,14,15, 8,9,10,11, 4,5,6,7, 0,1,2,3};
ATLAS_INLINE V rev(V a) { return vreinterpretq_u32_u8(vqtbl1q_u8(vreinterpretq_u8_u32(a), vld1q_u8(backward))); }
ATLAS_INLINE void transpose(V& a, V& b, V& c, V& d) {
    V p = vzip1q_u32(a, c), q = vzip2q_u32(a, c), r = vzip1q_u32(b, d), s = vzip2q_u32(b, d);
    a = vzip1q_u32(p, r); b = vzip2q_u32(p, r); c = vzip1q_u32(q, s); d = vzip2q_u32(q, s);
}
ATLAS_INLINE void finish(V& a, V& b) { // sort two bitonic 4-sequences
    u64x x = vreinterpretq_u64_u32(a), y = vreinterpretq_u64_u32(b);
    V p = vreinterpretq_u32_u64(vtrn1q_u64(x, y)), q = vreinterpretq_u32_u64(vtrn2q_u64(x, y));
    cx(p, q);
    V r = vtrn1q_u32(p, q), s = vtrn2q_u32(p, q);
    cx(r, s);
    a = vzip1q_u32(r, s); b = vzip2q_u32(r, s);
}
// Smallest 12 of two sorted 12-runs. min(a[i], b[11-i]) is bitonic; four virtual
// zeros in front make it a 16-input bitonic merge with the idle exchanges removed.
ATLAS_INLINE void merge12(V a[3], const V b[3]) {
    V p = vminq_u32(a[0], rev(b[2])), q = vminq_u32(a[1], rev(b[1])), r = vminq_u32(a[2], rev(b[0]));
    cx(p, r); cx(q, r);
    V r2 = r; finish(p, q); finish(r, r2);
    a[0] = p; a[1] = q; a[2] = r;
}
#include "networks.h"
constexpr int Rows = ATLAS_ROWS, maxList = 4 * Rows;
constexpr u32 laneMask = Rows > 8 ? 63 : 31;
// Smallest 12 of 4*Rows keys, ascending.
template<int Rows = ATLAS_ROWS> ATLAS_INLINE void smallest(V k[Rows], V out[3]) {
    columns<Rows>(k);
    transpose(k[0], k[1], k[2], k[3]); transpose(k[4], k[5], k[6], k[7]);
    V last[4]; // rows past the twelfth cannot reach the output
    if constexpr (Rows > 8) { transpose(k[8], k[9], k[10], k[11]); for (int i = 0; i < 4; i++) last[i] = k[8 + i]; }
    else for (auto& v : last) v = vdupq_n_u32(~0u);
    V a[3] = {k[0], k[4], last[0]}, b[3] = {k[1], k[5], last[1]};
    V c[3] = {k[2], k[6], last[2]}, d[3] = {k[3], k[7], last[3]};
    merge12(a, b); merge12(c, d); merge12(a, c);
    out[0] = a[0]; out[1] = a[1]; out[2] = a[2];
}
alignas(16) constexpr u8 unpack[16] = {255,0,1,2, 255,3,4,5, 255,6,7,8, 255,9,10,11};
constexpr int laneShift = Rows > 8 ? 26 : 27;
struct SlotTable { // slot numbers in the top bits
    alignas(128) u32 top[maxList];
    constexpr SlotTable() : top() { for (u32 i = 0; i < u32(maxList); i++) top[i] = i << laneShift; }
};
constexpr SlotTable slotTable;

// ------------------------------------------------------------------- index
struct Box { double lo[3], hi[3]; };

#include "bands.h"
struct Index {
    Bands bands;
    const Point* points; size_t n;
    int topShift = 0;
    vector<u32> trie;
    u8* arena = nullptr; size_t arenaBytes = 0;
    vector<u32> slots; int slotShift = 0;  // id -> input row, open addressing
    vector<u32> order; vector<Box> boxes;  // fallback tree, normally empty
    // build statistics
    size_t cells[4] = {}, listed = 0; double seconds = 0, work = 0;
    ~Index() { free(arena); }

    size_t bytes() const {
        return sizeof *this + bands.bytes() + (trie.capacity() + slots.capacity() + order.capacity()) * 4 +
               arenaBytes + boxes.capacity() * sizeof(Box);
    }
    const Point& row(u32 id) const {
        size_t mask = slots.size() - 1, i = (id * 0x9E3779B97F4A7C15ull) >> slotShift;
        for (;; i = (i + 1) & mask) if (points[slots[i]].id == id) return points[slots[i]];
    }
    ATLAS_INLINE u32 find(const Place& w) const {
        u64 key = w.key;
        const u32* t = trie.data();
        u32 e = t[(u64(w.face) << (64 - topShift)) | key >> topShift];
        key <<= 64 - topShift;
        while (!(e >> 30)) {
            int bits = e >> 25;
            e = t[size_t(e & 0x1ffffff) * 2 + (key >> (64 - bits))];
            key <<= bits;
        }
        return e;
    }
    ATLAS_INLINE void query(const Point& q, u32 out[10]) const {
        if (bands.active()) {
            if (!bands.query(q, out)) exact(TREE << 30, nullptr, q, out);
            return;
        }
        Place w = locate(q);
        u32 e = find(w);
        const u8* r = arena + size_t(e & lowbits) * 8;
        if (__builtin_expect(e >> 30 == FAST, 1)) {
            if (__builtin_expect(!fast(r, w.st, out), 0)) careful(r, w.st, q, out);
        } else exact(e, r, q, out);
    }
    // Ranking keys for all candidate groups. For stereographic images P, Q the
    // squared chord is 4|P-Q|^2 / ((1+|P|^2)(1+|Q|^2)). Drop the common factor
    // and expand 1+|P|^2 around Q, with lengths in record widths.
    static ATLAS_INLINE void distances(const u8* r, float64x2_t st, float32x4_t d[Rows]) {
        const Head* h = reinterpret_cast<const Head*>(r);
        float32x2_t inv = vld1_dup_f32(&h->inverse);
        float32x2_t width = vdiv_f32(vdup_n_f32(1), inv);
        float32x2_t q = vcvt_f32_f64(vfmaq_f64(vnegq_f64(vld1q_f64(&h->s)), st, vcvt_f64_f32(inv)));
        float32x2_t f = vcvt_f32_f64(st), slope = vmul_f32(vadd_f32(f, f), width);
        float32x2_t ff = vmul_f32(f, f), ww = vmul_f32(width, width);
        float32x4_t one = vdupq_lane_f32(vadd_f32(vdup_n_f32(1), vpadd_f32(ff, ff)), 0);
        float32x4_t qs = vdupq_lane_f32(q, 0), qt = vdupq_lane_f32(q, 1);
        uint8x16_t shuf = vld1q_u8(unpack);
        const u8* c = r + sizeof(Head);
#pragma clang loop unroll(full)
        for (int i = 0; i < Rows; i++, c += 24) {
            // Byte j+1 of each lane; the zero low byte leaves a 24-bit fraction.
            float32x4_t ps = vcvtq_n_f32_u32(vreinterpretq_u32_u8(vqtbl1q_u8(vld1q_u8(c), shuf)), 32);
            float32x4_t pt = vcvtq_n_f32_u32(vreinterpretq_u32_u8(vqtbl1q_u8(vld1q_u8(c + 12), shuf)), 32);
            float32x4_t x = vsubq_f32(ps, qs), y = vsubq_f32(pt, qt);
            float32x4_t g = vfmaq_f32(vmulq_f32(x, x), y, y);
            float32x4_t w = vfmaq_lane_f32(vfmaq_lane_f32(one, x, slope, 0), y, slope, 1);
            d[i] = vdivq_f32(g, vfmaq_lane_f32(w, g, ww, 0));
        }
    }
    static ATLAS_INLINE bool fast(const u8* r, float64x2_t st, u32 out[10]) {
        for (size_t i = 0; i < sizeof(Head) + 10 * maxList; i += 128) __builtin_prefetch(r + i);
        const Head* h = reinterpret_cast<const Head*>(r);
        float32x4_t d[Rows]; V k[Rows], s[3];
        distances(r, st, d);
        u32 n = h->count & countMask;
        // Replace the low key bits by the slot number. Slots past the count become
        // huge. The opaque pointer keeps the table in paired loads.
        const u32* slot = slotTable.top; asm("" : "+r"(slot));
        V last = vdupq_n_u32((n - 1) << laneShift), pad = vdupq_n_u32(padding), low = vdupq_n_u32(laneMask);
#pragma clang loop unroll(full)
        for (int i = 0; i < Rows; i++) {
            V lane = vld1q_u32(slot + 4 * i);
            V bits = vbslq_u32(vcgtq_u32(lane, last), pad, vreinterpretq_u32_f32(d[i]));
            k[i] = vsriq_n_u32(bits, lane, laneShift);
        }
        smallest(k, s);
        const u8* ids = r + sizeof(Head) + 6 * ((n + 3) & ~3u);
        alignas(16) u32 rank[12];
        for (int i = 0; i < 3; i++) vst1q_u32(rank + 4 * i, vshlq_n_u32(vandq_u32(s[i], low), 2));
#pragma clang loop unroll(full)
        for (int i = 0; i < 10; i++) memcpy(out + i, ids + rank[i], 4);
        // Certificate: every consecutive gap through rank 11 beats the error.
        V next[3] = {vextq_u32(s[0], s[1], 1), vextq_u32(s[1], s[2], 1), vextq_u32(s[2], s[2], 1)};
        V good[3];
        for (int i = 0; i < 3; i++) {
            float32x4_t lo = vreinterpretq_f32_u32(vbicq_u32(s[i], low));
            float32x4_t hi = vreinterpretq_f32_u32(vbicq_u32(next[i], low));
            float32x4_t gap = vfmaq_n_f32(vnegq_f32(lo), hi, 1 - errRel);
            good[i] = vandq_u32(vcgtzq_f32(gap), vcgtq_f32(vmulq_f32(gap, gap), vmulq_n_f32(hi, errLinear * errLinear)));
        }
        V ok = vandq_u32(vandq_u32(good[0], good[1]), vcombine_u32(vget_low_u32(good[2]), vdup_n_u32(~0u)));
        return vminvq_u32(ok) != 0;
    }
    // Resolve only clusters whose approximate distances overlap.
    ATLAS_COLD void careful(const u8* r, float64x2_t st, const Point& q, u32 out[10]) const {
        const Head* h = reinterpret_cast<const Head*>(r);
        u32 n = h->count & countMask;
        bool distinct = h->count & distinctFlag;
        float32x4_t d4[Rows]; distances(r, st, d4);
        float d[maxList]; memcpy(d, d4, sizeof d);
        const u8* c = r + sizeof(Head);
        const u8* ids = c + 6 * ((n + 3) & ~3u);
        auto id = [&](u32 i) { u32 v; memcpy(&v, ids + 4 * i, 4); return v; };
        auto same = [&](u32 i, u32 j) {
            const u8* p = c + i / 4 * 24 + i % 4 * 3; const u8* s = c + j / 4 * 24 + j % 4 * 3;
            return !memcmp(p, s, 3) && !memcmp(p + 12, s + 12, 3);
        };
        u32 at[maxList];
        for (u32 i = 0; i < n; i++) at[i] = i;
        std::sort(at, at + n, [&](u32 i, u32 j) { return d[i] < d[j]; });
        for (u32 i = 0; i < 10;) {
            u32 j = i + 1; bool dup = distinct;
            for (; j < n; j++) {
                float hi = d[at[j]];
                if (hi - d[at[j - 1]] > errLinear * std::sqrt(hi) + errRel * hi) break;
                dup = dup && same(at[i], at[j]);
            }
            Hit g[maxList];
            for (u32 k = i; k < j; k++) {
                u32 v = id(at[k]);
                g[k - i] = {dup ? 0. : j == i + 1 ? 0. : dist2(row(v), q), v};
            }
            std::sort(g, g + (j - i));
            for (u32 k = i; k < j && k < 10; k++) out[k] = g[k - i].id;
            i = j;
        }
    }
    ATLAS_COLD void exact(u32 e, const u8* r, const Point& q, u32 out[10]) const {
        Top top;
        if (e >> 30 == EXACT) {
            size_t n = *reinterpret_cast<const u64*>(r);
            const double* x = reinterpret_cast<const double*>(r + 8);
            const u32* id = reinterpret_cast<const u32*>(x + 3 * n);
            for (size_t i = 0; i < n; i++)
                top.add({dist2({x[i], x[i + n], x[i + 2 * n], 0}, q), id[i]});
        } else if (!order.empty()) descend(1, 0, n, q, top);
        else for (size_t i = 0; i < n; i++) top.add({dist2(points[i], q), points[i].id}); // not reached
        for (int i = 0; i < 10; i++) out[i] = top.h[i].id;
    }
    // Implicit median tree for cells whose candidate set cannot be shortened.
    static double lower(const Box& b, const Point& q) {
        double s[3]; const double* c = &q.x;
        for (int i = 0; i < 3; i++) s[i] = std::max(0., std::max(b.lo[i] - c[i], c[i] - b.hi[i]));
        return ((s[0] * s[0] + s[1] * s[1]) + s[2] * s[2]);
    }
    void descend(size_t node, size_t lo, size_t hi, const Point& q, Top& top) const {
        if (hi - lo <= 16) {
            for (size_t i = lo; i < hi; i++) { const Point& p = points[order[i]]; top.add({dist2(p, q), p.id}); }
            return;
        }
        size_t mid = lo + (hi - lo) / 2;
        double l = lower(boxes[2 * node], q), r = lower(boxes[2 * node + 1], q);
        bool flip = r < l;
        for (int s = 0; s < 2; s++) {
            bool right = flip != (s == 1);
            if ((right ? r : l) > top.worst()) continue;
            if (right) descend(2 * node + 1, mid, hi, q, top); else descend(2 * node, lo, mid, q, top);
        }
    }
    void plant(size_t node, size_t lo, size_t hi) {
        if (boxes.size() <= node) boxes.resize(node + 1);
        Box b{{9, 9, 9}, {-9, -9, -9}};
        for (size_t i = lo; i < hi; i++) for (int a = 0; a < 3; a++) {
            double v = (&points[order[i]].x)[a];
            b.lo[a] = std::min(b.lo[a], v); b.hi[a] = std::max(b.hi[a], v);
        }
        boxes[node] = b;
        if (hi - lo <= 16) return;
        int axis = 0;
        for (int a = 1; a < 3; a++) if (b.hi[a] - b.lo[a] > b.hi[axis] - b.lo[axis]) axis = a;
        size_t mid = lo + (hi - lo) / 2;
        std::nth_element(order.begin() + lo, order.begin() + mid, order.begin() + hi, [&](u32 i, u32 j) {
            return (&points[i].x)[axis] < (&points[j].x)[axis]; });
        plant(2 * node, lo, mid); plant(2 * node + 1, mid, hi);
    }
};
} // namespace atlas
#include "build.h"
