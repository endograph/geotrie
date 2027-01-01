// Candidate atlas: truncated order-10 Voronoi diagram, stored as SIMD records.
// See README.md for the exactness argument.
#include "api.h"
#include <algorithm>
#include <arm_neon.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace {
#ifndef CAP
#define CAP 32          // split a cell while it has more candidates than this
#endif
constexpr int KCAP = CAP, KMAX = 128, DEPTH = 50;   // finest cell: about 0.4 m
#ifndef FILL
#define FILL 4          // directory nodes are at least 1/FILL branching paths
#endif
constexpr int WIDE = 15;
constexpr size_t WORK = 6000;  // build effort cap, in candidate visits per point
#ifndef IDLE
#define IDLE 2          // halvings allowed after a cell runs out of its own points
#endif
constexpr uint32_t LEAF = 1u << 31;
constexpr uint32_t TREE = 0xffffffffu;  // leaf without a record: exact tree search
constexpr double SIDE = 536870912.0;    // 2^29 steps per unit of gnomonic coordinate

struct Hit { double d; uint32_t id; };
inline bool operator<(const Hit& a, const Hit& b) { return a.d < b.d || (a.d == b.d && a.id < b.id); }

struct Top {
    Hit h[10]; int n = 0;
    inline void add(double d, uint32_t id) {
        Hit x{d, id};
        if (n == 10 && !(x < h[9])) return;
        int j = n < 10 ? n++ : 9;
        while (j && x < h[j-1]) { h[j] = h[j-1]; --j; }
        h[j] = x;
    }
};

// Plain implicit median k-d tree over the caller's doubles: the last resort.
struct Tree {
    const Point* p = nullptr;
    std::vector<uint32_t> ix;
    struct Node { double cut; int axis; };
    std::vector<Node> nodes;
    static double at(const Point& a, int k) { return k == 0 ? a.x : k == 1 ? a.y : a.z; }
    void make(const Point* q, std::vector<uint32_t> v) {
        p = q; ix = std::move(v); nodes.assign(1, {}); split(0, 0, ix.size());
    }
    void split(size_t node, size_t a, size_t b) {
        if (b - a <= 16) return;
        double lo[3] = {9,9,9}, hi[3] = {-9,-9,-9};
        for (size_t i = a; i < b; i++) for (int k = 0; k < 3; k++) {
            double v = at(p[ix[i]], k); lo[k] = std::min(lo[k], v); hi[k] = std::max(hi[k], v);
        }
        int k = 0;
        for (int j = 1; j < 3; j++) if (hi[j]-lo[j] > hi[k]-lo[k]) k = j;
        size_t m = (a + b) / 2;
        std::nth_element(ix.begin()+a, ix.begin()+m, ix.begin()+b,
                         [&](uint32_t x, uint32_t y) { return at(p[x], k) < at(p[y], k); });
        if (nodes.size() <= 2*node + 2) nodes.resize(2*node + 3);
        nodes[node] = {at(p[ix[m]], k), k};
        split(2*node+1, a, m); split(2*node+2, m, b);
    }
    // off holds the gap to the current box per axis, no larger than any point's
    // difference. Summing in dist2's order keeps the rounded bound <= dist2.
    void find(const Point& q, Top& t, double* off, size_t node, size_t a, size_t b) const {
        if (b - a <= 16) {
            for (size_t i = a; i < b; i++) t.add(dist2(q, p[ix[i]]), p[ix[i]].id);
            return;
        }
        int k = nodes[node].axis;
        double g = at(q, k) - nodes[node].cut, old = off[k];
        size_t m = (a + b) / 2;
        bool right = g >= 0;
        if (right) find(q, t, off, 2*node+2, m, b); else find(q, t, off, 2*node+1, a, m);
        off[k] = g;
        if (t.n < 10 || (off[0]*off[0] + off[1]*off[1]) + off[2]*off[2] <= t.h[9].d) {
            if (right) find(q, t, off, 2*node+1, a, m); else find(q, t, off, 2*node+2, m, b);
        }
        off[k] = old;
    }
};

// Header, then uint32 id[m], uint16 x[m], y[m], bias[m], and four more bits of x
// and y in uint8 low[m]. Padded to 16 bytes.
struct Head {
    double b0, a0;          // reference point, gnomonic
    float yb, xa, ya;       // query map: X = xa*A, Y = yb*B + ya*A
    uint16_t mul;           // scale of bias
    uint8_t m, vague;       // vague: two distinct sites share one code
};
static_assert(sizeof(Head) == 32);

struct Index {
    const Point* p; size_t n;
    std::vector<uint32_t> dir;
    char* rec = nullptr; size_t used = 0, room = 0;
    int root = 0;
    Tree tree;
    bool all = false;
    size_t work = 0, leaves = 0, cands = 0, tree_leaves = 0, big = 0;
    ~Index() { free(rec); }
};

struct Frame { double u, v, w; int face; };
inline Frame frame(double x, double y, double z) {
    double c[5] = {x, y, z, x, y};
    double ax = std::fabs(x), ay = std::fabs(y), az = std::fabs(z);
    int k = ay > ax; double m = ay > ax ? ay : ax;
    k = az > m ? 2 : k; m = az > m ? az : m;
    return {c[k+1], c[k+2], m, 2*k + (c[k] < 0)};
}
struct Code { uint64_t k; float64x2_t ba; };
inline Code locate(double u, double v, double w) {
    float64x2_t a = vdivq_f64((float64x2_t){v, u}, vdupq_n_f64(w));
    uint64x2_t i = vcvtq_u64_f64(vmulq_f64(vaddq_f64(a, vdupq_n_f64(1)), vdupq_n_f64(SIDE)));
    // Saturating 32-bit min clamps the +1 edge. Carry-less squaring spreads bits.
    uint32x4_t j = vminq_u32(vreinterpretq_u32_u64(i), vdupq_n_u32((1u << 30) - 1));
    poly64x2_t p = vreinterpretq_p64_u32(j);
    uint64x2_t sb = vreinterpretq_u64_p128(vmull_p64(vgetq_lane_p64(p, 0), vgetq_lane_p64(p, 0)));
    uint64x2_t sa = vreinterpretq_u64_p128(vmull_high_p64(p, p));
    return {vgetq_lane_u64(vorrq_u64(vshlq_n_u64(sa, 5), vshlq_n_u64(sb, 4)), 0), a};
}

// ---------------------------------------------------------------- build
struct Item { double u, v, w; uint32_t ix; };   // coordinates in the face frame
struct Vec { double u, v, w; };

struct Builder {
    Index& s;
    std::vector<Item> pool;
    std::vector<uint64_t> keys;   // sorted 60-bit codes of the current face
    struct Bin { uint32_t kid[2]; };       // kid >= LEAF: leaf offset, else node
    std::vector<Bin> bins;
    size_t max_leaves;
    explicit Builder(Index& i) : s(i) { max_leaves = i.n * 2 + 4096; }

    static Vec corner(double a, double b) {
        double r = 1 / std::sqrt(1 + a*a + b*b); return {a*r, b*r, r};
    }
    // Four inflated corners of a gnomonic rectangle.
    static void corners(double a0, double a1, double b0, double b1, Vec* q) {
        constexpr double e = 1e-14;
        a0 -= e; b0 -= e; a1 += e; b1 += e;
        q[0] = corner(a0, b0); q[1] = corner(a0, b1); q[2] = corner(a1, b0); q[3] = corner(a1, b1);
    }
    static double d2(const Vec& q, const Item& p) {
        double x = q.u-p.u, y = q.v-p.v, z = q.w-p.w; return x*x + y*y + z*z;
    }
    // Keep[i] is set unless ten other points beat i throughout the rectangle.
    static void dominance(const Item* it, int m, const Vec* q, uint8_t* keep) {
        alignas(16) float D[4][256], T[4][256];
        for (int i = 0; i < m; i++) {
            double d[4], hi = 0;
            for (int c = 0; c < 4; c++) { d[c] = d2(q[c], it[i]); hi = std::max(hi, d[c]); }
            for (int c = 0; c < 4; c++) { D[c][i] = (float)d[c]; T[c][i] = (float)(d[c] - 1e-6*hi - 1e-30); }
        }
        int e = (m + 3) & ~3;
        for (int i = m; i < e; i++) for (int c = 0; c < 4; c++) D[c][i] = 1e30f;
        for (int i = 0; i < m; i++) {
            if (keep[i]) continue;
            float32x4_t a = vdupq_n_f32(T[0][i]), b = vdupq_n_f32(T[1][i]), c = vdupq_n_f32(T[2][i]), d = vdupq_n_f32(T[3][i]);
            uint32x4_t n = vdupq_n_u32(0);
            for (int j = 0; j < e; j += 4) {
                uint32x4_t x = vandq_u32(vandq_u32(vcltq_f32(vld1q_f32(D[0]+j), a), vcltq_f32(vld1q_f32(D[1]+j), b)),
                                         vandq_u32(vcltq_f32(vld1q_f32(D[2]+j), c), vcltq_f32(vld1q_f32(D[3]+j), d)));
                n = vsubq_u32(n, x);
            }
            keep[i] = vaddvq_u32(n) < 10;
        }
    }
    // Union of sub-rectangle candidate sets. Compacts it[] and returns the new count.
    static int tighten(Item* it, int m, double a0, double a1, double b0, double b1, int g) {
        uint8_t keep[256] = {};
        Vec q[4];
        for (int i = 0; i < g; i++) for (int j = 0; j < g; j++) {
            double da = (a1-a0)/g, db = (b1-b0)/g;
            corners(a0+i*da, a0+(i+1)*da, b0+j*db, b0+(j+1)*db, q);
            dominance(it, m, q, keep);
        }
        int k = 0;
        for (int i = 0; i < m; i++) if (keep[i]) it[k++] = it[i];
        return k;
    }

    // Rounding error vanishes at the reference point, so put it where queries are
    // likely: on a street crossing the cell, not in the middle of the block.
    static double reference(double lo, double hi, double pmin, double pmax) {
        return pmin <= pmax && pmax - pmin < (hi - lo)/4 ? (pmin + pmax)/2 : (lo + hi)/2;
    }
    uint32_t emit(Item* it, int m, double a0, double a1, double b0, double b1) {
        double pa = 9, pb = 9, qa = -9, qb = -9;
        for (int i = 0; i < m; i++) {
            double a = it[i].u/it[i].w, b = it[i].v/it[i].w;
            if (it[i].w <= 0 || a < a0 || a > a1 || b < b0 || b > b1) continue;
            pa = std::min(pa, a); qa = std::max(qa, a); pb = std::min(pb, b); qb = std::max(qb, b);
        }
        Head h{};
        h.a0 = reference(a0, a1, pa, qa); h.b0 = reference(b0, b1, pb, qb); h.m = (uint8_t)m;
        Vec c = corner(h.a0, h.b0);
        std::sort(it, it+m, [&](const Item& a, const Item& b) {
            double x = d2(c, a), y = d2(c, b);
            return x != y ? x < y : s.p[a.ix].id < s.p[b.ix].id; });
        // Metric (I + nn')/cw, n = (a0,b0), factored as LL'.
        double g = 1/c.w, m00 = g*(1+h.a0*h.a0), m01 = g*h.a0*h.b0, m11 = g*(1+h.b0*h.b0);
        double l00 = std::sqrt(m00), l10 = m01/l00, l11 = std::sqrt(m11 - l10*l10);
        double P[KMAX][2], r2[KMAX], span = 0;
        for (int i = 0; i < m; i++) {
            double u = it[i].u-c.u, v = it[i].v-c.v, w = it[i].w-c.w;
            P[i][0] = u; P[i][1] = v; r2[i] = (u*u + v*v + w*w)*g;
            span = std::max(span, std::max(std::fabs(l00*u + l10*v), std::fabs(l11*v)));
        }
        double A = std::max(a1-h.a0, h.a0-a0)*(1+1e-9)+1e-15, B = std::max(b1-h.b0, h.b0-b0)*(1+1e-9)+1e-15;
        double qx = A/l00, qy = (B + std::fabs(l10)*A/l00)/l11;
        double S = 32700 / std::max(span, std::max(qx, qy));
        uint16_t X[KMAX], Y[KMAX], W[KMAX]; uint8_t Z[KMAX]; double bias[KMAX];
        for (;; S *= .93) {
            // Round the query map to float first, then solve for the point map that
            // keeps the cross term exact: q'.p' = S*S * (A*Pu + B*Pv).
            h.xa = (float)(S/l00); h.yb = (float)(S/l11); h.ya = (float)(-S*l10/(l00*l11));
            double lo = 1e300, hi = -1e300, far = 0;
            for (int i = 0; i < m; i++) {
                double py = S*S*P[i][1]/h.yb, px = (S*S*P[i][0] - h.ya*py)/h.xa;
                double ex = std::nearbyint(px), ey = std::nearbyint(py);
                X[i] = (uint16_t)(ex + 32768); Y[i] = (uint16_t)(ey + 32768);
                int zx = std::min(15, (int)std::floor((px - ex + .5)*16)), zy = std::min(15, (int)std::floor((py - ey + .5)*16));
                Z[i] = (uint8_t)(zx << 4 | zy);
                bias[i] = r2[i]*S*S - (ex*ex + ey*ey);
                lo = std::min(lo, bias[i]); hi = std::max(hi, bias[i]);
                double fx = std::fabs(ex) + qx*S + 2, fy = std::fabs(ey) + qy*S + 2;
                far = std::max(far, fx*fx + fy*fy);
            }
            double mul = std::max(1., std::ceil((hi-lo)/65535));
            if (mul > 65535 || far + mul*65536 >= 4294967000.) continue;
            h.mul = (uint16_t)mul;
            for (int i = 0; i < m; i++) W[i] = (uint16_t)std::nearbyint((bias[i]-lo)/mul);
            break;
        }
        for (int i = 0; i < m; i++) for (int j = 0; j < i; j++)
            if (X[i] == X[j] && Y[i] == Y[j] && W[i] == W[j] && Z[i] == Z[j] &&
                !(it[i].u == it[j].u && it[i].v == it[j].v && it[i].w == it[j].w)) h.vague = 1;
        size_t bytes = (sizeof(Head) + m*11 + 15) & ~size_t(15);
        if (s.used + bytes + 1024 > s.room) {
            s.room = std::max<size_t>(s.room * 3 / 2, 1 << 20);
            void* fresh;
            if (posix_memalign(&fresh, 16384, s.room)) abort();
            if (s.used) memcpy(fresh, s.rec, s.used);
            free(s.rec); s.rec = (char*)fresh;
        }
        char* o = s.rec + s.used;
        memset(o, 0, bytes);
        memcpy(o, &h, sizeof h); o += sizeof h;
        for (int i = 0; i < m; i++) memcpy(o + 4*i, &s.p[it[i].ix].id, 4);
        o += 4*m;
        memcpy(o, X, 2*m); memcpy(o + 2*m, Y, 2*m); memcpy(o + 4*m, W, 2*m); memcpy(o + 6*m, Z, m);
        uint32_t at = (uint32_t)(s.used / 16);
        s.used += bytes; s.cands += m; s.big += m > KCAP; s.leaves++;
        return LEAF | at;
    }

    uint32_t cell(size_t lo, size_t hi, double a0, double a1, double b0, double b1, int depth, int idle, uint64_t key) {
        Vec q[4]; corners(a0, a1, b0, b1, q);
        Vec c = corner((a0+a1)/2, (b0+b1)/2);
        double rho = 0;
        for (auto& x : q) rho = std::max(rho, d2(c, {x.u, x.v, x.w, 0}));
        rho = std::sqrt(rho) * (1 + 1e-12);
        size_t base = pool.size(), m = hi - lo;
        s.work += m;
        pool.resize(base + m);
        Item* in = pool.data() + lo; Item* it = pool.data() + base;
        {   // Ball test: candidates lie within d10(center) + diameter.
            double best[10]; int k = 0;
            for (size_t i = 0; i < m; i++) {
                double d = d2(c, in[i]);
                if (k == 10 && d >= best[9]) continue;
                int j = k < 10 ? k++ : 9;
                while (j && d < best[j-1]) { best[j] = best[j-1]; --j; }
                best[j] = d;
            }
            double r = (std::sqrt(best[9]) + 2*rho) * (1 + 1e-12) + 1e-15; r *= r;
            size_t o = 0;
            for (size_t i = 0; i < m; i++) { it[o] = in[i]; o += d2(c, in[i]) <= r; }
            m = o;
        }
        if (m <= 256) m = tighten(it, (int)m, a0, a1, b0, b1, 1);
        // Finer unions only where they can turn a split into a leaf or shrink one.
        if (m <= 2*KCAP && m > 10) m = tighten(it, (int)m, a0, a1, b0, b1, 2);
        if (m <= KCAP*5/4 && m > 10) m = tighten(it, (int)m, a0, a1, b0, b1, 4);
        pool.resize(base + m);
        // Points inside this cell are one run of the sorted codes.
        auto own = std::lower_bound(keys.begin(), keys.end(), key);
        bool empty = own == keys.end() || (*own - key) >> (60 - depth);
        idle = empty ? idle + 1 : 0;
        uint32_t out;
        bool stuck = depth >= DEPTH || s.leaves > max_leaves || s.work > s.n * WORK + 50000000 || idle > IDLE;
        if (m <= (size_t)KCAP || (stuck && m <= KMAX && !(idle > IDLE))) out = emit(it, (int)m, a0, a1, b0, b1);
        else if (stuck) { s.leaves++; s.tree_leaves++; out = TREE; }
        else {
            uint64_t half = key | uint64_t(1) << (59 - depth);
            uint32_t me = (uint32_t)bins.size(); bins.push_back({});
            uint32_t x, y;
            if (depth & 1) {
                double t = (b0+b1)/2;
                x = cell(base, base+m, a0, a1, b0, t, depth+1, idle, key); y = cell(base, base+m, a0, a1, t, b1, depth+1, idle, half);
            } else {
                double t = (a0+a1)/2;
                x = cell(base, base+m, a0, t, b0, b1, depth+1, idle, key); y = cell(base, base+m, t, a1, b0, b1, depth+1, idle, half);
            }
            bins[me] = {{x, y}}; out = me;
        }
        pool.resize(base);
        return out;
    }

    // Level-compress the binary trie into variable-width tables.
    size_t width(uint32_t node, int d) const {   // internal paths that survive d levels
        if (d == 0) return 1;
        if (node & LEAF) return 0;
        return width(bins[node].kid[0], d-1) + width(bins[node].kid[1], d-1);
    }
    void fill(uint32_t node, int d, size_t at, std::vector<std::pair<size_t,uint32_t>>& todo) {
        if (node & LEAF) { std::fill_n(s.dir.begin()+at, size_t(1) << d, node); return; }
        if (d == 0) { todo.push_back({at, node}); return; }
        fill(bins[node].kid[0], d-1, at, todo); fill(bins[node].kid[1], d-1, at + (size_t(1) << (d-1)), todo);
    }
    void compress(uint32_t* faces) {
        int r = 2;
        while (r < 20 && (size_t(6) << r) * 10 < s.leaves * 9) r++;
        s.root = r;
        s.dir.assign(size_t(6) << r, 0);
        std::vector<std::pair<size_t,uint32_t>> todo;
        for (int f = 0; f < 6; f++) fill(faces[f], r, size_t(f) << r, todo);
        for (size_t i = 0; i < todo.size(); i++) {
            auto [at, node] = todo[i];
            int b = 1;
            while (b < WIDE && width(node, b+1) * FILL >= size_t(1) << (b+1)) b++;
            size_t base = s.dir.size();
            s.dir[at] = (uint32_t)b << 27 | (uint32_t)base;
            s.dir.resize(base + (size_t(1) << b));
            fill(node, b, base, todo);
        }
    }

    void run() {
        const Point* p = s.p; size_t n = s.n;
        struct Key { uint64_t k; uint32_t ix; };
        std::vector<Key> order(n);
        for (size_t i = 0; i < n; i++) {
            Frame f = frame(p[i].x, p[i].y, p[i].z);
            order[i] = {(uint64_t)f.face << 60 | locate(f.u, f.v, f.w).k >> 4, (uint32_t)i};
        }
        std::sort(order.begin(), order.end(), [&](const Key& a, const Key& b) {
            if (a.k != b.k) return a.k < b.k;
            const Point &x = p[a.ix], &y = p[b.ix];
            if (x.x != y.x) return x.x < y.x;
            if (x.y != y.y) return x.y < y.y;
            if (x.z != y.z) return x.z < y.z;
            return x.id < y.id; });
        // Only the ten lowest IDs at one site can ever be returned.
        std::vector<uint32_t> live;
        live.reserve(n);
        int same = 0;
        for (size_t i = 0; i < n; i++) {
            const Point& x = p[order[i].ix];
            if (i) { const Point& y = p[order[i-1].ix]; same = x.x == y.x && x.y == y.y && x.z == y.z ? same + 1 : 0; }
            if (same < 10) live.push_back(order[i].ix);
        }
        if (live.size() <= 24) { s.all = true; s.tree.make(p, std::move(live)); return; }
        uint32_t faces[6];
        for (int f = 0; f < 6; f++) {
            pool.clear(); pool.reserve(live.size() * 3);
            int k = f / 2; double sign = f & 1 ? -1 : 1;
            for (uint32_t i : live) {
                double c[5] = {p[i].x, p[i].y, p[i].z, p[i].x, p[i].y};
                pool.push_back({c[k+1], c[k+2], sign*c[k], i});
            }
            keys.clear();
            for (auto& x : order) if (int(x.k >> 60) == f) keys.push_back(x.k & ((uint64_t(1) << 60) - 1));
            faces[f] = cell(0, pool.size(), -1, 1, -1, 1, 0, 0, 0);
        }
        std::vector<Item>().swap(pool);
        std::vector<Key>().swap(order);
        s.tree.make(p, std::move(live));
        void* fit;
        if (posix_memalign(&fit, 16384, s.used + 1024)) abort();
        memcpy(fit, s.rec, s.used); memset((char*)fit + s.used, 0, 1024);
        free(s.rec); s.rec = (char*)fit;
        // Written last, so the small hot part of the index is also the most recent.
        compress(faces);
        s.dir = std::vector<uint32_t>(s.dir);
#ifdef WARM                 // experiment, off by default: see README
        uint64_t sum = 0;
        for (size_t i = 0; i < s.used; i += 64) sum += (uint8_t)s.rec[i];
        __asm__ volatile("" :: "r"(sum));
#endif
    }
};

// ---------------------------------------------------------------- query
[[gnu::noinline, gnu::cold]] void by_tree(const Index& s, const Point& q, uint32_t* out) {
    Top t; double off[3] = {}; s.tree.find(q, t, off, 0, 0, s.tree.ix.size());
    for (int i = 0; i < 10; i++) out[i] = t.h[i].id;
}
#ifdef STATS
size_t ambiguous, refined;
#endif

// Second and third stage: unrounded query and 20-bit coordinates, then the
// caller's doubles. near holds the 12 best rounded scores, if there are any.
[[gnu::noinline]] void refine(const Index& s, const Point& q, const Head* h, double A, double B, const uint32_t* near, float slack, uint32_t* out) {
#ifdef STATS
    refined++;
#endif
    int m = h->m, n = m, c = 0;
    const uint32_t* id = (const uint32_t*)(h + 1);
    const uint16_t *x = (const uint16_t*)(id + m), *y = x + m, *w = y + m;
    const uint8_t* z = (const uint8_t*)(w + m);
    double X = h->xa*A, Y = h->yb*B + h->ya*A, mul = h->mul;
    bool few = near && near[11] - near[9] > slack;   // nobody else can enter the top ten
    if (few) n = std::min(11, m);
    double top[KMAX]; int slot[KMAX];
    for (int i = 0; i < n; i++) {
        int j = few ? near[i] & 31 : i;
        double u = int(x[j]) - 32768 - X, v = int(y[j]) - 32768 - Y;
        double e = u*u + v*v + w[j]*mul - 2*(X*((z[j] >> 4)*.0625 - .46875) + Y*((z[j] & 15)*.0625 - .46875));
        int k = c++;
        while (k && (e < top[k-1] || (e == top[k-1] && j < slot[k-1]))) { top[k] = top[k-1]; slot[k] = slot[k-1]; --k; }
        top[k] = e; slot[k] = j;
    }
    double err = .1251*(std::fabs(X) + std::fabs(Y)) + mul + 64;
    bool ok = !h->vague;
    auto same = [&](int a, int b) { return x[a] == x[b] && y[a] == y[b] && w[a] == w[b] && z[a] == z[b]; };
    // Near-ties are fine only within one site, whose slots are in ID order. Past
    // tenth place look at everything in reach: copies can hide a rival site.
    for (int j = 0; j < 10; j++) {
        out[j] = id[slot[j]];
        if (j) ok &= top[j] - top[j-1] > err || same(slot[j], slot[j-1]);
    }
    for (int j = 10; j < c && top[j] - top[9] <= err; j++) ok &= same(slot[j], slot[9]);
    if (ok) return;
#ifdef STATS
    ambiguous++;
#endif
    by_tree(s, q, out);
}

alignas(16) constexpr uint32_t LANES[32] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31};
using V = uint32x4_t;
#define INLINE [[gnu::always_inline]] inline
INLINE void ce(V& a, V& b) { V t = vminq_u32(a, b); b = vmaxq_u32(a, b); a = t; }
INLINE V lo2(V a, V b) { return vreinterpretq_u32_u64(vzip1q_u64(vreinterpretq_u64_u32(a), vreinterpretq_u64_u32(b))); }
INLINE V hi2(V a, V b) { return vreinterpretq_u32_u64(vzip2q_u64(vreinterpretq_u64_u32(a), vreinterpretq_u64_u32(b))); }
INLINE V flip(V a) { a = vrev64q_u32(a); return vextq_u32(a, a, 2); }
// Two independent bitonic quads to two sorted quads.
INLINE void quads(V& a, V& b) {
    V s = lo2(a, b), t = hi2(a, b); ce(s, t);
    V u = vtrn1q_u32(s, t), v = vtrn2q_u32(s, t); ce(u, v);
    a = vzip1q_u32(u, v); b = vzip2q_u32(u, v);
}
// Ascending smallest 12 of 32. Columns, then two merges, pruned to what survives.
INLINE void smallest12(V* r, V* o) {
    ce(r[0],r[2]); ce(r[1],r[3]); ce(r[4],r[6]); ce(r[5],r[7]);
    ce(r[0],r[4]); ce(r[1],r[5]); ce(r[2],r[6]); ce(r[3],r[7]);
    ce(r[0],r[1]); ce(r[2],r[3]); ce(r[4],r[5]); ce(r[6],r[7]);
    ce(r[2],r[4]); ce(r[3],r[5]);
    ce(r[1],r[4]); ce(r[3],r[6]);
    ce(r[1],r[2]); ce(r[3],r[4]); ce(r[5],r[6]);
    V l0, l1, h0, h1, m0, m1, k0, k1;   // l,h: columns 0 and 1. m,k: columns 2 and 3.
    {   // Even columns ascend, odd columns descend: each pair is already bitonic.
        V a = vtrn1q_u32(r[0], r[1]), b = vtrn1q_u32(r[2], r[3]), c = vtrn2q_u32(r[1], r[0]), d = vtrn2q_u32(r[3], r[2]);
        V e = vtrn1q_u32(r[4], r[5]), f = vtrn1q_u32(r[6], r[7]), g = vtrn2q_u32(r[5], r[4]), h = vtrn2q_u32(r[7], r[6]);
        l0 = lo2(a, b); l1 = lo2(e, f); h0 = lo2(h, g); h1 = lo2(d, c);
        m0 = hi2(a, b); m1 = hi2(e, f); k0 = hi2(h, g); k1 = hi2(d, c);
    }
    ce(l0, h0); ce(l1, h1); ce(m0, k0); ce(m1, k1);
    ce(l0, l1); ce(m0, m1);
    V h = vminq_u32(h0, h1), k = vminq_u32(k0, k1);
    quads(l0, l1); quads(m0, m1); quads(h, k);
    // [l0 l1 h inf] with [inf k m1 m0] descending.
    V x0 = l0, x1 = vminq_u32(l1, flip(k)), y0 = vminq_u32(h, flip(m1)), y1 = flip(m0);
    ce(x0, y0); ce(x1, y1); ce(x0, x1);
    V y = vminq_u32(y0, y1), z = y;
    quads(x0, x1); quads(y, z);
    o[0] = x0; o[1] = x1; o[2] = y;
}

// Returns false when rounded coordinates cannot prove the order.
INLINE void scan(const Index& s, const Point& q, const Head* h, float64x2_t BA, uint32_t* out) {
    static_assert(KCAP <= 32);
    int m = h->m;
    const uint32_t* id = (const uint32_t*)(h + 1);
    const uint16_t *x = (const uint16_t*)(id + m), *y = x + m, *w = y + m;
    // F = (Y, X) = (yb*B + ya*A, xa*A)
    float32x2_t ba = vcvt_f32_f64(BA), F = vmul_f32(ba, vld1_f32(&h->yb));
    F = vmla_lane_f32(F, vset_lane_f32(h->ya, vdup_n_f32(0), 0), ba, 1);
    int32x2_t R = vcvtn_s32_f32(F);
    float32x2_t gap = vsub_f32(F, vcvt_f32_s32(R));
    uint16x4_t at = vreinterpret_u16_s32(vadd_s32(R, vdup_n_s32(32768)));
    uint16x8_t vX = vdupq_lane_u16(at, 2), vY = vdupq_lane_u16(at, 0);
    uint16x8_t mul = vld1q_dup_u16(&h->mul);
    V vm = vdupq_n_u32(m), low = vdupq_n_u32(31), r[8], o[3];
    for (int i = 0; i < 4; i++) {
        uint16x8_t dx = vabdq_u16(vld1q_u16(x + 8*i), vX), dy = vabdq_u16(vld1q_u16(y + 8*i), vY), b = vld1q_u16(w + 8*i);
        V lo = vmull_u16(vget_low_u16(dx), vget_low_u16(dx)), hi = vmull_high_u16(dx, dx);
        lo = vmlal_u16(lo, vget_low_u16(dy), vget_low_u16(dy)); hi = vmlal_high_u16(hi, dy, dy);
        lo = vmlal_u16(lo, vget_low_u16(b), vget_low_u16(mul)); hi = vmlal_high_u16(hi, b, mul);
        // Low five bits carry the slot. Lanes past m are garbage: force them last.
        V s = vld1q_u32(LANES + 8*i), t = vld1q_u32(LANES + 8*i + 4);
        r[2*i] = vorrq_u32(vbslq_u32(low, s, lo), vcgeq_u32(s, vm));
        r[2*i+1] = vorrq_u32(vbslq_u32(low, t, hi), vcgeq_u32(t, vm));
    }
    smallest12(r, o);
    uint64_t pick[5];
    { V a = vandq_u32(o[0], low), b = vandq_u32(o[1], low), c = vandq_u32(o[2], low);
      vst1q_u64(pick, vreinterpretq_u64_u32(a)); vst1q_u64(pick + 2, vreinterpretq_u64_u32(b)); vst1_u64(pick + 4, vreinterpret_u64_u32(vget_low_u32(c))); }
    const uint32_t* slot = (const uint32_t*)pick;
    #pragma clang loop vectorize(disable) unroll(full)
    for (int i = 0; i < 10; i++) out[i] = id[slot[i]];
    // Only a predicted branch waits for the error bound; README derives it.
    gap = vmul_f32(gap, gap); F = vabs_f32(F);
    float err = 4.1f*(std::sqrt(vaddv_f32(gap)) + .01f)*std::sqrt((float)vgetq_lane_u32(o[2], 1) + 65536.f)
              + 2.01f*vaddv_f32(F) + h->mul + 300;
    V g0 = vsubq_u32(vextq_u32(o[0], o[1], 1), o[0]), g1 = vsubq_u32(vextq_u32(o[1], o[2], 1), o[1]);
    V g2 = vsubq_u32(vextq_u32(o[2], o[2], 1), o[2]);
    if (__builtin_expect((float)vminvq_u32(vminq_u32(vminq_u32(g0, g1), lo2(g2, g2))) > err, 1)) return;
    uint32_t near[12];
    vst1q_u32(near, o[0]); vst1q_u32(near + 4, o[1]); vst1q_u32(near + 8, o[2]);
    refine(s, q, h, vgetq_lane_f64(BA, 1), vgetq_lane_f64(BA, 0), near, err, out);
}
}  // namespace

extern "C" void* build(const Point* p, size_t n) {
    auto* s = new Index; s->p = p; s->n = n;
    Builder(*s).run();
#ifdef STATS
    if (!s->all) fprintf(stderr, "leaves %zu (%.2f pts) cands %.2f big %zu tree %zu dir %.2f B/pt rec %.2f B/pt tree %.2f B/pt root %d work %.0f/pt\n",
        s->leaves, double(n)/s->leaves, double(s->cands)/s->leaves, s->big, s->tree_leaves, 4.*s->dir.size()/n,
        double(s->used)/n, (4.*s->tree.ix.size()+16.*s->tree.nodes.size())/n, s->root, double(s->work)/n);
#endif
    return s;
}
extern "C" void destroy(void* s) { delete static_cast<Index*>(s); }
extern "C" [[clang::no_stack_protector]] void nearest(void* state, const Point& q, uint32_t out[10]) {
    const Index& s = *static_cast<const Index*>(state);
    if (__builtin_expect(s.all, 0)) return by_tree(s, q, out);
    const Frame f = frame(q.x, q.y, q.z);
    const Code c = locate(f.u, f.v, f.w);
    uint64_t k = c.k;
    uint32_t e = s.dir[(size_t(f.face) << s.root) | (k >> (64 - s.root))];
    k <<= s.root;
    while (!(e & LEAF)) {
        int b = e >> 27;
        e = s.dir[(e & 0x7ffffff) + (k >> (64 - b))];
        k <<= b;
    }
    if (__builtin_expect(e == TREE, 0)) return by_tree(s, q, out);
    const Head* h = (const Head*)(s.rec + size_t(e & ~LEAF) * 16);
    __builtin_prefetch((const char*)h + 128); __builtin_prefetch((const char*)h + 256); __builtin_prefetch((const char*)h + 340);
    float64x2_t ba = vsubq_f64(c.ba, vld1q_f64(&h->b0));
    if (__builtin_expect(h->m > KCAP, 0)) refine(s, q, h, vgetq_lane_f64(ba, 1), vgetq_lane_f64(ba, 0), nullptr, 0, out);
    else scan(s, q, h, ba, out);
}
