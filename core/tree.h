#pragma once
// Exact nearest ten in D-dimensional Euclidean space, D fixed at compile time.
// Shared by earth/ and space/; changes must pass core/gate.sh.
// Generalizes gen4/opus/tree.h: no unit-sphere input, no fixed bounds, no IDs
// (answers are row numbers, ties go to the lower row). Static, arm64 only.
//
// Rows may carry labels, and a search may ask for one of them. By size, a label is
//   a list of rows, ranked directly;
//   a tree of its own, in the same arrays as the tree of everything; or
//   bitmaps over the tree of everything: rows in each leaf, and children of each
//   node that contain the label, so that branches without it are skipped.
#include <arm_neon.h>
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <type_traits>
#include <vector>
#define CORE_INLINE inline __attribute__((always_inline))
#define CORE_COLD __attribute__((noinline, cold))
#ifndef CORE_READ
#define CORE_READ(points) (void)0 // benchmarks may count the points read
#endif
namespace core {
using std::vector;
using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t;
template <int D> using Point = std::array<double, D>;
template <int D> CORE_INLINE double dist2(const Point<D>& a, const Point<D>& b) {
    double s = 0; for (int i = 0; i < D; i++) { double t = a[i] - b[i]; s += t * t; } return s;
}
struct Hit {
    double d; u32 id;
    bool operator<(const Hit& o) const { return d < o.d || (d == o.d && id < o.id); }
};
struct Top {
    Hit h[10]; int n = 0;
    CORE_INLINE void add(Hit v) {
        if (n == 10) { if (!(v < h[9])) return; } else ++n;
        int i = n - 1; while (i && v < h[i - 1]) { h[i] = h[i - 1]; --i; } h[i] = v;
    }
    double worst() const { return n == 10 ? h[9].d : DBL_MAX; }
};
CORE_INLINE float pow2(int e) { u32 b = u32(e + 127) << 23; float f; memcpy(&f, &b, 4); return f; }

struct Options { // how labels are stored; answers never depend on it
    u32 list = 12;       // longest list of rows
    double share = .5;   // smallest share of all rows kept as bitmaps: smaller, no faster
};

template <int D> class Tree {
    static_assert(D >= 2 && D <= 24); // the gate covers 2 to 4, space/dimensions.sh the rest
    static constexpr u32 leafSize = 16, fanout = 16;
    // Coordinates are first moved to [-1, 1] by a shift and a power of two. The
    // shift rounds by at most 2^-53 there. Steps of at least 2^-46 leave room for
    // that in the slack of the distance and box bounds below.
    static constexpr int minExp = -46;
    struct alignas(64) Node {
        float org[D]; int8_t exp[D]; u8 count;  // boxes are org + k * 2^exp
        u32 firstNode, firstLeaf; u16 leafMask; // children of each kind are consecutive
        u16 lo[D][16], hi[D][16];
    };
    struct Leaf { float org[D]; int8_t exp[D]; u8 count; u16 at[D][16]; u32 id[16]; };
    const Point<D>* points; size_t n;
    static constexpr u32 none = ~0u;
    struct Root { u32 node = none, leaf = 0, leaves = 0; }; // no node: a strip of leaves
    vector<Node> nodes; vector<Leaf> leaves; Root all;      // all trees share these arrays
    enum Kind : u32 { LIST, OWN, MASK, ALL };
    struct Set { Kind kind = LIST; u32 count = 0; Root root; }; // LIST: root.leaf is an offset in lists. MASK: in masks
    vector<Set> sets; vector<u32> lists; vector<u16> masks;     // sets by label
    size_t maskWords = 0;                                       // per label
    // Which points and branches count. A mask holds a word per leaf, then one per node.
    struct Any { static constexpr bool filters = false; u32 leaf(u32) const { return ~0u; } u32 node(u32) const { return ~0u; } };
    struct Only { static constexpr bool filters = true; const u16 *leafWords, *nodeWords; u32 leaf(u32 i) const { return leafWords[i]; } u32 node(u32 i) const { return nodeWords[i]; } };
    Point<D> center{}; double scale = 1;

    template <class T> static CORE_INLINE void touch(const T* p) {
        for (size_t i = 0; i < sizeof(T); i += 128) __builtin_prefetch(reinterpret_cast<const u8*>(p) + i);
        __builtin_prefetch(reinterpret_cast<const u8*>(p + 1) - 1);
    }
    struct Found { // sorted by approximate distance; the true one is in d +- e
        static constexpr int room = 16;
        float d[17], e[17]; u32 id[17]; int n = 0;
        float rest = INFINITY, limit, radius; // rest: lower bound for the evicted
        CORE_INLINE void add(float v, float err, u32 i) {
            int k = n;
            if (k == room) { if (v >= d[room - 1]) { rest = std::min(rest, v - err); return; } rest = std::min(rest, d[room - 1] - e[room - 1]); k--; } else n++;
            while (k && v < d[k - 1]) { d[k] = d[k - 1]; e[k] = e[k - 1]; id[k] = id[k - 1]; k--; }
            d[k] = v; e[k] = err; id[k] = i;
        }
        CORE_INLINE void tighten() {
            if (n < 10) return;
            float t = 0; for (int i = 0; i < 10; i++) t = std::max(t, d[i] + e[i]);
            limit = std::min(radius, t * (1 + 0x1p-22f));
        }
    };
    struct Exact { // ranks caller's doubles; limit is in scaled units, rounded up
        const Point<D>* points; const Point<D>& q; double r2, unit; Top top; float limit;
        void tighten() { double t = std::min(r2, top.worst()) * unit; limit = t < 1e30 ? std::nextafter(float(t * (1 + 0x1p-40)), INFINITY) : INFINITY; }
    };
    static CORE_INLINE void measure(const Leaf& l, const Point<D>& q, float32x4_t d[4], float32x4_t e[4]) {
        float32x4_t o[D], step[D]; float noise = 0;
        for (int a = 0; a < D; a++) { float s = pow2(l.exp[a]); noise += s * s; step[a] = vdupq_n_f32(s); o[a] = vdupq_n_f32(float((q[a] - double(l.org[a])) / double(s))); }
        // Codes are off by half the step diagonal, 10% to spare. rel covers float
        // rounding, at most (6 + D) * 2^-24.
        float32x4_t nn = vdupq_n_f32(noise * .31f), rel = vdupq_n_f32(D <= 8 ? 0x1p-20f : 0x1p-19f), twice = vdupq_n_f32(2 * std::sqrt(noise * .31f));
        for (int i = 0; i < 4; i++) {
            float32x4_t g = vdupq_n_f32(0);
            for (int a = 0; a < D; a++) { float32x4_t v = vmulq_f32(vsubq_f32(vcvtq_f32_u32(vmovl_u16(vld1_u16(l.at[a] + 4 * i))), o[a]), step[a]); g = vfmaq_f32(g, v, v); }
            d[i] = g; e[i] = vfmaq_f32(vfmaq_f32(nn, rel, g), twice, vsqrtq_f32(g));
        }
    }
    static CORE_INLINE u32 lanes(const uint32x4_t m[4]) {
        constexpr u8 bit[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
        uint8x16_t b = vandq_u8(vcombine_u8(vmovn_u16(vcombine_u16(vmovn_u32(m[0]), vmovn_u32(m[1]))), vmovn_u16(vcombine_u16(vmovn_u32(m[2]), vmovn_u32(m[3])))), vld1q_u8(bit));
        return u32(vaddv_u8(vget_low_u8(b))) | u32(vaddv_u8(vget_high_u8(b))) << 8;
    }
    template <class Out> static CORE_INLINE void scan(const Leaf& l, u32 allowed, const Point<D>& q, Out& out) {
        CORE_READ(l.count); float32x4_t d4[4], e4[4]; measure(l, q, d4, e4);
        uint32x4_t in[4]; float32x4_t lim = vdupq_n_f32(out.limit);
        for (int i = 0; i < 4; i++) in[i] = vcleq_f32(vsubq_f32(d4[i], e4[i]), lim);
        u32 pick = ((1u << l.count) - 1) & allowed & lanes(in); if (!pick) return;
        if constexpr (std::is_same_v<Out, Exact>) {
            for (; pick; pick &= pick - 1) { u32 id = l.id[__builtin_ctz(pick)]; double v = dist2<D>(out.points[id], out.q); if (v <= out.r2) out.top.add({v, id}); }
        } else {
            float d[16], e[16]; memcpy(d, d4, 64); memcpy(e, e4, 64);
            for (; pick; pick &= pick - 1) { int i = __builtin_ctz(pick); out.add(d[i], e[i], l.id[i]); }
        }
        out.tighten();
    }
    // Lower bounds for the children, as sortable keys with the lane in the low bits.
    static CORE_INLINE void bounds(const Node& t, const Point<D>& q, uint32x4_t key[4]) {
        float32x4_t sum[4] = {vdupq_n_f32(0), vdupq_n_f32(0), vdupq_n_f32(0), vdupq_n_f32(0)};
        for (int a = 0; a < D; a++) {
            float s = pow2(t.exp[a]); float32x4_t step = vdupq_n_f32(s), o = vdupq_n_f32(float((q[a] - double(t.org[a])) / double(s)));
            for (int i = 0; i < 4; i++) {
                float32x4_t l = vcvtq_f32_u32(vmovl_u16(vld1_u16(t.lo[a] + 4 * i))), h = vcvtq_f32_u32(vmovl_u16(vld1_u16(t.hi[a] + 4 * i)));
                float32x4_t v = vmaxq_f32(vmaxq_f32(vsubq_f32(l, o), vsubq_f32(o, h)), vdupq_n_f32(0x1p-6f));
                v = vmulq_f32(vsubq_f32(v, vdupq_n_f32(0x1p-6f)), step);
                sum[i] = vfmaq_f32(sum[i], v, v);
            }
        }
        alignas(16) static constexpr u32 lane[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
        uint32x4_t last = vdupq_n_u32(t.count), low = vdupq_n_u32(15);
        for (int i = 0; i < 4; i++) {
            uint32x4_t m = vld1q_u32(lane + 4 * i);
            uint32x4_t k = vbslq_u32(low, m, vreinterpretq_u32_f32(vmulq_n_f32(sum[i], 1 - 0x1p-18f)));
            key[i] = vornq_u32(k, vcltq_u32(m, last));
        }
    }
    static CORE_INLINE u32 next(const uint32x4_t key[4], u32 after, bool first) { // smallest key above `after`
        uint32x4_t a = vdupq_n_u32(after), m = vdupq_n_u32(~0u);
        for (int i = 0; i < 4; i++) m = vminq_u32(m, first ? key[i] : vornq_u32(key[i], vcgtq_u32(key[i], a)));
        return vminvq_u32(m);
    }
    static CORE_INLINE void drop(u32 keep, uint32x4_t key[4]) { // children without the label sort last
        alignas(16) static constexpr u32 bit[16] = {1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768};
        for (int i = 0; i < 4; i++) key[i] = vornq_u32(key[i], vtstq_u32(vdupq_n_u32(keep), vld1q_u32(bit + 4 * i)));
    }
    template <class Out, class Filter> void walk(u32 index, const Point<D>& q, Out& out, const Filter& filter) const {
        const Node& t = nodes[index]; uint32x4_t key[4]; bounds(t, q, key); u32 leaf = t.leafMask;
        if constexpr (Filter::filters) drop(filter.node(index), key);
        auto child = [&](u32 lane) { u32 below = (1u << lane) - 1; return leaf >> lane & 1 ? t.firstLeaf + u32(__builtin_popcount(leaf & below)) : t.firstNode + u32(__builtin_popcount(~leaf & below)); };
        auto fetch = [&](u32 k) { u32 c = child(k & 15); if (leaf >> (k & 15) & 1) touch(&leaves[c]); else touch(&nodes[c]); };
        auto beyond = [&](u32 k) { float f; u32 b = k & ~15u; memcpy(&f, &b, 4); return k == ~0u || f > out.limit; };
        u32 k = next(key, 0, true); if (beyond(k)) return; fetch(k);
        u32 k2 = next(key, k, false); if (!beyond(k2)) fetch(k2);
        u32 k3 = next(key, k2, false); if (!beyond(k3)) fetch(k3);
        for (;;) {
            u32 lane = k & 15, c = child(lane);
            if (leaf >> lane & 1) scan(leaves[c], filter.leaf(c), q, out); else walk(c, q, out, filter);
            k = k2; if (beyond(k)) return;
            k2 = k3; k3 = next(key, k3, false); if (!beyond(k3)) fetch(k3);
        }
    }
    template <class Out, class Filter> CORE_INLINE void run(const Root& root, const Filter& filter, const Point<D>& q, Out& out) const {
        if (root.node != none) return walk(root.node, q, out, filter);
        for (u32 i = root.leaf; i < root.leaf + root.leaves; i++) scan(leaves[i], filter.leaf(i), q, out);
    }
    static size_t emit(const Top& t, u32* out) { for (int i = 0; i < t.n; i++) out[i] = t.h[i].id; return size_t(t.n); }
    template <class Filter> CORE_COLD size_t settle(const Root& root, const Filter& filter, const Found& f, const Point<D>& s, const Point<D>& q, double r2, float under, u32* out) const {
        if (!(f.rest > f.limit)) { Exact x{points, q, r2, scale * scale, {}, f.radius}; run(root, filter, s, x); return emit(x.top, out); }
        // Only overlapping groups, and hits near the radius, need doubles.
        float low[17]; low[f.n] = INFINITY; for (int i = f.n; i--;) low[i] = std::min(low[i + 1], f.d[i] - f.e[i]);
        size_t got = 0;
        for (int i = 0, j; i < f.n && got < 10; i = j) {
            float top = f.d[i] + f.e[i]; for (j = i + 1; low[j] <= top; j++) top = std::max(top, f.d[j] + f.e[j]);
            if (j == i + 1 && top < under) { out[got++] = f.id[i]; continue; }
            Hit g[16]; int m = 0;
            for (int k = i; k < j; k++) { double v = dist2<D>(points[f.id[k]], q); if (v <= r2) g[m++] = {v, f.id[k]}; }
            std::sort(g, g + m); for (int k = 0; k < m && got < 10; k++) out[got++] = g[k].id;
        }
        return got;
    }
    size_t rank(const u32* rows, size_t count, const Point<D>& q, double r2, u32* out) const {
        for (size_t i = 0; i < count; i++) __builtin_prefetch(points + rows[i]);
        Top t; for (size_t i = 0; i < count; i++) { double v = dist2<D>(points[rows[i]], q); if (v <= r2) t.add({v, rows[i]}); } return emit(t, out);
    }
    template <class Filter> CORE_COLD size_t sweep(const Root& root, const Filter& filter, const Point<D>& q, double r2, u32* out) const { // origins absurdly far away
        Top t;
        for (u32 i = root.leaf; i < root.leaf + root.leaves; i++) for (u32 k = 0; k < leaves[i].count; k++) if (filter.leaf(i) >> k & 1) { u32 id = leaves[i].id[k]; double v = dist2<D>(points[id], q); if (v <= r2) t.add({v, id}); }
        return emit(t, out);
    }

    // --------------------------------------------------------- construction
    struct Item { Point<D> v; u32 row; };
    struct Range { size_t lo, hi; };
    struct Span {
        Point<D> lo, hi; size_t n = 0;
        Span() { lo.fill(INFINITY); hi.fill(-INFINITY); }
        CORE_INLINE void add(const Point<D>& v) { for (int a = 0; a < D; a++) lo[a] = std::min(lo[a], v[a]), hi[a] = std::max(hi[a], v[a]); n++; }
        CORE_INLINE void add(const Span& s) { for (int a = 0; a < D; a++) lo[a] = std::min(lo[a], s.lo[a]), hi[a] = std::max(hi[a], s.hi[a]); n += s.n; }
        double cost() const { double w = 0; if (n) for (int a = 0; a < D; a++) w += hi[a] - lo[a]; return double(n) * w; }
    };
    struct Builder {
        Tree& t; vector<Item> p; vector<std::pair<double, u32>> sorted; vector<double> right;
        // Cut at a multiple of `unit` points, minimizing count * extent over both sides.
        size_t cut(size_t lo, size_t hi, size_t unit) {
            size_t count = hi - lo, parts = (count + unit - 1) / unit; Span all; for (size_t i = lo; i < hi; i++) all.add(p[i].v);
            int axis = 0; size_t mid = lo + parts / 2 * unit; double best = INFINITY;
            for (int a = 0; a < D; a++) {
                double width = all.hi[a] - all.lo[a]; if (!(width > 0)) continue;
                auto offer = [&](double cost, size_t k) { if (cost < best) best = cost, axis = a, mid = lo + k; };
                if (count <= 256) {
                    sorted.clear(); for (size_t i = lo; i < hi; i++) sorted.push_back({p[i].v[a], u32(i)});
                    std::sort(sorted.begin(), sorted.end()); right.assign(parts, 0); Span l, r;
                    for (size_t k = parts; --k;) { for (size_t i = k * unit; i < std::min(count, (k + 1) * unit); i++) r.add(p[sorted[i].second].v); right[k] = r.cost(); }
                    for (size_t k = 1; k < parts; k++) { for (size_t i = (k - 1) * unit; i < k * unit; i++) l.add(p[sorted[i].second].v); offer(l.cost() + right[k], k * unit); }
                } else {
                    constexpr int B = 64; Span bin[B], r[B + 1], l; double f = B / width * (1 - 1e-12);
                    for (size_t i = lo; i < hi; i++) bin[std::min(B - 1, int((p[i].v[a] - all.lo[a]) * f))].add(p[i].v);
                    for (int i = B; i--;) r[i] = r[i + 1], r[i].add(bin[i]);
                    for (int i = 1; i < B; i++) { l.add(bin[i - 1]); if (l.n && l.n < count) offer(l.cost() + r[i].cost(), std::clamp<size_t>((l.n + unit / 2) / unit, 1, parts - 1) * unit); }
                }
            }
            std::nth_element(p.begin() + long(lo), p.begin() + long(mid), p.begin() + long(hi), [axis](auto& x, auto& y) { return x.v[axis] < y.v[axis]; });
            return mid;
        }
        void divide(size_t lo, size_t hi, size_t unit, vector<Range>& out) {
            if (hi - lo <= unit) { out.push_back({lo, hi}); return; }
            size_t mid = cut(lo, hi, unit); divide(lo, mid, unit, out); divide(mid, hi, unit, out);
        }
        Span span(Range r) const { Span s; for (size_t i = r.lo; i < r.hi; i++) s.add(p[i].v); return s; }
        static void frame(double lo, double hi, float& org, int8_t& exp) { // org <= lo and org + 65535 steps >= hi
            org = float(lo); if (double(org) > lo) org = std::nextafter(org, -INFINITY);
            int e; std::frexp(std::max(hi - double(org), 0x1p-60) / 65535, &e); exp = int8_t(std::max(e, minExp));
        }
        void leaf(Range r) {
            Leaf l{}; Span s = span(r); l.count = u8(r.hi - r.lo);
            for (int a = 0; a < D; a++) {
                frame(s.lo[a], s.hi[a], l.org[a], l.exp[a]); double step = std::ldexp(1., l.exp[a]);
                for (size_t i = r.lo; i < r.hi; i++) l.at[a][i - r.lo] = u16(std::min(65535., std::nearbyint((p[i].v[a] - double(l.org[a])) / step)));
            }
            for (size_t i = r.lo; i < r.hi; i++) l.id[i - r.lo] = p[i].row;
            t.leaves.push_back(l);
        }
        Root build() { // appends a tree over p
            vector<Range> kids; Root root; root.leaf = u32(t.leaves.size());
            if (p.size() <= leafSize * 4) { if (!p.empty()) divide(0, p.size(), leafSize, kids); for (auto& k : kids) leaf(k); root.leaves = u32(kids.size()); return root; }
            root.node = u32(t.nodes.size());
            struct Job { Range r; u32 node; }; vector<Job> jobs{{{0, p.size()}, root.node}}; t.nodes.push_back({});
            for (size_t j = 0; j < jobs.size(); j++) { // breadth first, so that siblings are consecutive
                Job job = jobs[j]; size_t count = job.r.hi - job.r.lo, unit = leafSize; while (unit * fanout < count) unit *= fanout;
                kids.clear(); divide(job.r.lo, job.r.hi, unit, kids);
                Node m{}; Span s = span(job.r); m.count = u8(kids.size()); m.firstNode = u32(t.nodes.size()); m.firstLeaf = u32(t.leaves.size());
                for (int a = 0; a < D; a++) frame(s.lo[a], s.hi[a], m.org[a], m.exp[a]);
                for (size_t k = 0; k < kids.size(); k++) {
                    Span b = span(kids[k]);
                    for (int a = 0; a < D; a++) { double step = std::ldexp(1., m.exp[a]), o = m.org[a]; m.lo[a][k] = u16(std::floor((b.lo[a] - o) / step)); m.hi[a][k] = u16(std::min(65535., std::ceil((b.hi[a] - o) / step))); }
                    if (kids[k].hi - kids[k].lo <= leafSize) { m.leafMask |= u16(1u << k); leaf(kids[k]); }
                    else { jobs.push_back({kids[k], u32(t.nodes.size())}); t.nodes.push_back({}); }
                }
                t.nodes[job.node] = m;
            }
            root.leaves = u32(t.leaves.size()) - root.leaf; return root;
        }
    };
    void index(Builder& b, const u32* start, const u32* labels, const Options& options) {
        size_t total = start ? start[n] : n; u32 most = 0;
        for (size_t i = 0; i < total; i++) most = std::max(most, labels[i]);
        if (!total) return;
        if (most > 65536 + 4 * total) throw std::invalid_argument("number labels from zero without large gaps");
        // Rows by label, ascending. A label repeated on one row counts once.
        vector<size_t> at(size_t(most) + 2); vector<u32> rows(total), last(size_t(most) + 1, none); sets.resize(size_t(most) + 1);
        for (size_t i = 0; i < total; i++) at[labels[i] + 1]++;
        for (size_t l = 1; l < at.size(); l++) at[l] += at[l - 1];
        for (size_t i = 0; i < n; i++) for (size_t k = start ? start[i] : i, e = start ? start[i + 1] : i + 1; k < e; k++) {
            u32 l = labels[k]; if (last[l] == u32(i)) continue; last[l] = u32(i); rows[at[l] + sets[l].count++] = u32(i);
        }
        const size_t leafWords = all.leaves, nodeWords = nodes.size(); maskWords = leafWords + nodeWords; vector<u8> has;
        for (size_t l = 0; l < sets.size(); l++) {
            Set& s = sets[l]; const u32* r = rows.data() + at[l];
            if (s.count <= options.list) { s.root.leaf = u32(lists.size()); lists.insert(lists.end(), r, r + s.count); }
            else if (s.count == n) s.kind = ALL;
            else if (all.node != none && double(s.count) >= options.share * double(n)) {
                s.kind = MASK; size_t from = masks.size(); masks.resize(from + maskWords); s.root.leaf = u32(from / maskWords);
                has.assign(n, 0); for (u32 i = 0; i < s.count; i++) has[r[i]] = 1;
                u16 *lw = &masks[from], *nw = lw + leafWords;
                for (size_t i = 0; i < leafWords; i++) for (u32 k = 0; k < leaves[i].count; k++) lw[i] |= u16(has[leaves[i].id[k]] << k);
                for (size_t i = nodeWords; i--;) { // children come after their parents
                    const Node& t = nodes[i]; u32 leaf = t.firstLeaf, node = t.firstNode;
                    for (u32 k = 0; k < t.count; k++) nw[i] |= u16((t.leafMask >> k & 1 ? lw[leaf++] != 0 : nw[node++] != 0) << k);
                }
            } else {
                s.kind = OWN; b.p.resize(s.count); for (u32 i = 0; i < s.count; i++) b.p[i] = {place(points[r[i]]), r[i]};
                s.root = b.build();
            }
        }
        lists.shrink_to_fit(); masks.shrink_to_fit();
    }
public:
    // The caller's points must outlive the tree and stay unchanged. Labels are
    // copied. Row i has labels[start[i]] up to labels[start[i + 1]], or if start is
    // null just labels[i]. Number them from zero.
    Tree(const Point<D>* p, size_t count, const u32* labels = nullptr, const u32* start = nullptr, const Options& options = {}) : points(p), n(count) {
        if (n >= ~0u) throw std::length_error("too many points");
        Span s; for (size_t i = 0; i < n; i++) { for (double v : p[i]) if (!(std::fabs(v) < 1e150)) throw std::invalid_argument("coordinate not finite or beyond 1e150"); s.add(p[i]); }
        double half = 0; if (n) for (int a = 0; a < D; a++) center[a] = s.lo[a] + (s.hi[a] - s.lo[a]) / 2, half = std::max({half, s.hi[a] - center[a], center[a] - s.lo[a]});
        if (half > 0) { if (half < 1e-140) throw std::invalid_argument("extent below 1e-140"); int e; std::frexp(half, &e); scale = std::ldexp(1., -e); }
        Builder b{*this, {}, {}, {}}; b.p.resize(n);
        for (size_t i = 0; i < n; i++) b.p[i] = {place(p[i]), u32(i)};
        all = b.build(); if (labels) index(b, start, labels, options);
        nodes.shrink_to_fit(); leaves.shrink_to_fit();
    }
    CORE_INLINE Point<D> place(const Point<D>& p) const { Point<D> s; for (int a = 0; a < D; a++) s[a] = (p[a] - center[a]) * scale; return s; }
    size_t bytes() const { return sizeof *this + nodes.capacity() * sizeof(Node) + leaves.capacity() * sizeof(Leaf) + sets.capacity() * sizeof(Set) + lists.capacity() * 4 + masks.capacity() * 2; }
    // Every row once, neighbors mostly close together.
    vector<u32> order() const { vector<u32> o; o.reserve(n); for (u32 i = all.leaf; i < all.leaf + all.leaves; i++) o.insert(o.end(), leaves[i].id, leaves[i].id + leaves[i].count); return o; }
    // Up to ten rows with dist2 <= r2, in (dist2, row) order. Returns how many.
    size_t search(const Point<D>& q, u32 out[10], double r2 = INFINITY) const { return find(all, Any{}, q, out, r2); }
    // The same among rows with this label. None if no row has it.
    size_t searchLabel(const Point<D>& q, u32 label, u32 out[10], double r2 = INFINITY) const {
        if (label >= sets.size()) return 0;
        const Set& s = sets[label];
        switch (s.kind) {
            case LIST: return rank(lists.data() + s.root.leaf, s.count, q, r2, out);
            case OWN: return find(s.root, Any{}, q, out, r2);
            case ALL: return find(all, Any{}, q, out, r2);
            case MASK: break;
        }
        const u16* words = masks.data() + s.root.leaf * maskWords;
        return find(all, Only{words, words + all.leaves}, q, out, r2);
    }
private:
    template <class Filter> CORE_INLINE size_t find(const Root& root, const Filter& filter, const Point<D>& q, u32* out, double r2) const {
        if (!(r2 >= 0)) return 0; // negative or NaN
        Point<D> s = place(q); double far = 0; for (double v : s) { if (v != v) throw std::invalid_argument("query is NaN"); far = std::max(far, std::fabs(v)); }
        if (!(far < 0x1p20)) return sweep(root, filter, q, r2, out);
        double r = r2 * (scale * scale); Found f; f.radius = r < 1e30 ? std::nextafter(float(r), INFINITY) : INFINITY; f.limit = f.radius;
        float under = r < 1e30 ? std::nextafter(float(r), 0.f) : FLT_MAX;
        run(root, filter, s, f);
        // Accept only hits surely inside the radius and surely before every later one.
        float top = -1; int got = 0; bool sure = true;
        for (int i = 0; i < f.n && sure; i++) {
            float lo = f.d[i] - f.e[i], hi = f.d[i] + f.e[i];
            if (lo > f.radius) continue;
            if (got) sure = lo > top;
            if (got == 10 || !sure) continue;
            sure = hi < under; top = std::max(top, hi); out[got++] = f.id[i];
        }
        if (got && f.rest <= top) sure = false;
        return __builtin_expect(sure, 1) ? size_t(got) : settle(root, filter, f, s, q, r2, under, out);
    }
};
} // namespace core
