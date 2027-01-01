#pragma once
#include "../core/tree.h"
#include <cstdlib>
#include <memory>
#include <queue>
#include <utility>
// Carried over from gen4/opus/atlas.h. Records hold row numbers, so the caller's
// points are one step away, and queries are plain coordinates.
// Query side of an atlas: a directory of rectangular cells on the cube faces and,
// for each cell, one record with every point that can be among the ten nearest of
// some query inside. A lookup is a directory walk plus one parallel fetch.
#ifndef ATLAS_ROWS
#define ATLAS_ROWS 15 // most SIMD rows per record: 12, 15 or 18
#endif
#ifndef ATLAS_STRIDE
#define ATLAS_STRIDE 2 // lines from one line of a record to the next: 1 or 2
#endif
#define EARTH_INLINE inline __attribute__((always_inline))
#define EARTH_COLD __attribute__((noinline, cold))
namespace earth {
using std::vector; using core::Hit; using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t; using u64 = uint64_t;
using Spot = core::Point<3>; // a place as a unit vector
constexpr size_t lineBytes = 128; // Apple cache line
struct Site { double x, y, z; u32 id; }; // a place and its row, for building
inline double dist2(const Site& a, const Site& b) { double x = a.x - b.x, y = a.y - b.y, z = a.z - b.z; return (x * x + y * y) + z * z; }
struct Free { void operator()(void* p) const { free(p); } };
struct Block { // aligned bytes that count toward the index size, whole pages unless small
    std::unique_ptr<u8, Free> data; size_t size = 0;
    void allocate(size_t bytes) {
        size_t unit = bytes < 1 << 20 ? 128 : 16384; size = (bytes + unit - 1) & ~(unit - 1); data.reset(static_cast<u8*>(aligned_alloc(unit, size)));
        if (!data) throw std::bad_alloc(); memset(data.get(), 0, size);
    }
    const u8* get() const { return data.get(); }
};

struct Place { float64x2_t st; u32 face; u32 a, b; };
constexpr double cellScale = 0x1p31 * 1.4142135623730951 * (1 - 0x1p-30);
alignas(8) constexpr u8 axes[3][2] = {{1, 2}, {2, 0}, {0, 1}};

// Cube face, 32-bit cell address on each axis, stereographic image (a,b)/(1+m).
EARTH_INLINE Place locate(const double* c) {
    u64 x, y, z; // magnitudes compare correctly as integers
    memcpy(&x, c, 8); memcpy(&y, c + 1, 8); memcpy(&z, c + 2, 8);
    u64 ax = x << 1, ay = y << 1, az = z << 1;
    // Convert all three components while the largest is being found.
    auto grid = [](double v) { return vcvtd_u64_f64(__builtin_fma(v, cellScale, 0x1p31)); };
    u64 gx = grid(c[0]), gy = grid(c[1]), gz = grid(c[2]);
    bool second = ay > ax; u64 best = second ? ay : ax, sign = second ? y : x; bool third = az > best; sign = third ? z : sign;
    u32 i = third ? 2 : second; u64 a = third ? gx : second ? gz : gy, b = third ? gy : second ? gx : gz;
    float64x2_t ab = vcombine_f64(vld1_f64(c + axes[i][0]), vld1_f64(c + axes[i][1]));
    float64x2_t m = vabsq_f64(vld1q_dup_f64(c + i));
    return {vdivq_f64(ab, vaddq_f64(m, vdupq_n_f64(1))), i * 2 + u32(sign >> 63), u32(a), u32(b)};
}

// Directory words. Two tag bits, then for tables 3 + 3 bits of log2 size and 24
// bits of offset in units of four words.
//   INNER:  a table of directory words
//   LEAVES: one word with a line number, then 16-bit line offsets from it
//   RECORD: 30-bit line number
//   OPEN:   no record here, search the tree
enum : u32 { INNER = 0, LEAVES = 1, RECORD = 2, OPEN = 3 };
constexpr u32 lowbits = (1u << 30) - 1, none = ~0u; constexpr u16 openLeaf = 0xffff;

// A record is three or more cache lines. Each holds 8 bytes of head, then twelve
// candidates: three groups of 12 bytes of s and 12 of t, 24-bit offsets in units of
// width * 2^-24, then twelve IDs. Records are interleaved in pairs, so a record's
// lines are 256 bytes apart. On the M4 such lines arrive from memory about 30 ns
// sooner than adjacent ones (see stride.cpp).
constexpr int Rs = ATLAS_ROWS, maxLines = Rs / 3, perLine = 12, maxList = Rs * 4, minLines = 3;
constexpr size_t stride = ATLAS_STRIDE, lineStep = stride * lineBytes;
struct Head { double s, t, inverse; }; // origin / width, 1 / width; one word per line
// The inverse is a power of two whose lowest mantissa bits count the lines.
static_assert(sizeof(Head) == 24 && Rs % 3 == 0);
constexpr double minWidth = 0x1p-26, maxWidth = .25, maxOffset = 4;
constexpr u32 linesFor(size_t m) { return std::max<u32>(minLines, u32((m + perLine - 1) / perLine)); }

// Error model in widths, from gen2/atlas-opus: root keys carry at most 2^-21.2
// from positions, so keys d < e are ordered if e - d > errLinear sqrt(e) + errRel e.
constexpr float errLinear = 0x1p-19f, errRel = 0x1.4p-16f;
constexpr u32 padding = 0x7f000000; // finite, above any real key

using V = uint32x4_t; using u64x = uint64x2_t;
EARTH_INLINE void cx(V& a, V& b) { V t = vminq_u32(a, b); b = vmaxq_u32(a, b); a = t; }
// Twelve vectors whose lanes are bitonic, ascending then descending, become sorted:
// a 16-input merge with four virtual zeros in front.
EARTH_INLINE void ascend(V k[12]) {
    for (int i = 0; i < 4; i++) cx(k[i], k[i + 8]);
    for (int i = 4; i < 8; i++) cx(k[i], k[i + 4]);
    for (int i : {0, 1, 4, 5, 8, 9}) cx(k[i], k[i + 2]);
    for (int i : {0, 2, 4, 6, 8, 10}) cx(k[i], k[i + 1]);
}
#include "networks.h"
constexpr u32 laneMask = 127; // three bits of line, four of position
// Smallest 12 of 4*Rs keys, ascending. Sort each column, then merge columns without
// transposing: min(x[i], y[11-i]) holds the twelve smallest of two sorted columns.
// Lanes repeat each other's work, yet this has two thirds of the latency of
// merging inside vectors.
EARTH_INLINE void smallest(V k[Rs], V out[3]) {
    if constexpr (Rs <= 16) columns<Rs>(k);
    else { // sort twelve and the rest, then keep the twelve smallest of each column
        columns<12>(k); columns<Rs - 12>(k + 12);
        for (int i = 24 - Rs; i < 12; i++) k[i] = vminq_u32(k[i], k[23 - i]);
        ascend(k);
    }
    V m[12];
#pragma clang loop unroll(full)
    for (int i = 0; i < 12; i++) m[i] = vminq_u32(k[i], vrev64q_u32(k[11 - i]));
    ascend(m);
#pragma clang loop unroll(full)
    for (int i = 0; i < 12; i++) k[i] = vminq_u32(m[i], vextq_u32(m[11 - i], m[11 - i], 2));
    ascend(k);
    for (int i = 0; i < 3; i++) out[i] = vzip1q_u32(vzip1q_u32(k[4 * i], k[4 * i + 2]), vzip1q_u32(k[4 * i + 1], k[4 * i + 3]));
}
alignas(16) constexpr u8 unpack[16] = {255,0,1,2, 255,3,4,5, 255,6,7,8, 255,9,10,11};
struct Tables {
    alignas(128) u32 slot[maxList]; u32 pad[2 * maxLines];
    constexpr Tables() : slot(), pad() {
        for (u32 i = 0; i < u32(maxList); i++) slot[i] = i / perLine << 4 | i % perLine;
        for (u32 i = 0; i < 2 * u32(maxLines); i++) pad[i] = i < u32(maxLines) ? 0 : padding; // lines past the end
    }
};
constexpr Tables tables;

struct Atlas { // what queries read; storage is owned by Chart
    const u32* dir = nullptr; const u8* lines = nullptr; u64 topBits = 0;
    EARTH_INLINE u32 find(const Place& w) const { // line number, or none
        const u32* t = dir; int k = int(topBits);
        u64 a = u64(w.a) << 32, b = u64(w.b) << 32;
        u32 e = t[((u64(w.face) << k | a >> (64 - k)) << k) | b >> (64 - k)];
        a <<= k; b <<= k;
        for (;;) {
            int i = e >> 27 & 7, j = e >> 24 & 7;
            size_t slot = (a >> 1 >> (63 - i)) << j | b >> 1 >> (63 - j);
            const u32* table = t + size_t(e & 0xffffff) * 4;
            if (__builtin_expect(e >> 30 == LEAVES, 1)) {
                u16 v; memcpy(&v, reinterpret_cast<const u8*>(table + 1) + 2 * slot, 2);
                return __builtin_expect(v == openLeaf, 0) ? none : *table + v;
            }
            if (e >> 30) return e >> 30 == RECORD ? e & lowbits : none;
            e = table[slot]; a <<= i; b <<= j;
        }
    }
    // Ranking keys. For stereographic images P, Q the squared chord is
    // 4|P-Q|^2 / ((1+|P|^2)(1+|Q|^2)). Drop the common factor and expand 1+|P|^2
    // around Q, with lengths in widths. `scale` turns a squared chord into a key.
    // Reciprocal of a power of two, ignoring the line count.
    static EARTH_INLINE float widthOf(double inverse) { u64 v; memcpy(&v, &inverse, 8); u32 e = 0x3f800000u - ((u32(v >> 52) - 1023) << 23); float f; memcpy(&f, &e, 4); return f; }
    static EARTH_INLINE u32 linesOf(const Head& h) { u64 v; memcpy(&v, &h.inverse, 8); return v & 15; }
    static EARTH_INLINE Head head(const u8* r) {
        Head h; memcpy(&h.s, r, 8); memcpy(&h.t, r + lineStep, 8); memcpy(&h.inverse, r + 2 * lineStep, 8); return h;
    }
    static EARTH_INLINE float distances(const u8* r, const Head& h, float64x2_t st, float32x4_t d[Rs]) {
        float64x2_t inv = vdupq_n_f64(h.inverse);
        float32x2_t width = vdup_n_f32(widthOf(h.inverse));
        float32x2_t q = vcvt_f32_f64(vfmaq_f64(vnegq_f64(vcombine_f64(vdup_n_f64(h.s), vdup_n_f64(h.t))), st, inv));
        float32x2_t f = vcvt_f32_f64(st), slope = vmul_f32(vadd_f32(f, f), width);
        float32x2_t ff = vmul_f32(f, f), ww = vmul_f32(width, width);
        float32x2_t unit = vadd_f32(vdup_n_f32(1), vpadd_f32(ff, ff));
        float32x4_t one = vdupq_lane_f32(unit, 0), qs = vdupq_lane_f32(q, 0), qt = vdupq_lane_f32(q, 1);
        uint8x16_t shuf = vld1q_u8(unpack);
#pragma clang loop unroll(full)
        for (int i = 0; i < Rs; i++) { // a zero low byte leaves a 24-bit fraction
            const u8* c = r + size_t(i / 3) * lineStep + 8 + size_t(i % 3) * 24;
            float32x4_t ps = vcvtq_n_f32_u32(vreinterpretq_u32_u8(vqtbl1q_u8(vld1q_u8(c), shuf)), 32);
            float32x4_t pt = vcvtq_n_f32_u32(vreinterpretq_u32_u8(vqtbl1q_u8(vld1q_u8(c + 12), shuf)), 32);
            float32x4_t x = vsubq_f32(ps, qs), y = vsubq_f32(pt, qt);
            float32x4_t g = vfmaq_f32(vmulq_f32(x, x), y, y);
            float32x4_t w = vfmaq_lane_f32(vfmaq_lane_f32(one, x, slope, 0), y, slope, 1);
            d[i] = vdivq_f32(g, vfmaq_lane_f32(w, g, ww, 0));
        }
        return vget_lane_f32(vmul_f32(unit, vcvt_f32_f64(vmulq_n_f64(vmulq_f64(inv, inv), .25))), 0);
    }
    static constexpr size_t idAt(u32 slot) { return (slot >> 4) * lineStep + 80 + (slot & 15) * 4; }
    // Number of hits within the radius, or -1 if single precision cannot tell.
    EARTH_INLINE int fast(u32 line, const Place& w, float r2, u32 out[10]) const {
        const u8* r = lines + size_t(line) * lineBytes;
        for (size_t i = 0; i < maxLines; i++) __builtin_prefetch(r + i * lineStep);
        float32x4_t d[Rs]; V k[Rs], s[3], low = vdupq_n_u32(laneMask); Head h = head(r);
        float scale = distances(r, h, w.st, d);
        const Tables* t = &tables; asm("" : "+r"(t)); const u32* pad = t->pad + maxLines - linesOf(h);
#pragma clang loop unroll(full)
        for (int i = 0; i < Rs; i++) { // slot numbers replace the low key bits; absent lines become huge
            V key = vreinterpretq_u32_f32(d[i]);
            k[i] = vbslq_u32(low, vld1q_u32(t->slot + 4 * i), i < 3 * minLines ? key : vmaxq_u32(key, vld1q_dup_u32(pad + i / 3)));
        }
        smallest(k, s);
        alignas(16) u32 at[12];
        for (int i = 0; i < 3; i++) { // byte offsets of the IDs
            V line = vandq_u32(s[i], vdupq_n_u32(0x70)), pos = vandq_u32(s[i], vdupq_n_u32(15));
            vst1q_u32(at + 4 * i, vorrq_u32(vshlq_n_u32(pos, 2), vshlq_n_u32(line, stride == 2 ? 4 : 3)));
        }
#pragma clang loop unroll(full)
        for (int i = 0; i < 10; i++) memcpy(out + i, r + 80 + at[i], 4);
        // Ranks are proven if each lies surely inside or outside the radius and each
        // gap between two inside ranks beats the error. For any c > 0,
        // sqrt(e) <= (c + e / c) / 2. With c^2 the eleventh key, one linear bound
        // then serves all ranks: keys d < e are ordered if d < e * (1 - slope) - base.
        // A tiny c makes the bound useless, never wrong: nothing is then proven.
        float32x4_t f[3]; V inside[3], outside[3], good[3];
        for (int i = 0; i < 3; i++) f[i] = vreinterpretq_f32_u32(vbicq_u32(s[i], low));
        float R = std::min(r2 * scale, 1e18f), c = vgetq_lane_f32(vsqrtq_f32(vdupq_laneq_f32(f[2], 2)), 0);
        float base = errLinear * .5f * c, slope = errRel + errLinear * .5f / c * (1 + 0x1p-20f);
        float32x4_t near = vdupq_n_f32(R * (1 - slope) - base), far = vdupq_n_f32(slope < .5f ? (R + base) * (1 + 2 * slope) : INFINITY), limit = vdupq_n_f32(R);
        float32x4_t next[3] = {vextq_f32(f[0], f[1], 1), vextq_f32(f[1], f[2], 1), vextq_f32(f[2], f[2], 1)};
        for (int i = 0; i < 3; i++) {
            inside[i] = vcltq_f32(f[i], near); outside[i] = vcgtq_f32(f[i], far);
            V clear = vorrq_u32(vcltq_f32(f[i], vfmaq_n_f32(vdupq_n_f32(-base), next[i], 1 - slope)), vcgtq_f32(next[i], far));
            good[i] = vandq_u32(vorrq_u32(inside[i], outside[i]), clear);
        }
        V ok = vandq_u32(vandq_u32(good[0], good[1]), vcombine_u32(vget_low_u32(good[2]), vdup_n_u32(~0u)));
        if (__builtin_expect(vminvq_u32(ok) == 0, 0)) return -1;
        V beyond = vaddq_u32(vaddq_u32(vcgtq_f32(f[0], limit), vcgtq_f32(f[1], limit)), vcombine_u32(vget_low_u32(vcgtq_f32(f[2], limit)), vdup_n_u32(0)));
        return 10 + int(vaddvq_s32(vreinterpretq_s32_u32(beyond)));
    }
    static bool gap(float d, float e) { return e - d > errLinear * std::sqrt(e) + errRel * e; }
    // Rank the twelve smallest keys by exact distance, all read at once. Everything
    // else has a key of at least the twelfth, so the ten best are proven if each is
    // surely nearer than that. Otherwise, as with many ties, look at the whole record.
    EARTH_COLD size_t careful(u32 line, const Place& w, const Spot& q, double r2, const Spot* points, u32 out[10]) const {
        const u8* r = lines + size_t(line) * lineBytes; Head h = head(r);
        float32x4_t d4[Rs]; V k[Rs], s[3]; distances(r, h, w.st, d4);
        for (int i = 0; i < Rs; i++) { V key = vreinterpretq_u32_f32(d4[i]); k[i] = vbslq_u32(vdupq_n_u32(laneMask), vld1q_u32(tables.slot + 4 * i), u32(i) < 3 * linesOf(h) ? key : vdupq_n_u32(padding)); }
        smallest(k, s); u32 key[12], row[12]; memcpy(key, s, sizeof key); float d[maxList]; memcpy(d, d4, sizeof d);
        for (int i = 0; i < 12; i++) { memcpy(row + i, r + idAt(key[i] & laneMask), 4); __builtin_prefetch(points + row[i]); __builtin_prefetch(reinterpret_cast<const u8*>(points + row[i] + 1) - 1); }
        struct Near { Hit hit; float key; } near[12];
        for (int i = 0; i < 12; i++) { // insertion sort: the order is nearly right
            u32 slot = key[i] & laneMask; Near v{{core::dist2<3>(points[row[i]], q), row[i]}, d[(slot >> 4) * perLine + (slot & 15)]};
            int j = i; while (j && v.hit < near[j - 1].hit) { near[j] = near[j - 1]; j--; } near[j] = v;
        }
        u32 last = key[11] & ~laneMask; float rest, most = 0; memcpy(&rest, &last, 4); for (int i = 0; i < 10; i++) most = std::max(most, near[i].key);
        if (!(rest > most && gap(most, rest))) return crowded(line, w, q, r2, points, out);
        size_t got = 0; while (got < 10 && near[got].hit.d <= r2) out[got] = near[got].hit.id, got++;
        return got;
    }
    // Rank overlapping clusters, and those at the radius, by exact distance.
    EARTH_COLD size_t crowded(u32 line, const Place& w, const Spot& q, double r2, const Spot* points, u32 out[10]) const {
        const u8* r = lines + size_t(line) * lineBytes;
        float32x4_t d4[Rs]; Head h = head(r); float d[maxList], R = std::min(float(r2) * distances(r, h, w.st, d4), 1e18f); memcpy(d, d4, sizeof d);
        u32 n = linesOf(h) * perLine, at[maxList];
        for (u32 i = 0; i < n; i++) at[i] = i;
        std::sort(at, at + n, [&](u32 i, u32 j) { return d[i] < d[j]; });
        size_t got = 0;
        for (u32 i = 0; i < n && got < 10;) {
            u32 j = i + 1; while (j < n && !gap(d[at[j - 1]], d[at[j]])) j++;
            float lo = d[at[i]], hi = d[at[j - 1]];
            if (lo > R && gap(R, lo)) break;
            Hit g[maxList]; u32 m = 0; bool plain = j == i + 1 && hi < R && gap(hi, R);
            for (u32 k = i; k < j; k++) {
                u32 v; memcpy(&v, r + idAt(tables.slot[at[k]]), 4);
                double e = plain ? 0 : core::dist2<3>(points[v], q); if (plain || e <= r2) g[m++] = {e, v};
            }
            std::sort(g, g + m);
            for (u32 k = 0; k < m && got < 10; k++) out[got++] = g[k].id;
            i = j;
        }
        return got;
    }
};
struct Chart {
    Atlas view; vector<u32> dir; Block block;
    size_t cells = 0, open = 0, listed = 0; double work = 0;
    size_t bytes() const { return sizeof *this + dir.capacity() * 4 + block.size; }
};
} // namespace earth
