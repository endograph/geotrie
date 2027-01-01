#pragma once
#include <chrono>
#include <queue>
// Construction. Order points by a tree of cheap cuts and slice it into rows of
// four. Refine rectangles of each cube face, carrying every point that can be
// among the ten nearest of some query inside, until few rows cover them.
namespace rows {
struct Tuning {
    int target = 0;   // a cell with this few rows is done; 0 picks by size
    int own = 0;      // so is a cell with few rows that owns at most this many points; 0 picks by size
    int slack = 3;    // bits of resolution a cell may lose by sharing a layer
    int fill = 0;     // widen a directory node while 1 in this many slots is new; 0 picks by size
    int span = 96;    // cell reach allowed, in tenth-neighbor distances
    int tight = 3;    // levels of subcells used to tighten a final list
    int empty = 6;    // bytes per point for cells that own no point
    int work = 900;   // candidates examined per point before giving up
    bool keepTree = false; // keep the box tree and order even if no query needs them, for share.h
    int sweeps = 48;  // reads of the finished index, see Index::warm
};
constexpr int maxTight = 5;
inline thread_local Tuning tuning; // read by build; benches change it

struct Builder {
    struct List { // candidates of one cell, structure of arrays
        vector<double> x, y, z; vector<u32> at; vector<u8> own; // at: position in `order`; own: lies in the cell
        size_t size() const { return at.size(); }
        void clear() { x.clear(); y.clear(); z.clear(); at.clear(); own.clear(); }
        void add(const List& s, size_t i) { x.push_back(s.x[i]); y.push_back(s.y[i]); z.push_back(s.z[i]); at.push_back(s.at[i]); own.push_back(s.own[i]); }
        void add(const Point& p, u32 i, u8 o) { x.push_back(p.x); y.push_back(p.y); z.push_back(p.z); at.push_back(i); own.push_back(o); }
    };
    struct Cell { u32 face; int da, db; u32 a, b; };  // high da (db) bits of each coordinate
    struct Rect { double a0, a1, b0, b1; };           // bounds on the minor components
    enum : u8 { SPLIT_A, SPLIT_B, LEAF, NONE };
    struct Node { u32 kid[2]; u8 kind, warm; };             // LEAF: kid[0] is an offset in `drafts`, or kid[1] = EXACT
    static constexpr int maxDepth = 28;               // per axis

    const Tuning tune = tuning;
    Index& ix;
    size_t n, whole;              // whole: number of complete rows
    vector<Point> p;              // in row order
    vector<Node> nodes;
    vector<u32> drafts[2];        // records in row numbers of `order`; [1]: cells owning no point
    size_t emptyCells = 0, done = 0, maxWork, maxEmpty;
    int target = 16;
    bool needTree = false;
    vector<std::unique_ptr<List>> pool;

    explicit Builder(Index& i) : ix(i), n(i.n), whole(i.n / 4) {}

    // ------------------------------------------------------------- row order
    // Recursive cuts at whole rows that minimize count * extent over both sides.
    // A median would slice dense strips lengthwise. The child nearer to the
    // previous row goes first, which shortens jumps between consecutive rows.
    struct Span { // bounds of some points
        double lo[3] = {9, 9, 9}, hi[3] = {-9, -9, -9}; size_t n = 0;
        RW_INLINE void add(const double* v) { for (int a = 0; a < 3; a++) lo[a] = std::min(lo[a], v[a]), hi[a] = std::max(hi[a], v[a]); n++; }
        RW_INLINE void add(const Span& s) { for (int a = 0; a < 3; a++) lo[a] = std::min(lo[a], s.lo[a]), hi[a] = std::max(hi[a], s.hi[a]); n += s.n; }
        double cost() const { return n ? double(n) * (hi[0] - lo[0] + hi[1] - lo[1] + hi[2] - lo[2]) : 0; }
    };
    double last[3] = {0, 0, 0};
    u32 arrange(size_t lo, size_t hi, size_t parent = ~size_t(0)) { // orders p[lo, hi); ids temporarily hold input rows
        Span all; for (size_t i = lo; i < hi; i++) all.add(&p[i].x);
        bool keep = hi - lo > Index::leafSize || parent > Index::leafSize; // smaller branches are never visited
        u32 me = u32(ix.tree.size()); if (keep) ix.tree.push_back({{{all.lo[0], all.lo[1], all.lo[2]}, {all.hi[0], all.hi[1], all.hi[2]}}, u32(lo), u32(hi), 0});
        if (hi - lo <= 4) { for (int a = 0; a < 3; a++) last[a] = (all.lo[a] + all.hi[a]) / 2; return me; }
        int axis = 0; size_t mid = 0; double best = 1e99; size_t count = hi - lo;
        for (int a = 0; a < 3; a++) {
            double width = all.hi[a] - all.lo[a]; if (!(width > 0)) continue;
            auto offer = [&](double cost, size_t k) { if (cost < best) best = cost, axis = a, mid = lo + k; };
            if (count <= 64) {
                std::sort(p.begin() + long(lo), p.begin() + long(hi), [a](auto& s, auto& t) { return (&s.x)[a] < (&t.x)[a]; });
                double right[17]; Span r, l; size_t last4 = (count - 1) / 4 * 4;
                for (size_t k = last4, e = count; k >= 4; e = k, k -= 4) { for (size_t i = k; i < e; i++) r.add(&p[lo + i].x); right[k / 4] = r.cost(); }
                for (size_t k = 4; k <= last4; k += 4) { for (size_t i = k - 4; i < k; i++) l.add(&p[lo + i].x); offer(l.cost() + right[k / 4], k); }
            } else {
                constexpr int B = 64; Span bin[B], r[B + 1], l; double scale = B / width * (1 - 1e-12);
                for (size_t i = lo; i < hi; i++) { const double* v = &p[i].x; bin[std::min(B - 1, int((v[a] - all.lo[a]) * scale))].add(v); }
                for (int i = B; i--;) r[i] = r[i + 1], r[i].add(bin[i]);
                for (int i = 1; i < B; i++) { l.add(bin[i - 1]); if (l.n && l.n < count) offer(l.cost() + r[i].cost(), std::min((count - 1) / 4 * 4, std::max<size_t>(4, (l.n + 2) / 4 * 4))); }
            }
        }
        if (!mid) mid = lo + (count + 7) / 8 * 4; // all points equal
        bool down = count % 4 == 0 && last[axis] > (all.lo[axis] + all.hi[axis]) / 2;
        if (down) mid = lo + hi - mid;
        auto key = [axis](const Point& s) { return (&s.x)[axis]; };
        if (down) std::nth_element(p.begin() + long(lo), p.begin() + long(mid), p.begin() + long(hi), [&](auto& s, auto& t) { return key(s) > key(t); });
        else std::nth_element(p.begin() + long(lo), p.begin() + long(mid), p.begin() + long(hi), [&](auto& s, auto& t) { return key(s) < key(t); });
        arrange(lo, mid, count); u32 r = arrange(mid, hi, count); if (keep) ix.tree[me].right = r;
        return me;
    }

    // -------------------------------------------------------- cell geometry
    static Rect rect(const Cell& c) {
        auto at = [](u32 k, int bits) { return (std::ldexp(double(k), 32 - bits) - 0x1p31) / cellScale; };
        return {at(c.a, c.da), at(c.a + 1, c.da), at(c.b, c.db), at(c.b + 1, c.db)};
    }
    static Point lift(u32 face, double a, double b, double m) { // normalize (a,b,m)
        double c[3]; int axis = face / 2;
        double s = 1 / std::sqrt(a * a + b * b + m * m);
        c[axis] = face & 1 ? -m * s : m * s; c[axes[axis][0]] = a * s; c[axes[axis][1]] = b * s;
        return {c[0], c[1], c[2], 0};
    }
    static bool plane(u32 face, const Point& q, double out[2]) { // stereographic
        const double* v = &q.x; int axis = face / 2;
        double t = 1 + (face & 1 ? -v[axis] : v[axis]);
        out[0] = v[axes[axis][0]] / t; out[1] = v[axes[axis][1]] / t;
        return t > .5;
    }
    // Face points have a^2 + b^2 <= 2/3, so some corner rectangles are unreachable.
    static bool reachable(const Cell& c) {
        Rect r = rect(c);
        double a = std::max(0., std::max(r.a0, -r.a1)), b = std::max(0., std::max(r.b0, -r.b1));
        return a * a + b * b < .6666667;
    }
    // Four directions whose convex cone contains the cell. Work in the gnomonic
    // plane F = (a,b)/m, where such cones are convex quadrilaterals.
    static void corners(const Cell& c, Point out[4]) {
        Rect r = rect(c); constexpr double slack = 4e-15; // covers rounding in locate() and here
        double a = std::max(std::fabs(r.a0), std::fabs(r.a1)), b = std::max(std::fabs(r.b0), std::fabs(r.b1));
        double rr = a * a + b * b, sa = r.a1 - r.a0, sb = r.b1 - r.b0, side = std::max(sa, sb), least = std::min(sa, sb);
        double q[4][2];
        // Images of cell edges bend by at most max|F''| side^2 / 8, and
        // |F''| <= 3 r / m^5 along either axis. Push each chord out that far.
        double m = std::sqrt(std::max(.1, 1 - rr)), e = 3 * std::sqrt(rr) / (m * m * m * m * m) * side * side / 8 + slack;
        if (rr < .75 && e < .12 * least) {
            double v[4][2] = {{r.a0, r.b0}, {r.a1, r.b0}, {r.a1, r.b1}, {r.a0, r.b1}}, nn[4][2]; // nn: unit outward normals
            for (auto& w : v) { double t = 1 / std::sqrt(1 - w[0] * w[0] - w[1] * w[1]); w[0] *= t; w[1] *= t; }
            for (int i = 0; i < 4; i++) {
                double* s = v[i]; double* t = v[(i + 1) & 3];
                double x = t[1] - s[1], y = s[0] - t[0], l = 1 / std::sqrt(x * x + y * y);
                nn[i][0] = x * l; nn[i][1] = y * l;
            }
            for (int i = 0; i < 4; i++) { // the shift d of corner i has n.d = e for both its edges
                double *s = nn[(i + 3) & 3], *t = nn[i], det = s[0] * t[1] - s[1] * t[0];
                q[i][0] = v[i][0] + e * (t[1] - s[1]) / det; q[i][1] = v[i][1] + e * (s[0] - t[0]) / det;
            }
        } else { // bounding box clipped to the face
            auto f = [](double x, double y) { double m = 1 - x * x - y * y; return m <= x * x ? (x < 0 ? -1. : 1.) : x / std::sqrt(m); };
            double la = std::max(0., std::max(r.a0, -r.a1)), lb = std::max(0., std::max(r.b0, -r.b1));
            double u0 = f(r.a0, r.a0 < 0 ? b : lb) - slack, u1 = f(r.a1, r.a1 > 0 ? b : lb) + slack;
            double v0 = f(r.b0, r.b0 < 0 ? a : la) - slack, v1 = f(r.b1, r.b1 > 0 ? a : la) + slack;
            double box[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}}; memcpy(q, box, sizeof q);
        }
        for (int i = 0; i < 4; i++) out[i] = lift(c.face, q[i][0], q[i][1], 1);
    }
    // Stereographic bounds of the cell's part of the face. s = a / (1 + m) grows
    // with a, and its magnitude grows with |b|. On the face m >= |a|.
    static void extent(const Cell& c, double lo[2], double hi[2]) {
        Rect r = rect(c);
        double e[2][2] = {{r.a0, r.a1}, {r.b0, r.b1}};
        for (int i : {0, 1}) {
            double *o = e[1 - i], most = std::max(std::fabs(o[0]), std::fabs(o[1])), least = std::max(0., std::max(o[0], -o[1]));
            auto top = [&](double v) { // largest value where the first coordinate is at most v
                v = std::min(v, .7071068); double w = 1 - v * v;
                double m = v > 0 ? std::max(v, std::sqrt(std::max(0., w - most * most))) : std::sqrt(std::max(0., w - least * least));
                return v / (1 + m);
            };
            hi[i] = top(e[i][1]) + 1e-14; lo[i] = -top(-e[i][0]) - 1e-14;
        }
    }
    static Cell half(const Cell& c, int axis, int s) {
        Cell k = c;
        if (axis) k.db++, k.b = k.b * 2 + u32(s); else k.da++, k.a = k.a * 2 + u32(s);
        return k;
    }

    // Keep points with fewer than ten dominators. A point nearer to all four
    // corner directions is nearer everywhere in their cone, whether or not it is
    // itself kept. Ten "witnesses" settle most points cheaply: whatever is farther
    // than all of them at all corners is out. The rest are compared pairwise.
    static constexpr size_t rough = 1200; // longer lists only get the witness test
    vector<double> far[4]; vector<float> up[4], down[4]; vector<u32> pick; vector<std::pair<float, u32>> byReach;
    struct Ten { double d[10]; u32 i[10]; Ten() { std::fill(d, d + 10, 1e9); std::fill(i, i + 10, 0u); }
        RW_INLINE void add(double v, u32 k) { if (!(v < d[9])) return; int j = 9; while (j && v < d[j - 1]) { d[j] = d[j - 1]; i[j] = i[j - 1]; j--; } d[j] = v; i[j] = k; } };
    void reduce(const Cell& cell, const List& in, List& out) {
        size_t m = in.size(); done += m;
        Point c[4]; corners(cell, c);
        const double diag = std::max(dist2(c[0], c[2]), dist2(c[1], c[3])), rel = 1 + 1e-14, abs = 1e-14 * diag;
        const double *x = in.x.data(), *y = in.y.data(), *z = in.z.data();
        for (int j = 0; j < 4; j++) {
            far[j].resize(m); double* d = far[j].data(); const Point k = c[j];
            for (size_t i = 0; i < m; i++) { double dx = x[i] - k.x, dy = y[i] - k.y, dz = z[i] - k.z; d[i] = dx * dx + dy * dy + dz * dz; }
        }
        const double* d[4] = {far[0].data(), far[1].data(), far[2].data(), far[3].data()};
        auto reach = [&](size_t i) { return std::max(std::max(d[0][i], d[1][i]), std::max(d[2][i], d[3][i])); };
        int sets = m > 10 ? m > 150 ? 5 : 1 : 0; double limit[5][4];
        for (int w = 0; w < sets; w++) { // nearest to the whole cell, then to each corner
            Ten t; if (w) { for (size_t i = 0; i < m; i++) t.add(d[w - 1][i], u32(i)); } else for (size_t i = 0; i < m; i++) t.add(reach(i), u32(i));
            for (int j = 0; j < 4; j++) { double v = 0; for (u32 i : t.i) v = std::max(v, d[j][i]); limit[w][j] = v * rel + abs; }
        }
        pick.clear();
        for (size_t i = 0; i < m; i++) {
            bool keep = true;
            for (int w = 0; w < sets && keep; w++) { const double* l = limit[w]; keep = (d[0][i] <= l[0]) | (d[1][i] <= l[1]) | (d[2][i] <= l[2]) | (d[3][i] <= l[3]); }
            if (keep) pick.push_back(u32(i));
        }
        Rect r = rect(cell); int ia = axes[cell.face / 2][0], ib = axes[cell.face / 2][1];
        const double* ca = ia == 0 ? x : ia == 1 ? y : z; const double* cb = ib == 0 ? x : ib == 1 ? y : z;
        out.clear();
        auto take = [&](size_t i) { out.add(in, i); out.own.back() = in.own[i] & (ca[i] >= r.a0) & (ca[i] < r.a1) & (cb[i] >= r.b0) & (cb[i] < r.b1); };
        size_t k = pick.size();
        if (k > rough || k <= 10) { for (u32 i : pick) take(i); return; }
        done += k * k / 32; // pairwise comparisons, in units of one distance test
        if (k > 64) { // likely dominators first, so that counting stops early
            byReach.clear(); for (u32 i : pick) byReach.push_back({float(reach(i)), i});
            std::sort(byReach.begin(), byReach.end()); for (size_t i = 0; i < k; i++) pick[i] = byReach[i].second;
        }
        // Single precision relative to the nearest distance, rounded against us.
        size_t padded = (k + 15) & ~size_t(15);
        for (int j = 0; j < 4; j++) {
            up[j].resize(padded); down[j].resize(padded);
            double low = 1e9; for (u32 i : pick) low = std::min(low, d[j][i]);
            for (size_t i = 0; i < k; i++) {
                double v = d[j][pick[i]];
                up[j][i] = float((v * rel + abs - low) * (1 + 0x1p-22) + 1e-35); down[j][i] = float((v - low) * (1 - 0x1p-22) - 1e-35);
            }
            for (size_t i = k; i < padded; i++) up[j][i] = 9;
        }
        for (size_t i = 0; i < k; i++) {
            float32x4_t p0 = vdupq_n_f32(down[0][i]), p1 = vdupq_n_f32(down[1][i]), p2 = vdupq_n_f32(down[2][i]), p3 = vdupq_n_f32(down[3][i]);
            u32 count = twin.empty() ? 0 : twins(in, pick[i], k);
            for (size_t b = 0; b < padded && count < 10; b += 16) {
                uint32x4_t sum = vdupq_n_u32(0);
                for (size_t g = b; g < b + 16; g += 4) {
                    uint32x4_t e = vandq_u32(vandq_u32(vcltq_f32(vld1q_f32(&up[0][g]), p0), vcltq_f32(vld1q_f32(&up[1][g]), p1)),
                                             vandq_u32(vcltq_f32(vld1q_f32(&up[2][g]), p2), vcltq_f32(vld1q_f32(&up[3][g]), p3)));
                    sum = vsubq_u32(sum, e);
                }
                count += vaddvq_u32(sum);
            }
            if (count < 10) take(pick[i]);
        }
    }
    // Copies of a site tie everywhere; those with a smaller ID win.
    vector<u32> twin; // site number, or 0 if unique; empty when all points differ
    u32 twins(const List& in, u32 i, size_t k) const {
        u32 site = twin[in.at[i]], c = 0; if (!site) return 0;
        for (size_t j = 0; j < k && c < 10; j++) c += twin[in.at[pick[j]]] == site && p[in.at[pick[j]]].id < p[in.at[i]].id;
        return c;
    }
    void findTwins() {
        vector<u32> o(n); for (size_t i = 0; i < n; i++) o[i] = u32(i);
        auto less = [&](u32 i, u32 j) { const Point &s = p[i], &t = p[j]; return s.x != t.x ? s.x < t.x : s.y != t.y ? s.y < t.y : s.z < t.z; };
        std::sort(o.begin(), o.end(), less); u32 site = 0;
        for (size_t i = 0; i < n;) { size_t j = i + 1; while (j < n && !less(o[i], o[j])) j++;
            if (j > i + 1) { if (twin.empty()) twin.assign(n, 0); site++; for (size_t g = i; g < j; g++) twin[o[g]] = site; }
            i = j; }
    }

    // ------------------------------------------------------------- refinement
    vector<u32> rowStamp, pointStamp; u32 mark = 0;
    int rowsOf(const List& l) {
        ++mark; int c = 0;
        for (u32 i : l.at) if (rowStamp[i / 4] != mark) rowStamp[i / 4] = mark, c++;
        return c;
    }
    List& scratch(size_t i) { while (pool.size() <= i) pool.push_back(std::make_unique<List>()); return *pool[i]; }
    static int longer(const Cell& c) { // axis of the longer side, allowing for foreshortening
        Rect r = rect(c); double a = (r.a0 + r.a1) / 2, b = (r.b0 + r.b1) / 2, m = std::max(.3, 1 - a * a - b * b);
        double la = (r.a1 - r.a0) * std::sqrt(1 + a * a / m), lb = (r.b1 - r.b0) * std::sqrt(1 + b * b / m);
        if (c.da >= maxDepth) return 1; if (c.db >= maxDepth) return 0;
        return lb > la;
    }
    // A list must serve every query in the cell, but each subcell needs less.
    // Keep the union of the subcells' lists.
    void survey(const Cell& c, const List& l, int levels, u32 m) {
        if (!levels || (c.da >= maxDepth && c.db >= maxDepth)) { for (u32 i : l.at) pointStamp[i] = m; return; }
        int axis = longer(c);
        for (int s = 0; s < 2; s++) {
            Cell k = half(c, axis, s); if (!reachable(k)) continue;
            List& t = tight[levels]; reduce(k, l, t); survey(k, t, levels - 1, m);
        }
    }
    List tight[maxTight + 1]; u32 surveys = 0;
    void tighten(const Cell& c, List& l) {
        survey(c, l, std::min(tune.tight, maxTight), ++surveys);
        List& t = tight[0]; t.clear();
        for (size_t i = 0; i < l.size(); i++) if (pointStamp[l.at[i]] == surveys) t.add(l, i);
        std::swap(l, t);
    }
    static bool owns(const List& l) { return std::find(l.own.begin(), l.own.end(), 1) != l.own.end(); }
    u32 fresh() { nodes.push_back({{0, 0}, NONE, 0}); return u32(nodes.size() - 1); }

    // Describe the rows of a final list. Rows left over in the size class close
    // gaps between runs, or extend runs toward the cell.
    bool draft(const Cell& c, const List& l, bool empty, Node& node) {
        u32 at[maxRows + 1]; int r = 0;
        { ++mark; for (u32 i : l.at) if (rowStamp[i / 4] != mark) { if (r == maxRows || i / 4 >= whole) return false; rowStamp[i / 4] = mark; at[r++] = i / 4; } }
        std::sort(at, at + r);
        int cls = 0; while (classRows[cls] < r) cls++;
        int R = classRows[cls];
        if (size_t(R) > whole) return false;
        Point corner[4]; corners(c, corner);
        while (r < R) { // smallest gap first
            int best = -1; u32 gap = ~0u;
            for (int i = 0; i + 1 < r; i++) { u32 g = at[i + 1] - at[i] - 1; if (g && g < gap) gap = g, best = i; }
            u32 add; int pos;
            if (best >= 0 && gap <= u32(R - r)) { add = at[best] + 1; pos = best + 1; }
            else {
                double near = 1e9; add = ~0u; pos = 0;
                auto offer = [&](u32 row, int where) {
                    double d = 0; for (int j = 0; j < 4; j++) for (auto& k : corner) d = std::max(d, dist2(p[4 * row + j], k));
                    if (d < near) near = d, add = row, pos = where;
                };
                for (int i = 0; i < r; i++) {
                    if (at[i] > 0 && (!i || at[i - 1] + 1 < at[i])) offer(at[i] - 1, i);
                    if (at[i] + 1 < whole && (i == r - 1 || at[i] + 1 < at[i + 1])) offer(at[i] + 1, i + 1);
                }
                if (add == ~0u) return false;
            }
            for (int i = r; i > pos; i--) at[i] = at[i - 1];
            at[pos] = add; r++;
        }
        double lo[2], hi[2], far = 0, s[2]; extent(c, lo, hi);
        for (int i = 0; i < R; i++) for (int j = 0; j < 4; j++) {
            if (!plane(c.face, p[4 * at[i] + u32(j)], s)) return false;
            for (int k : {0, 1}) far = std::max(far, std::max(hi[k] - s[k], s[k] - lo[k]));
        }
        int need = std::max(0, int(std::ceil(std::log2(2.001 * far))) - minWidth); // smallest usable width
        vector<u32>& out = drafts[empty];
        node = {{u32(out.size()), ROWS}, LEAF, 0};
        u32 head = u32(cls) << 5, runs = 1;
        for (int i = 1; i < R; i++) if (at[i] != at[i - 1] + 1) head |= 1u << (6 + i), runs++;
        out.push_back(head); out.push_back(c.face << 16 | u32(need));
        out.push_back(at[0]);
        for (int i = 1; i < R; i++) if (at[i] != at[i - 1] + 1) out.push_back(at[i]);
        ix.cells[ROWS]++; ix.classes[cls]++; ix.runs += runs; ix.recordBytes += runs == 1 && cls < 2 ? 0 : 4 + 3 * runs;
        emptyCells += empty ? 12 + 3 * runs : 0;
        return true;
    }
    Node list(const List& l) { // small exact lists of doubles
        size_t m = l.size();
        if (m > 400 || ix.lists.size() + 4 * m > 3 * n + 20000) { needTree = true; ix.cells[0]++; return {{useTree, EXACT}, LEAF, 0}; }
        u32 at = u32(ix.lists.size());
        ix.lists.push_back(double(m));
        for (auto* v : {&l.x, &l.y, &l.z}) ix.lists.insert(ix.lists.end(), v->begin(), v->end());
        size_t ids = ix.lists.size(); ix.lists.resize(ids + (m + 1) / 2);
        for (size_t i = 0; i < m; i++) memcpy(reinterpret_cast<char*>(&ix.lists[ids]) + 4 * i, &p[l.at[i]].id, 4);
        ix.cells[EXACT]++;
        return {{at, EXACT}, LEAF, 0};
    }
    // Dense groups seen from far away defeat single precision. Probe inside.
    bool blurred(const Cell& c, const List& l) {
        Rect r = rect(c); int bad = 0; vector<double> d;
        for (int i = 0; i < 5; i++) {
            double a = r.a0 + (.1 + .2 * i) * (r.a1 - r.a0), b = r.b0 + (.1 + .2 * (i * 3 % 5)) * (r.b1 - r.b0);
            Point q = lift(c.face, a, b, std::sqrt(std::max(.3, 1 - a * a - b * b)));
            d.clear(); for (size_t j = 0; j < l.size(); j++) d.push_back(dist2({l.x[j], l.y[j], l.z[j], 0}, q));
            size_t k = std::min<size_t>(11, d.size()); std::partial_sort(d.begin(), d.begin() + long(k), d.end());
            bool ok = true; for (size_t j = 1; j < k; j++) ok &= d[j] - d[j - 1] > 2e-5 * d[j];
            bad += !ok;
        }
        return bad >= 3;
    }
    Node leaf(const Cell& c, const List& l, bool empty) {
        if (empty && l.size() <= 96 && ix.lists.size() < 3 * n && blurred(c, l)) return list(l);
        Node k; if (draft(c, l, empty, k)) { k.kid[1] |= u32(empty) << 8; return k; }
        return list(l);
    }

    struct Pending {
        double gain; u32 node; Cell cell; vector<u32> at;
        bool operator<(const Pending& o) const { return gain < o.gain; }
    };
    std::priority_queue<Pending> later;
    // Expected queries per candidate examined. Assume origins resemble points:
    // mostly the local ten-neighbor density, plus a tenth spread uniformly.
    void defer(u32 node, const Cell& c, const List& l) {
        Point k[4]; corners(c, k);
        double area = std::sqrt(dist2(k[0], k[1]) * dist2(k[1], k[2])), worst = DBL_MAX; // bound on d10^2
        vector<double> top;
        for (size_t i = 0; i < l.size(); i++) { double d = 0; for (auto& q : k) d = std::max(d, dist2({l.x[i], l.y[i], l.z[i], 0}, q)); top.push_back(d); }
        if (top.size() >= 10) std::nth_element(top.begin(), top.begin() + 9, top.end()), worst = top[9];
        double mass = 10 * area / (3.14 * worst) + .1 * double(n) * area / 12.6;
        later.push({mass / double(l.size()), node, c, l.at});
    }
    // Small cells rank fewer rows but cost about 24 bytes each. Spend what the
    // rows leave of the cache budget.
    void plan() {
        target = tune.target ? tune.target : 12;
        double spare = std::max(cacheBudget - 10.4 * double(n), .07 * cacheBudget);
        ownLimit = tune.own ? size_t(tune.own) : size_t(std::min(24., 34 * double(n) / spare));
        fill_ = size_t(tune.fill ? tune.fill : n <= 400000 ? 32 : 8);
    }
    static constexpr double cacheBudget = 12e6;
    size_t ownLimit = 0, fill_ = 8;
    bool settled(const Cell& c, List& l) {
        if (l.size() > size_t(4 * maxRows) * 2) return false;
        size_t own = size_t(std::count(l.own.begin(), l.own.end(), 1));
        int r = rowsOf(l), goal = own <= ownLimit ? maxRows : target;
        if (own && r > 1) { // a single run fits into the directory entry, for 4 bytes
            auto [lo, hi] = std::minmax_element(l.at.begin(), l.at.end());
            if (*hi / 4 - *lo / 4 < u32(maxRows)) goal = own * 6 <= ownLimit ? maxRows : n <= 400000 ? 8 : target;
        }
        if (r > goal * 3 / 2) return false;
        if (l.size() > 10 && r > 8) { tighten(c, l); r = rowsOf(l); }
        return r <= goal && !coarse(c, l);
    }
    // Codes resolve a fraction of the layer width, and the width must span the
    // cell and its candidates. Ordering needs it to stay near the distances that
    // queries see, sampled here at up to three of the cell's own points.
    bool coarse(const Cell& c, const List& l) {
        if (bottom(c)) return false;
        double own = DBL_MAX; int probes = 0;
        for (size_t i = 0; i < l.size() && probes < 3; i++) if (l.own[i]) {
            Top t; probes++; Point q{l.x[i], l.y[i], l.z[i], 0};
            for (size_t j = 0; j < l.size(); j++) t.add({dist2({l.x[j], l.y[j], l.z[j], 0}, q), 0});
            if (t.worst() > 0) own = std::min(own, t.worst());
        }
        Point k[4]; corners(c, k);
        return std::max(dist2(k[0], k[2]), dist2(k[1], k[3])) > own * tune.span * tune.span;
    }
    // Split along the axis that leaves fewer candidates; kids receive reduced lists.
    int split(const Cell& c, const List& l, List* kid[2], List* other[2]) {
        int axis = longer(c);
        auto run = [&](int x, List* to[2]) { size_t t = 0; for (int s = 0; s < 2; s++) { Cell k = half(c, x, s); to[s]->clear(); if (reachable(k)) reduce(k, l, *to[s]); t += to[s]->size(); } return t; };
        size_t first = run(axis, kid);
        if (l.size() <= rough && c.da < maxDepth && c.db < maxDepth && first * 20 > l.size() * 23) {
            size_t second = run(1 - axis, other);
            if (second * 20 < first * 19) { std::swap(kid[0], other[0]); std::swap(kid[1], other[1]); return 1 - axis; }
        }
        return axis;
    }
    bool bottom(const Cell& c) const { return c.da >= maxDepth && c.db >= maxDepth; }
    // First pass, depth first: resolve every cell that contains points. Empty
    // cells that still need too many candidates wait for leftover budget.
    void grow(u32 me, const Cell& c, List& l, size_t depth) {
        bool mine = owns(l);
        if (settled(c, l) || bottom(c) || done > maxWork) { nodes[me] = leaf(c, l, !mine); return; }
        if (!mine) { defer(me, c, l); return; }
        List* kid[2] = {&scratch(4 * depth), &scratch(4 * depth + 1)}; List* other[2] = {&scratch(4 * depth + 2), &scratch(4 * depth + 3)};
        int axis = split(c, l, kid, other);
        u32 k0 = fresh(), k1 = fresh(); nodes[me] = {{k0, k1}, u8(axis), 1};
        for (int s = 0; s < 2; s++) { Cell k = half(c, axis, s); if (reachable(k)) grow(s ? k1 : k0, k, *kid[s], depth + 1); }
    }
    // Second pass, best first: refine empty space until the budget ends.
    void fill() {
        List in;
        while (!later.empty()) {
            Pending w = later.top(); later.pop();
            in.clear(); for (u32 i : w.at) in.add(p[i], i, 0);
            if (emptyCells > maxEmpty || done > maxWork || bottom(w.cell)) { nodes[w.node] = list(in); continue; }
            List* kid[2] = {&scratch(0), &scratch(1)}; List* other[2] = {&scratch(2), &scratch(3)};
            int axis = split(w.cell, in, kid, other);
            u32 k0 = fresh(), k1 = fresh(); nodes[w.node] = {{k0, k1}, u8(axis), 0};
            for (int s = 0; s < 2; s++) {
                Cell k = half(w.cell, axis, s); if (!reachable(k)) continue;
                if (settled(k, *kid[s])) nodes[s ? k1 : k0] = leaf(k, *kid[s], true); else defer(s ? k1 : k0, k, *kid[s]);
            }
        }
    }

    // -------------------------------------------------------------- directory
    struct Ref { u32 node; int da, db; bool operator==(const Ref& o) const { return node == o.node; } };
    vector<u32> entryOf; // node -> final entry, for leaves
    // Descend while the rectangle lies on one side of the split.
    Ref resolve(Ref r, const Cell& c) const {
        for (;;) {
            const Node& k = nodes[r.node];
            if (k.kind == SPLIT_A && r.da < c.da) { r.node = k.kid[c.a >> (c.da - ++r.da) & 1]; }
            else if (k.kind == SPLIT_B && r.db < c.db) { r.node = k.kid[c.b >> (c.db - ++r.db) & 1]; }
            else return r;
        }
    }
    bool inner(const Ref& r) const { return nodes[r.node].kind < LEAF; }
    // Tables over occupied cells go to part 0 of the directory, others to part 1.
    vector<u32> part[2]; vector<std::pair<int, size_t>> intoCold;
    void emit(Ref at, const Cell& c, int from, size_t slot) {
        if (!inner(at)) { part[from][slot] = entryOf[at.node]; return; }
        vector<Ref> level{at}; int ba = 0, bb = 0;
        auto cellAt = [&](size_t i) { return Cell{c.face, c.da + ba, c.db + bb, c.a << ba | u32(i >> bb), c.b << bb | u32(i & ((1u << bb) - 1))}; };
        for (;;) { // widen along the axis that separates more
            size_t fresh[2] = {0, 0}; Ref prev{~0u, 0, 0};
            for (auto& r : level) { if (!(r == prev) && inner(r)) fresh[nodes[r.node].kind]++; prev = r; }
            if (ba == 7) fresh[0] = 0; if (bb == 7) fresh[1] = 0;
            int axis = fresh[1] > fresh[0] || (fresh[1] == fresh[0] && bb < ba);
            if (!fresh[axis] || ((ba || bb) && fresh[axis] * fill_ < 2 * level.size())) break;
            vector<Ref> next(level.size() * 2);
            if (axis) bb++; else ba++;
            for (size_t i = 0; i < next.size(); i++) {
                size_t from = axis ? i >> 1 : ((i >> bb >> 1) << bb | (i & ((size_t(1) << bb) - 1)));
                next[i] = resolve(level[from], cellAt(i));
            }
            level.swap(next);
        }
        int to = !nodes[at.node].warm; vector<u32>& t = part[to];
        size_t base = (t.size() + 3) / 4;
        t.resize(base * 4 + level.size());
        part[from][slot] = u32(ba) << 27 | u32(bb) << 24 | u32(base);
        if (to) intoCold.push_back({from, slot});
        for (size_t i = 0; i < level.size(); i++) emit(level[i], cellAt(i), to, base * 4 + i);
    }

    // --------------------------------------------------------------- assembly
    void assemble() {
        auto each = [&](auto f) { for (auto& d : drafts) for (size_t i = 0; i < d.size();) {
            int runs = 1 + __builtin_popcount(d[i] >> 7), R = classRows[d[i] >> 5 & 3]; f(&d[i], R); i += 2 + size_t(runs); } };
        auto eachRow = [](const u32* d, int R, auto f) { u32 at = d[2]; const u32* run = d + 3;
            for (int i = 0; i < R; i++) { f(at); at = d[0] >> (7 + i) & 1 ? *run++ : at + 1; } };
        // A cell may use widths up to 2^slack times what it needs. Take the one at
        // which most of its rows are stored already. Occupied cells choose first.
        // Empty ones may share their layers, but add missing rows to separate ones.
        constexpr size_t layers = 6 * 32;
        vector<vector<u64>> used(2 * layers); size_t stored = 0;
        each([&](u32* d, int R) {
            bool empty = !(d >= drafts[0].data() && d < drafts[0].data() + drafts[0].size());
            u32 face = d[1] >> 16, need = d[1] & 0xffff; size_t best = 0; int least = maxRows + 1;
            for (int side = empty; side >= 0 && least; side--) for (u32 w = need; w <= std::min(need + u32(tune.slack), 31u); w++) {
                size_t k = (side ? layers : 0) + face * 32 + w;
                auto& u = used[k]; int fresh = R;
                if (!u.empty()) eachRow(d, R, [&](u32 r) { fresh -= int(u[r / 64] >> (r & 63) & 1); });
                if (fresh < least && (k >= layers || !empty || !fresh)) least = fresh, best = k;
            }
            auto& u = used[best]; if (u.empty()) u.resize(whole / 64 + 1);
            eachRow(d, R, [&](u32 r) { u[r / 64] |= 1ull << (r & 63); });
            d[1] = u32(best); stored += size_t(least);
        });
        size_t least = ix.stored = stored; if (least > 0xffffff) throw std::length_error("too many rows");
        for (int w = 0; w < 32; w++) ix.scale[w] = {std::ldexp(1., 32 - w - minWidth), float(std::ldexp(1., w + minWidth)), 0};
        // Memory order: rows only empty cells use, rows that occupied cells use,
        // records of occupied cells, records of empty cells.
        size_t rowsEnd = least * rowBytes;
        ix.blockBytes = (rowsEnd + ix.recordBytes + 64 + 16383) & ~size_t(16383);
        ix.block.reset(static_cast<u8*>(aligned_alloc(16384, ix.blockBytes)));
        if (!ix.block) throw std::bad_alloc();
        u8* out = ix.block.get(); memset(out, 0, ix.blockBytes);
        ix.row = out; ix.cell = out + rowsEnd;
        ix.source.reserve(4 * least);
        vector<vector<u32>> place(used.size()); // layer: word -> stored rows before it
        for (int warm = 0; warm < 2; warm++) { if (warm) ix.coldRowBytes = size_t(out - ix.row); for (size_t k = warm ? 0 : layers; k < (warm ? layers : 2 * layers); k++) {
            auto& u = used[k]; u32 face = u32(k % layers / 32); double grid = std::ldexp(ix.scale[k & 31].grid, -8);
            for (size_t w = 0; w < u.size(); w++) {
                place[k].push_back(u32(ix.source.size() / 4));
                for (u64 bits = u[w]; bits; bits &= bits - 1) {
                    u32 r = u32(w * 64) + u32(__builtin_ctzll(bits));
                    for (u32 j = 0; j < 4; j++) {
                        double s[2]; plane(face, p[4 * r + j], s);
                        for (int i : {0, 1}) { u32 code = u32(int64_t(std::nearbyint(s[i] * grid))); memcpy(out + 12 * i + 3 * j, &code, 3); }
                        memcpy(out + 24 + 4 * j, &p[4 * r + j].id, 4); ix.source.push_back(ix.order[4 * r + j]);
                    }
                    out += rowBytes;
                }
            }
        } }
        ix.hotRows = (size_t(out - ix.row) - ix.coldRowBytes) / rowBytes;
        // Records, then directory entries for leaves.
        vector<vector<u32>> offset(2);
        u8* base = out;
        for (int e : {0, 1}) { auto& d = drafts[e]; offset[e].assign(d.size(), 0); if (e) ix.warmRecordBytes = size_t(out - base);
            for (size_t i = 0; i < d.size();) {
                size_t k = d[i + 1]; u32 level = u32(k & 31);
                int runs = 1 + __builtin_popcount(d[i] >> 7);
                auto stored = [&](u32 r) { return place[k][r / 64] + u32(__builtin_popcountll(used[k][r / 64] & ((1ull << (r & 63)) - 1))); };
                u32 h = d[i] | level, cls = h >> 5 & 3;
                if (runs == 1 && cls < 2) { offset[e][i] = INLINE << 30 | cls << 29 | level << 24 | stored(d[i + 2]); i += 3; continue; }
                offset[e][i] = ROWS << 30 | u32(out - base);
                memcpy(out, &h, 4); out += 4;
                for (int j = 0; j < runs; j++, out += 3) { u32 s = stored(d[i + 2 + size_t(j)]); memcpy(out, &s, 3); }
                i += 2 + size_t(runs);
            } }
        entryOf.assign(nodes.size(), EXACT << 30 | useTree);
        for (size_t i = 0; i < nodes.size(); i++) { auto& k = nodes[i]; if (k.kind != LEAF) continue;
            u32 tag = k.kid[1] & 255;
            entryOf[i] = tag == ROWS ? offset[k.kid[1] >> 8][k.kid[0]] : EXACT << 30 | k.kid[0]; }
    }
    void run() {
        p.assign(ix.points, ix.points + n); for (size_t i = 0; i < n; i++) p[i].id = u32(i);
        arrange(0, n);
        ix.order.resize(n); for (size_t i = 0; i < n; i++) ix.order[i] = p[i].id, p[i].id = ix.points[p[i].id].id;
        findTwins();
        rowStamp.assign(n / 4 + 1, 0); pointStamp.assign(n, 0);
        plan();
        maxEmpty = size_t(tune.empty) * n + 65536; maxWork = size_t(tune.work) * (n + std::min<size_t>(n, 200000));
        vector<u8> face(n); for (size_t i = 0; i < n; i++) face[i] = u8(locate(p[i]).face);
        u32 root[6];
        for (u32 f = 0; f < 6; f++) root[f] = fresh();
        for (u32 f = 0; f < 6; f++) {
            List all, l; for (size_t i = 0; i < n; i++) all.add(p[i], u32(i), face[i] == f);
            Cell c{f, 0, 0, 0, 0}; reduce(c, all, l); all = {}; grow(root[f], c, l, 1);
        }
        fill();
        ix.work = double(done) / double(n);
        pool.clear();
        assemble();
        if (!needTree && !tune.keepTree) ix.tree = {}, ix.order = {};
        ix.tree.shrink_to_fit();
        int top = 1; while (top < 9 && (size_t(6) << (2 * top + 2)) <= nodes.size() / 2) top++;
        ix.topBits = top;
        part[0].assign(size_t(6) << (2 * top), 0);
        for (u32 f = 0; f < 6; f++) for (u32 i = 0; i < 1u << top; i++) for (u32 j = 0; j < 1u << top; j++) {
            Cell c{f, top, top, i, j};
            emit(resolve({root[f], 0, 0}, c), c, 0, ((size_t(f) << top | i) << top) | j);
        }
        part[0].resize((part[0].size() + 3) & ~size_t(3)); ix.warmTrie = part[0].size();
        if ((part[0].size() + part[1].size()) / 4 > 0xffffff) throw std::length_error("directory too large");
        for (auto& [k, slot] : intoCold) part[k][slot] += u32(ix.warmTrie / 4);
        ix.trie.reserve(part[0].size() + part[1].size());
        for (auto& t : part) ix.trie.insert(ix.trie.end(), t.begin(), t.end()), t = {};
#ifndef RW_NO_WARM
        ix.sweeps = ix.warmBytes() < 20000000 ? tune.sweeps : std::min(tune.sweeps, 1); ix.warm();
#endif
    }
};

inline Index* make(const Point* p, size_t n) {
    auto start = std::chrono::steady_clock::now();
    auto ix = std::make_unique<Index>();
    ix->points = p; ix->n = n;
    Builder(*ix).run();
    ix->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (getenv("RW_STATS"))
        fprintf(stderr, "n=%zu build=%.2fs work=%.0f B/pt: total %.1f working set %.1f fast path %.1f = rows %.1f (cells with points %.1f) records %.1f directory %.1f | cells rows=%zu (8:%zu 12:%zu 16:%zu 24:%zu) exact=%zu tree=%zu runs/cell %.1f\n",
                n, ix->seconds, ix->work, double(ix->bytes()) / n, double(ix->warmBytes()) / n, double(ix->hotBytes()) / n, double(ix->stored) * rowBytes / n, double(ix->hotRows) * rowBytes / n, double(ix->recordBytes) / n, 4. * ix->trie.size() / n,
                ix->cells[ROWS], ix->classes[0], ix->classes[1], ix->classes[2], ix->classes[3], ix->cells[EXACT], ix->cells[0], double(ix->runs) / std::max<size_t>(1, ix->cells[ROWS]));
    return ix.release();
}
} // namespace rows
