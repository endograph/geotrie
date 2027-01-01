#pragma once
// Query side. Included by entry.cpp after api.h and the std headers.
#define RW_INLINE inline __attribute__((always_inline))
#define RW_COLD __attribute__((noinline, cold))
namespace rows {
using std::vector;
using u8 = uint8_t; using u32 = uint32_t; using u64 = uint64_t;

// ---------------------------------------------------------------- geometry
// A direction belongs to the cube face of its largest |component|. The face
// frame is (a,b,m): two minor components and |major|. Cells are rectangles in
// (a,b), addressed by 32-bit integers per axis. Distances use the stereographic
// image (s,t) = (a,b)/(1+m).
struct Place { float64x2_t st; u32 face; u32 a, b; };
constexpr double cellScale = 0x1p31 * 1.4142135623730951 * (1 - 0x1p-30);
alignas(8) constexpr u8 axes[3][2] = {{1, 2}, {2, 0}, {0, 1}};

RW_INLINE Place locate(const Point& q) {
    const double* c = &q.x;
    u64 x, y, z; // magnitudes compare correctly as integers
    memcpy(&x, c, 8); memcpy(&y, c + 1, 8); memcpy(&z, c + 2, 8);
    u64 ax = x << 1, ay = y << 1, az = z << 1;
    u32 i = ay > ax; u64 best = ay > ax ? ay : ax, sign = ay > ax ? y : x;
    i = az > best ? 2 : i; sign = az > best ? z : sign;
    float64x2_t ab = vcombine_f64(vld1_f64(c + axes[i][0]), vld1_f64(c + axes[i][1]));
    float64x2_t m = vabsq_f64(vld1q_dup_f64(c + i));
    uint64x2_t g = vcvtq_u64_f64(vfmaq_n_f64(vdupq_n_f64(0x1p31), ab, cellScale));
    u64 both = vget_lane_u64(vreinterpret_u64_u32(vmovn_u64(g)), 0);
    return {vdivq_f64(ab, vaddq_f64(m, vdupq_n_f64(1))), i * 2 + u32(sign >> 63), u32(both), u32(both >> 32)};
}

// ----------------------------------------------------------------- formats
// Directory entry: two tag bits, then
//   INNER: 3 bits log2 rows, 3 bits log2 columns, 24 bits child base / 4
//   ROWS:   byte offset of a cell record
//   INLINE: a whole record with one run: 1 bit size class, 5 bits width, 24 bits row
//   EXACT:  offset into `lists`, or `useTree`
enum : u32 { INNER = 0, ROWS = 1, INLINE = 2, EXACT = 3 };
constexpr u32 lowbits = (1u << 30) - 1, useTree = lowbits;
// A row holds four points that are close together, stored once per layer:
// 4 x 24-bit s, 4 x 24-bit t, 4 x 32-bit id. A layer is (face, width). Codes are
// multiples of width * 2^-24 modulo width, so query - point is exact while it
// stays below width / 2, which the builder guarantees for every listed row.
constexpr size_t rowBytes = 40;
// A cell record is a u32 head (5 bits layer width, 2 bits size class, 23 bits
// "row i+1 starts a new run") and one 24-bit row number for each run.
constexpr int classRows[4] = {8, 12, 16, 24};
constexpr int maxRows = 24;
constexpr int minWidth = -23; // layer w has width 2^(w + minWidth)
struct Scale { double grid; float width, pad; }; // 2^32 / width, width

// Error model in units of width: keys d < e are ordered if
// e - d > errLinear sqrt(e) + errRel e. Derivation in README.
constexpr float errLinear = 0x1.9p-23f;
template <int R> constexpr int slotBits = R > 16 ? 7 : R > 8 ? 6 : 5;
template <int R> constexpr float errRel = float(1 << slotBits<R>) * 0x1p-23f + 0x1p-20f;

struct Hit {
    double d; u32 id;
    bool operator<(const Hit& o) const { return d < o.d || (d == o.d && id < o.id); }
};
struct Top {
    Hit h[10]; int n = 0;
    RW_INLINE void add(Hit v) {
        if (n == 10) { if (!(v < h[9])) return; } else ++n;
        int i = n - 1;
        while (i && v < h[i - 1]) { h[i] = h[i - 1]; --i; }
        h[i] = v;
    }
    double worst() const { return n == 10 ? h[9].d : DBL_MAX; }
};

// ---------------------------------------------------------- sorting network
using V = uint32x4_t; using u64x = uint64x2_t;
RW_INLINE void cx(V& a, V& b) { V t = vminq_u32(a, b); b = vmaxq_u32(a, b); a = t; }
alignas(16) constexpr u8 backward[16] = {12,13,14,15, 8,9,10,11, 4,5,6,7, 0,1,2,3};
RW_INLINE V rev(V a) { return vreinterpretq_u32_u8(vqtbl1q_u8(vreinterpretq_u8_u32(a), vld1q_u8(backward))); }
RW_INLINE void transpose(V& a, V& b, V& c, V& d) {
    V p = vzip1q_u32(a, c), q = vzip2q_u32(a, c), r = vzip1q_u32(b, d), s = vzip2q_u32(b, d);
    a = vzip1q_u32(p, r); b = vzip2q_u32(p, r); c = vzip1q_u32(q, s); d = vzip2q_u32(q, s);
}
RW_INLINE void finish(V& a, V& b) { // sort two bitonic 4-sequences
    u64x x = vreinterpretq_u64_u32(a), y = vreinterpretq_u64_u32(b);
    V p = vreinterpretq_u32_u64(vtrn1q_u64(x, y)), q = vreinterpretq_u32_u64(vtrn2q_u64(x, y));
    cx(p, q);
    V r = vtrn1q_u32(p, q), s = vtrn2q_u32(p, q);
    cx(r, s);
    a = vzip1q_u32(r, s); b = vzip2q_u32(r, s);
}
// Smallest 12 of two sorted 12-runs. min(a[i], b[11-i]) is bitonic; four virtual
// zeros in front make it a 16-input bitonic merge with the idle exchanges removed.
RW_INLINE void merge12(V a[3], const V b[3]) {
    V p = vminq_u32(a[0], rev(b[2])), q = vminq_u32(a[1], rev(b[1])), r = vminq_u32(a[2], rev(b[0]));
    cx(p, r); cx(q, r);
    V r2 = r; finish(p, q); finish(r, r2);
    a[0] = p; a[1] = q; a[2] = r;
}
#include "networks.h"
// Each column of k[0..11] becomes the ascending smallest 12 of its 24 values.
RW_INLINE void columns24(V* k) {
    columns<12>(k); columns<12>(k + 12);
    for (int i = 0; i < 12; i++) k[i] = vminq_u32(k[i], k[23 - i]);
    // The same merge, per column: positions 4..15 of a 16-input bitonic merge.
    for (int i = 0; i < 4; i++) cx(k[i], k[i + 8]);
    for (int i = 4; i < 8; i++) cx(k[i], k[i + 4]);
    for (int i : {0, 1, 4, 5, 8, 9}) cx(k[i], k[i + 2]);
    for (int i : {0, 2, 4, 6, 8, 10}) cx(k[i], k[i + 1]);
}
// Smallest 12 of 4*R keys, ascending.
template <int R> RW_INLINE void smallest(V* k, V out[3]) {
    if constexpr (R == 24) columns24(k); else columns<R>(k);
    transpose(k[0], k[1], k[2], k[3]); transpose(k[4], k[5], k[6], k[7]);
    V last[4];
    if constexpr (R > 8) { transpose(k[8], k[9], k[10], k[11]); for (int i = 0; i < 4; i++) last[i] = k[8 + i]; }
    else for (auto& v : last) v = vdupq_n_u32(~0u);
    V a[3] = {k[0], k[4], last[0]}, b[3] = {k[1], k[5], last[1]};
    V c[3] = {k[2], k[6], last[2]}, d[3] = {k[3], k[7], last[3]};
    merge12(a, b); merge12(c, d); merge12(a, c);
    out[0] = a[0]; out[1] = a[1]; out[2] = a[2];
}
alignas(16) constexpr u8 unpack[16] = {255,0,1,2, 255,3,4,5, 255,6,7,8, 255,9,10,11};
struct SlotTable {
    alignas(128) u32 at[4 * maxRows];
    constexpr SlotTable() : at() { for (u32 i = 0; i < 4 * maxRows; i++) at[i] = i; }
};
constexpr SlotTable slotTable;

// ------------------------------------------------------------------- index
struct Box { double lo[3], hi[3]; };
struct Branch { Box box; u32 lo, hi, right; }; // the left child comes next; right = 0 in leaves
struct Free { void operator()(void* p) const { free(p); } };

struct Index {
    const Point* points; size_t n;
    int topBits = 0;
    vector<u32> trie;                      // directory
    Scale scale[32] = {};
    std::unique_ptr<u8, Free> block;       // rows, then cell records
    size_t blockBytes = 0;
    const u8 *row = nullptr, *cell = nullptr;
    vector<double> lists;                  // EXACT lists: count, x[], y[], z[], ids
    vector<u32> source;                    // stored row, lane -> input index
    vector<u32> order;                     // input indices in tree order, kept with the tree
    vector<Branch> tree;                   // over `order`, kept if some cell needs it
    // build statistics
    size_t cells[4] = {}, classes[4] = {}, runs = 0, stored = 0, hotRows = 0, recordBytes = 0; double seconds = 0, work = 0;

    // Cells that contain points, their rows and their directory tables are kept
    // apart from what only empty space needs. Read that working set a few times, so
    // that the first queries find it in the cache as later ones would if it fits.
    size_t coldRowBytes = 0, warmRecordBytes = 0, warmTrie = 0; int sweeps = 2;
    void warm() const {
        u64 sum = 0;
        for (int k = 0; k < sweeps; k++) {
            for (const u8* p = row + coldRowBytes; p < cell + warmRecordBytes; p += 128) sum += *p;
            for (size_t i = 0; i < warmTrie; i += 32) sum += trie[i];
        }
        asm volatile("" : : "r"(sum));
    }
    size_t warmBytes() const { return size_t(cell - row) - coldRowBytes + warmRecordBytes + warmTrie * 4; }
    size_t hotBytes() const { return blockBytes + trie.capacity() * 4; }
    size_t bytes() const {
        return sizeof *this + hotBytes() + lists.capacity() * 8 + (order.capacity() + source.capacity()) * 4 + tree.capacity() * sizeof(Branch);
    }
    RW_INLINE u32 find(const Place& w) const {
        const u32* t = trie.data();
        int k = topBits;
        u64 a = u64(w.a) << 32, b = u64(w.b) << 32;
        u32 e = t[((u64(w.face) << k | a >> (64 - k)) << k) | b >> (64 - k)];
        a <<= k; b <<= k;
        while (!(e >> 30)) {
            int i = e >> 27, j = e >> 24 & 7;
            e = t[size_t(e & 0xffffff) * 4 + ((a >> 1 >> (63 - i)) << j | b >> 1 >> (63 - j))];
            a <<= i; b <<= j;
        }
        return e;
    }
    // Expand an INLINE entry to the record format.
    static RW_INLINE const u8* unfold(u32 e, u8 tmp[8]) {
        u64 v = (e >> 24 & 31) | (e >> 29 & 1) << 5 | u64(e & 0xffffff) << 32; memcpy(tmp, &v, 8); return tmp;
    }
    const u8* record(u32 e, u8 tmp[8]) const { return e >> 30 == INLINE ? unfold(e, tmp) : cell + (e & lowbits); }
    RW_INLINE void query(const Point& q, u32 out[10]) const {
        Place w = locate(q);
        u32 e = find(w), h; bool ok;
        if (__builtin_expect(e >> 30 == INLINE, 0)) {
            h = e >> 24 & 31; const u8* at = row + size_t(e & 0xffffff) * rowBytes;
            ok = e >> 29 & 1 ? single<12>(at, h, w.st, out) : single<8>(at, h, w.st, out);
        } else if (__builtin_expect(e >> 30 == ROWS, 1)) {
            const u8* r = cell + (e & lowbits);
            memcpy(&h, r, 4);
            switch (h >> 5 & 3) {
                case 0: ok = fast<8>(r, h, w.st, out); break;
                case 1: ok = fast<12>(r, h, w.st, out); break;
                case 2: ok = fast<16>(r, h, w.st, out); break;
                default: ok = fast<24>(r, h, w.st, out);
            }
        } else return exact(e, q, out);
        if (__builtin_expect(!ok, 0)) { u8 tmp[8]; const u8* r = record(e, tmp); memcpy(&h, r, 4); careful(r, h, w.st, q, out); }
    }
    // Row addresses of a record. Runs are expanded without branching on them.
    template <int R> RW_INLINE void expand(const u8* r, u32 h, const u8* at[R]) const {
        u32 starts = h >> 7, p, s; const u8* run = r + 4;
        memcpy(&p, run, 4); p &= 0xffffff;
        const u8* base = row;
#pragma clang loop unroll(full)
        for (int i = 0; i < R; i++) {
            at[i] = base + size_t(p) * rowBytes;
            u32 jump = starts & 1; starts >>= 1; run += jump * 3;
            memcpy(&s, run, 4); s &= 0xffffff;
            p = jump ? s : p + 1;
        }
    }
    // Ranking keys. For stereographic images P, Q the squared chord is
    // 4|P-Q|^2 / ((1+|P|^2)(1+|Q|^2)). Drop the common factor and expand 1+|P|^2
    // around Q, with lengths in layer widths.
    template <int R, class At> RW_INLINE void distances(At at, u32 h, float64x2_t st, float32x4_t d[R]) const {
        const Scale& c = scale[h & 31];
        int32x2_t q = vmovn_s64(vcvtnq_s64_f64(vmulq_n_f64(st, c.grid)));
        int32x4_t qs = vdupq_lane_s32(q, 0), qt = vdupq_lane_s32(q, 1);
        float32x2_t f = vcvt_f32_f64(st), slope = vmul_n_f32(vadd_f32(f, f), c.width), ff = vmul_f32(f, f);
        float32x2_t ww = vdup_n_f32(c.width * c.width);
        float32x4_t one = vdupq_lane_f32(vadd_f32(vdup_n_f32(1), vpadd_f32(ff, ff)), 0);
        uint8x16_t shuf = vld1q_u8(unpack);
#pragma clang loop unroll(full)
        for (int i = 0; i < R; i++) {
            int32x4_t ps = vreinterpretq_s32_u8(vqtbl1q_u8(vld1q_u8(at(i)), shuf));
            int32x4_t pt = vreinterpretq_s32_u8(vqtbl1q_u8(vld1q_u8(at(i) + 12), shuf));
            float32x4_t x = vcvtq_n_f32_s32(vsubq_s32(ps, qs), 32), y = vcvtq_n_f32_s32(vsubq_s32(pt, qt), 32);
            float32x4_t g = vfmaq_f32(vmulq_f32(x, x), y, y);
            float32x4_t w = vfmaq_lane_f32(vfmaq_lane_f32(one, x, slope, 0), y, slope, 1);
            d[i] = vdivq_f32(g, vfmaq_lane_f32(w, g, ww, 0));
        }
    }
    template <int R> RW_INLINE bool fast(const u8* r, u32 h, float64x2_t st, u32 out[10]) const {
        const u8* at[R]; expand<R>(r, h, at);
        return rank<R>([&](u32 i) { return at[i]; }, h, st, out);
    }
    template <int R> RW_INLINE bool single(const u8* first, u32 h, float64x2_t st, u32 out[10]) const {
        for (size_t i = 0; i < R * rowBytes; i += 128) __builtin_prefetch(first + i);
        return rank<R>([=](u32 i) { return first + i * rowBytes; }, h, st, out);
    }
    template <int R, class At> RW_INLINE bool rank(At at, u32 h, float64x2_t st, u32 out[10]) const {
        float32x4_t d[R]; V k[R], s[3];
        distances<R>(at, h, st, d);
        constexpr int bits = slotBits<R>;
        V low = vdupq_n_u32((1u << bits) - 1);
        const u32* slot = slotTable.at; asm("" : "+r"(slot));
#pragma clang loop unroll(full)
        for (int i = 0; i < R; i++) k[i] = vbslq_u32(low, vld1q_u32(slot + 4 * i), vreinterpretq_u32_f32(d[i]));
        smallest<R>(k, s);
        alignas(16) u32 slots[12];
        for (int i = 0; i < 3; i++) vst1q_u32(slots + 4 * i, vandq_u32(s[i], low));
#pragma clang loop unroll(full)
        for (int i = 0; i < 10; i++) memcpy(out + i, at(slots[i] >> 2) + 24 + 4 * (slots[i] & 3), 4);
        // Certificate: every consecutive gap through rank 11 beats the error.
        V next[3] = {vextq_u32(s[0], s[1], 1), vextq_u32(s[1], s[2], 1), vextq_u32(s[2], s[2], 1)};
        V good[3];
        for (int i = 0; i < 3; i++) {
            float32x4_t lo = vreinterpretq_f32_u32(vbicq_u32(s[i], low));
            float32x4_t hi = vreinterpretq_f32_u32(vbicq_u32(next[i], low));
            float32x4_t gap = vfmaq_n_f32(vnegq_f32(lo), hi, 1 - errRel<R>);
            good[i] = vandq_u32(vcgtzq_f32(gap), vcgtq_f32(vmulq_f32(gap, gap), vmulq_n_f32(hi, errLinear * errLinear)));
        }
        V ok = vandq_u32(vandq_u32(good[0], good[1]), vcombine_u32(vget_low_u32(good[2]), vdup_n_u32(~0u)));
        return vminvq_u32(ok) != 0;
    }
    const Point& original(size_t storedRow, u32 lane) const { return points[source[storedRow * 4 + lane]]; }
    static bool apart(float d, float e, float rel) { return e - d > errLinear * std::sqrt(e) + rel * e; }
    // Settle clusters whose approximate distances overlap with exact ones. Usually
    // the kernel's best twelve contain every cluster that reaches into the top ten.
    template <int R> void settle(const u8* r, u32 h, float64x2_t st, const Point& q, u32 out[10]) const {
        const u8* at[R]; float32x4_t d4[R]; float d[4 * R]; u32 by[4 * R];
        constexpr u32 all = 4 * R, mask = (1u << slotBits<R>) - 1; constexpr float rel = 0x1p-20f;
        auto row4 = [&](u32 i) { return at[i]; };
        expand<R>(r, h, at); distances<R>(row4, h, st, d4); memcpy(d, d4, sizeof d);
        V k[R], s[3]; u32 m = 12;
        for (int i = 0; i < R; i++) k[i] = vbslq_u32(vdupq_n_u32(mask), vld1q_u32(slotTable.at + 4 * i), vreinterpretq_u32_f32(d4[i]));
        smallest<R>(k, s); vst1q_u32(by, s[0]); vst1q_u32(by + 4, s[1]); vst1q_u32(by + 8, s[2]);
        u32 edge = by[11] & ~mask; float rest; memcpy(&rest, &edge, 4); // all others are at least this far
        for (u32 i = 0; i < 12; i++) { u32 v = by[i] & mask, j = i; while (j && d[v] < d[by[j - 1]]) { by[j] = by[j - 1]; j--; } by[j] = v; }
        auto end = [&](u32 i) { u32 j = i + 1; while (j < m && !apart(d[by[j - 1]], d[by[j]], rel)) j++; return j; };
        u32 last = 0; while (last < 10) last = end(last);
        if (last > 11 || !apart(d[by[last - 1]], rest, rel)) { // consider every candidate
            m = all; for (u32 i = 0; i < m; i++) by[i] = i;
            std::sort(by, by + m, [&](u32 i, u32 j) { return d[i] < d[j]; });
        }
        Hit g[all];
        for (u32 i = 0; i < 10;) {
            u32 j = end(i);
            for (u32 c = i; c < j; c++) {
                const u8* line = at[by[c] >> 2]; u32 lane = by[c] & 3; Hit v;
                memcpy(&v.id, line + 24 + 4 * lane, 4);
                v.d = j == i + 1 ? 0. : dist2(original(size_t(line - row) / rowBytes, lane), q);
                g[c - i] = v;
            }
            std::sort(g, g + (j - i));
            for (u32 c = i; c < j && c < 10; c++) out[c] = g[c - i].id;
            i = j;
        }
    }
    RW_COLD void careful(const u8* r, u32 h, float64x2_t st, const Point& q, u32 out[10]) const {
        switch (h >> 5 & 3) {
            case 0: return settle<8>(r, h, st, q, out);
            case 1: return settle<12>(r, h, st, q, out);
            case 2: return settle<16>(r, h, st, q, out);
            default: return settle<24>(r, h, st, q, out);
        }
    }
    RW_COLD void exact(u32 e, const Point& q, u32 out[10]) const {
        Top top;
        if ((e & lowbits) != useTree) {
            const double* x = lists.data() + (e & lowbits);
            size_t m = size_t(*x++);
            const u32* id = reinterpret_cast<const u32*>(x + 3 * m);
            for (size_t i = 0; i < m; i++) top.add({dist2({x[i], x[i + m], x[i + 2 * m], 0}, q), id[i]});
        } else if (!tree.empty()) descend(0, q, top);
        else for (size_t i = 0; i < n; i++) top.add({dist2(points[i], q), points[i].id}); // not reached
        for (int i = 0; i < 10; i++) out[i] = top.h[i].id;
    }
    // Box tree over the same order, for cells that were not finished.
    static double lower(const Box& b, const Point& q) {
        double s[3]; const double* c = &q.x;
        for (int i = 0; i < 3; i++) s[i] = std::max(0., std::max(b.lo[i] - c[i], c[i] - b.hi[i]));
        return (s[0] * s[0] + s[1] * s[1]) + s[2] * s[2];
    }
    static constexpr u32 leafSize = 16;
    void descend(u32 node, const Point& q, Top& top) const {
        const Branch& t = tree[node];
        if (t.hi - t.lo <= leafSize || !t.right) {
            for (u32 i = t.lo; i < t.hi; i++) { const Point& p = points[order[i]]; top.add({dist2(p, q), p.id}); }
            return;
        }
        double l = lower(tree[node + 1].box, q), r = lower(tree[t.right].box, q);
        bool flip = r < l;
        for (int s = 0; s < 2; s++) {
            bool right = flip != (s == 1);
            if ((right ? r : l) > top.worst()) continue;
            descend(right ? t.right : node + 1, q, top);
        }
    }
};
} // namespace rows
