#pragma once
#include "common.h"
// A packed 16-way box tree over one set of points. Nodes are two cache lines.
// Small sets skip the nodes and are scanned as a short strip of leaves. Leaves hold sixteen points as 16-bit offsets in their own box, plus IDs. Every
// approximate distance carries an error bound; a query whose bounds leave the
// answer open is settled with dist2 on the caller's doubles.
namespace near4 {
#ifdef TREE_TRACE
inline size_t traced[3];
#define TRACE(i) traced[i]++
#else
#define TRACE(i) (void)0
#endif
constexpr u32 leafSize = 16, fanout = 16;
struct Node {
    float org[3]; int8_t exp[3]; u8 count;  // boxes are org + k * 2^exp, k in 0..65535
    u32 firstNode, firstLeaf; u16 leafMask; // children of each kind are consecutive
    u8 pad[38];
    u16 lo[3][16], hi[3][16];
};
static_assert(sizeof(Node) == 256);
struct Leaf {
    float org[3]; int8_t exp[3]; u8 count;
    u16 at[3][16]; u32 id[16];
};
static_assert(sizeof(Leaf) == 176);
// The last leaf of a strip is stored with room for only eight if that is enough.
struct HalfLeaf {
    float org[3]; int8_t exp[3]; u8 count;
    u16 at[3][8]; u32 id[8];
};
static_assert(sizeof(HalfLeaf) == 96);
constexpr u32 stripLeaves = 4; // most leaves without a node
G4_INLINE float pow2(int e) { u32 b = u32(e + 127) << 23; float f; memcpy(&f, &b, 4); return f; }

struct Tree {
    const Node* nodes = nullptr; const Leaf* leaves = nullptr; // no nodes: a strip
    const u16* mask = nullptr;  // eligible lanes of each leaf, or all
    u32 count = 0;              // points in a strip
    static G4_INLINE void touch(const Leaf* l) { __builtin_prefetch(l); __builtin_prefetch(reinterpret_cast<const u8*>(l) + 127); __builtin_prefetch(reinterpret_cast<const u8*>(l) + 175); }

    struct Found { // sorted by approximate distance; the true one is in d +- e
        float d[17], e[17]; u32 id[17]; int n = 0;
        float rest = INFINITY;  // lower bound for everything evicted
        float limit, radius;    // nothing farther than limit can matter
        static constexpr int room = 16;
        G4_INLINE void add(float v, float err, u32 i) {
            int k = n;
            if (k == room) { if (v >= d[room - 1]) { rest = std::min(rest, v - err); return; } rest = std::min(rest, d[room - 1] - e[room - 1]); k--; } else n++;
            while (k && v < d[k - 1]) { d[k] = d[k - 1]; e[k] = e[k - 1]; id[k] = id[k - 1]; k--; }
            d[k] = v; e[k] = err; id[k] = i;
        }
        G4_INLINE void tighten() {
            if (n < 10) return;
            float t = 0; for (int i = 0; i < 10; i++) t = std::max(t, d[i] + e[i]);
            limit = std::min(radius, t * (1 + 0x1p-22f));
        }
    };
    struct Exact { const Rows& rows; Top top; double r2; float limit;
        void tighten() { double t = std::min(r2, top.worst()); limit = t < 1e30 ? std::nextafter(float(t), INFINITY) : INFINITY; } };

    // Squared distances to sixteen points. Codes are off by half a step per axis.
    template <class L> static G4_INLINE void measure(const L& l, const Point& q, float32x4_t d[4], float32x4_t e[4]) {
        constexpr int groups = sizeof l.id / 16;
        float32x4_t o[3], step[3]; float noise = 0; const double* c = &q.x;
        for (int a = 0; a < 3; a++) {
            float s = pow2(l.exp[a]); noise += s * s;
            step[a] = vdupq_n_f32(s); o[a] = vdupq_n_f32(float((c[a] - double(l.org[a])) / double(s)));
        }
        // delta: half the diagonal of one step, with 10% to spare. Relative terms
        // cover single-precision rounding, including that of the query offset.
        float32x4_t nn = vdupq_n_f32(noise * .31f), rel = vdupq_n_f32(0x1p-20f);
        float32x4_t twice = vdupq_n_f32(2 * std::sqrt(noise * .31f));
        for (int i = 0; i < 4; i++) {
            if (i >= groups) { d[i] = vdupq_n_f32(INFINITY); e[i] = vdupq_n_f32(0); continue; }
            float32x4_t g = vdupq_n_f32(0);
            for (int a = 0; a < 3; a++) {
                float32x4_t v = vmulq_f32(vsubq_f32(vcvtq_f32_u32(vmovl_u16(vld1_u16(l.at[a] + 4 * i))), o[a]), step[a]);
                g = vfmaq_f32(g, v, v);
            }
            d[i] = g; e[i] = vfmaq_f32(vfmaq_f32(nn, rel, g), twice, vsqrtq_f32(g));
        }
    }
    static G4_INLINE u32 lanes(const uint32x4_t m[4]) {
        constexpr u8 bit[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
        uint8x16_t b = vandq_u8(vcombine_u8(vmovn_u16(vcombine_u16(vmovn_u32(m[0]), vmovn_u32(m[1]))), vmovn_u16(vcombine_u16(vmovn_u32(m[2]), vmovn_u32(m[3])))), vld1q_u8(bit));
        return u32(vaddv_u8(vget_low_u8(b))) | u32(vaddv_u8(vget_high_u8(b))) << 8;
    }
    template <class Out> G4_INLINE void scan(u32 index, const Point& q, Out& out) const {
        u32 pick = (1u << leaves[index].count) - 1; if (mask) pick &= mask[index];
        if (pick) scan(leaves[index], pick, q, out);
    }
    template <class L, class Out> static G4_INLINE void scan(const L& l, u32 pick, const Point& q, Out& out) {
        float32x4_t d4[4], e4[4]; measure(l, q, d4, e4);
        uint32x4_t in[4]; float32x4_t lim = vdupq_n_f32(out.limit);
        for (int i = 0; i < 4; i++) in[i] = vcleq_f32(vsubq_f32(d4[i], e4[i]), lim);
        pick &= lanes(in); if (!pick) return;
        if constexpr (std::is_same_v<Out, Exact>) {
            for (; pick; pick &= pick - 1) { const Point& p = out.rows.find(l.id[__builtin_ctz(pick)]); double v = dist2(p, q); if (v <= out.r2) out.top.add({v, p.id}); }
        } else {
            float d[16], e[16]; memcpy(d, d4, 64); memcpy(e, e4, 64);
            for (; pick; pick &= pick - 1) { int i = __builtin_ctz(pick); out.add(d[i], e[i], l.id[i]); }
        }
        out.tighten();
    }
    // Lower bounds for the children, as sortable keys with the lane in the low bits.
    static G4_INLINE void bounds(const Node& t, const Point& q, uint32x4_t key[4]) {
        const double* c = &q.x; float32x4_t sum[4] = {vdupq_n_f32(0), vdupq_n_f32(0), vdupq_n_f32(0), vdupq_n_f32(0)};
        for (int a = 0; a < 3; a++) {
            float s = pow2(t.exp[a]); float32x4_t step = vdupq_n_f32(s), o = vdupq_n_f32(float((c[a] - double(t.org[a])) / double(s)));
            for (int i = 0; i < 4; i++) {
                float32x4_t l = vcvtq_f32_u32(vmovl_u16(vld1_u16(t.lo[a] + 4 * i))), h = vcvtq_f32_u32(vmovl_u16(vld1_u16(t.hi[a] + 4 * i)));
                float32x4_t v = vmaxq_f32(vmaxq_f32(vsubq_f32(l, o), vsubq_f32(o, h)), vdupq_n_f32(0x1p-6f));
                v = vmulq_f32(vsubq_f32(v, vdupq_n_f32(0x1p-6f)), step); // absolute rounding of o is below 2^-7 near the box
                sum[i] = vfmaq_f32(sum[i], v, v);
            }
        }
        alignas(16) static constexpr u32 lane[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
        uint32x4_t last = vdupq_n_u32(t.count), low = vdupq_n_u32(15);
        for (int i = 0; i < 4; i++) {
            uint32x4_t n = vld1q_u32(lane + 4 * i);
            uint32x4_t k = vbslq_u32(low, n, vreinterpretq_u32_f32(vmulq_n_f32(sum[i], 1 - 0x1p-18f)));
            key[i] = vornq_u32(k, vcltq_u32(n, last));
        }
    }
    static G4_INLINE u32 next(const uint32x4_t key[4], u32 after, bool first) { // smallest key above `after`
        uint32x4_t a = vdupq_n_u32(after), m = vdupq_n_u32(~0u);
        for (int i = 0; i < 4; i++) m = vminq_u32(m, first ? key[i] : vornq_u32(key[i], vcgtq_u32(key[i], a)));
        return vminvq_u32(m);
    }
    template <class Out> void walk(u32 index, const Point& q, Out& out) const {
        const Node& t = nodes[index]; uint32x4_t key[4]; bounds(t, q, key);
        u32 leaf = t.leafMask;
        auto child = [&](u32 lane) { u32 below = (1u << lane) - 1; return leaf >> lane & 1 ? t.firstLeaf + u32(__builtin_popcount(leaf & below)) : t.firstNode + u32(__builtin_popcount(~leaf & below)); };
        auto fetch = [&](u32 k) { u32 c = child(k & 15); if (leaf >> (k & 15) & 1) { touch(leaves + c); if (mask) __builtin_prefetch(mask + c); } else { __builtin_prefetch(nodes + c); __builtin_prefetch(reinterpret_cast<const u8*>(nodes + c) + 128); } };
        auto beyond = [&](u32 k) { float f; u32 b = k & ~15u; memcpy(&f, &b, 4); return k == ~0u || f > out.limit; };
        u32 k = next(key, 0, true); if (beyond(k)) return; fetch(k);
        u32 k2 = next(key, k, false); if (!beyond(k2)) fetch(k2);
        u32 k3 = next(key, k2, false); if (!beyond(k3)) fetch(k3);
        for (;;) {
            u32 lane = k & 15, c = child(lane);
            if (leaf >> lane & 1) scan(c, q, out); else walk(c, q, out);
            k = k2; if (beyond(k)) return;
            k2 = k3; k3 = next(key, k3, false); if (!beyond(k3)) fetch(k3);
        }
    }
    template <class Out> G4_INLINE void run(const Point& q, Out& out) const {
        if (nodes) return walk(0, q, out);
        for (u32 i = 0; i < count; i += leafSize) {
            if (count - i > leafSize / 2 || !i) scan(i / leafSize, q, out);
            else if (u32 pick = ((1u << (count - i)) - 1) & (mask ? mask[i / leafSize] : ~0u)) scan(reinterpret_cast<const HalfLeaf&>(leaves[i / leafSize]), pick, q, out);
        }
    }

    size_t search(const Point& q, double r2, const Rows& rows, u32 out[10]) const {
        TRACE(0); Found f; f.radius = r2 < 1e30 ? std::nextafter(float(r2), INFINITY) : INFINITY; f.limit = f.radius;
        float under = r2 < 1e30 ? std::nextafter(float(r2), 0.f) : FLT_MAX;
        run(q, f);
        // Each accepted hit must lie surely inside the radius and surely before
        // every later one, listed or evicted.
        float top = -1; int got = 0; bool sure = true;
        for (int i = 0; i < f.n && sure; i++) {
            float lo = f.d[i] - f.e[i], hi = f.d[i] + f.e[i];
            if (lo > f.radius) continue;
            if (got) sure = lo > top;
            if (got == 10 || !sure) continue; // bounds differ in width, so check every entry
            sure = hi < under; top = std::max(top, hi); out[got++] = f.id[i];
        }
        if (got && f.rest <= top) sure = false;
        if (__builtin_expect(sure, 1)) return size_t(got);
        return settle(f, q, r2, under, rows, out);
    }
    G4_COLD size_t settle(const Found& f, const Point& q, double r2, float under, const Rows& rows, u32 out[10]) const {
        Exact x{rows, {}, r2, f.radius}; TRACE(1 + (f.rest > f.limit));
        if (f.rest > f.limit) { // only overlapping groups, and hits near the radius, need doubles
            float low[17]; low[f.n] = INFINITY; for (int i = f.n; i--;) low[i] = std::min(low[i + 1], f.d[i] - f.e[i]);
            size_t got = 0;
            for (int i = 0, j; i < f.n && got < 10; i = j) {
                float top = f.d[i] + f.e[i]; for (j = i + 1; low[j] <= top; j++) top = std::max(top, f.d[j] + f.e[j]);
                if (j == i + 1 && top < under) { out[got++] = f.id[i]; continue; }
                Hit g[16]; int m = 0;
                for (int k = i; k < j; k++) if (f.d[k] - f.e[k] <= f.radius) { double v = dist2(rows.find(f.id[k]), q); if (v <= r2) g[m++] = {v, f.id[k]}; }
                std::sort(g, g + m); for (int k = 0; k < m && got < 10; k++) out[got++] = g[k].id;
            }
            return got;
        } else run(q, x);
        for (int i = 0; i < x.top.n; i++) out[i] = x.top.h[i].id;
        return size_t(x.top.n);
    }
};

// ------------------------------------------------------------- construction
struct TreeBuilder {
    struct Item { double v[3]; u32 row, id; };
    vector<Item> p; vector<Node> nodes; vector<Leaf> leaves; vector<u32> order; // order: leaf slot -> row
    struct Span {
        double lo[3] = {9, 9, 9}, hi[3] = {-9, -9, -9}; size_t n = 0;
        G4_INLINE void add(const double* v) { for (int a = 0; a < 3; a++) lo[a] = std::min(lo[a], v[a]), hi[a] = std::max(hi[a], v[a]); n++; }
        G4_INLINE void add(const Span& s) { for (int a = 0; a < 3; a++) lo[a] = std::min(lo[a], s.lo[a]), hi[a] = std::max(hi[a], s.hi[a]); n += s.n; }
        double cost() const { return n ? double(n) * (hi[0] - lo[0] + hi[1] - lo[1] + hi[2] - lo[2]) : 0; }
    };
    struct Range { size_t lo, hi; };
    vector<std::pair<double, u32>> sorted; vector<double> right;
    // Cut at a multiple of `unit` points, minimizing count * extent over both sides.
    size_t cut(size_t lo, size_t hi, size_t unit) {
        size_t count = hi - lo, parts = (count + unit - 1) / unit; Span all;
        for (size_t i = lo; i < hi; i++) all.add(p[i].v);
        int axis = 0; size_t mid = lo + parts / 2 * unit; double best = 1e99;
        for (int a = 0; a < 3; a++) {
            double width = all.hi[a] - all.lo[a]; if (!(width > 0)) continue;
            auto offer = [&](double cost, size_t k) { if (cost < best) best = cost, axis = a, mid = lo + k; };
            if (count <= 256) {
                sorted.clear(); for (size_t i = lo; i < hi; i++) sorted.push_back({p[i].v[a], u32(i)});
                std::sort(sorted.begin(), sorted.end()); right.assign(parts, 0); Span l, r;
                for (size_t k = parts; --k;) { for (size_t i = k * unit; i < std::min(count, (k + 1) * unit); i++) r.add(p[sorted[i].second].v); right[k] = r.cost(); }
                for (size_t k = 1; k < parts; k++) { for (size_t i = (k - 1) * unit; i < k * unit; i++) l.add(p[sorted[i].second].v); offer(l.cost() + right[k], k * unit); }
            } else {
                constexpr int B = 64; Span bin[B], r[B + 1], l; double scale = B / width * (1 - 1e-12);
                for (size_t i = lo; i < hi; i++) bin[std::min(B - 1, int((p[i].v[a] - all.lo[a]) * scale))].add(p[i].v);
                for (int i = B; i--;) r[i] = r[i + 1], r[i].add(bin[i]);
                for (int i = 1; i < B; i++) { l.add(bin[i - 1]); if (l.n && l.n < count) offer(l.cost() + r[i].cost(), std::clamp<size_t>((l.n + unit / 2) / unit, 1, parts - 1) * unit); }
            }
        }
        std::nth_element(p.begin() + long(lo), p.begin() + long(mid), p.begin() + long(hi), [axis](auto& s, auto& t) { return s.v[axis] < t.v[axis]; });
        return mid;
    }
    void divide(size_t lo, size_t hi, size_t unit, vector<Range>& out) {
        if (hi - lo <= unit) { out.push_back({lo, hi}); return; }
        size_t mid = cut(lo, hi, unit); divide(lo, mid, unit, out); divide(mid, hi, unit, out);
    }
    Span span(Range r) const { Span s; for (size_t i = r.lo; i < r.hi; i++) s.add(p[i].v); return s; }
    // Largest float no greater than v, and the exponent of a step such that
    // `steps` of them starting there reach past hi.
    static void frame(double lo, double hi, double steps, float& org, int8_t& exp) {
        org = float(lo); if (double(org) > lo) org = std::nextafter(org, -9.f);
        double width = std::max(hi - double(org), 0x1p-60); int e; std::frexp(width / steps, &e); // width <= steps * 2^e
        exp = int8_t(std::max(e, -60));
    }
    void leaf(Range r) {
        Leaf l{}; Span s = span(r); l.count = u8(r.hi - r.lo);
        for (int a = 0; a < 3; a++) {
            frame(s.lo[a], s.hi[a], 65535, l.org[a], l.exp[a]); double step = std::ldexp(1., l.exp[a]);
            for (size_t i = r.lo; i < r.hi; i++) l.at[a][i - r.lo] = u16(std::min(65535., std::nearbyint((p[i].v[a] - double(l.org[a])) / step)));
        }
        for (size_t i = 0; i < leafSize; i++) { bool have = r.lo + i < r.hi; l.id[i] = have ? p[r.lo + i].id : 0; order.push_back(have ? p[r.lo + i].row : ~0u); }
        leaves.push_back(l);
    }
    // Bytes of a strip, with its last leaf shortened if possible.
    size_t stripBytes() const { size_t k = leaves.size(); return k * sizeof(Leaf) - (k > 1 && leaves.back().count <= 8 ? sizeof(Leaf) - sizeof(HalfLeaf) : 0); }
    void store(u8* out) const {
        memcpy(out, leaves.data(), stripBytes()); const Leaf& l = leaves.back(); if (leaves.size() == 1 || l.count > 8) return;
        HalfLeaf h; memcpy(&h, &l, 16); for (int a = 0; a < 3; a++) memcpy(h.at[a], l.at[a], sizeof h.at[a]); memcpy(h.id, l.id, sizeof h.id);
        memcpy(out + (leaves.size() - 1) * sizeof(Leaf), &h, sizeof h);
    }
    void build() { // from p
        nodes.clear(); leaves.clear(); order.clear();
        if (p.size() <= leafSize * stripLeaves) { // kept in the order of the cuts
            vector<Range> kids; divide(0, p.size(), leafSize, kids); for (auto& k : kids) leaf(k); return;
        }
        struct Job { Range r; u32 node; }; vector<Job> jobs{{{0, p.size()}, 0}}; nodes.push_back({});
        vector<Range> kids;
        for (size_t j = 0; j < jobs.size(); j++) { // breadth first, so that siblings are consecutive
            Job job = jobs[j]; size_t count = job.r.hi - job.r.lo, unit = leafSize;
            while (unit * fanout < count) unit *= fanout;
            kids.clear(); divide(job.r.lo, job.r.hi, unit, kids);
            Node t{}; Span s = span(job.r); t.count = u8(kids.size()); t.firstNode = u32(nodes.size()); t.firstLeaf = u32(leaves.size());
            for (int a = 0; a < 3; a++) frame(s.lo[a], s.hi[a], 65535, t.org[a], t.exp[a]);
            for (size_t k = 0; k < kids.size(); k++) {
                Span b = span(kids[k]);
                for (int a = 0; a < 3; a++) { double step = std::ldexp(1., t.exp[a]), o = t.org[a];
                    t.lo[a][k] = u16(std::floor((b.lo[a] - o) / step)); t.hi[a][k] = u16(std::min(65535., std::ceil((b.hi[a] - o) / step))); }
                if (kids[k].hi - kids[k].lo <= leafSize) { t.leafMask |= u16(1u << k); leaf(kids[k]); }
                else { jobs.push_back({kids[k], u32(nodes.size())}); nodes.push_back({}); }
            }
            nodes[job.node] = t;
        }
    }
};
} // namespace near4
