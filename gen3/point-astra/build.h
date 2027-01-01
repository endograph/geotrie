#pragma once
#include <chrono>
#include <queue>
// Construction: refine cube-face cells, carrying for each one every point that
// can be among the ten nearest of some query in the cell.
namespace atlas {

struct Builder {
    using D2 = float64x2_t;
    struct List { // candidates of one cell, structure of arrays
        vector<double> x, y, z; vector<u32> row; vector<u8> own; // own: lies in the cell
        size_t size() const { return row.size(); }
        void clear() { x.clear(); y.clear(); z.clear(); row.clear(); own.clear(); }
        void add(const List& s, size_t i) { x.push_back(s.x[i]); y.push_back(s.y[i]); z.push_back(s.z[i]); row.push_back(s.row[i]); own.push_back(s.own[i]); }
        void add(const Point& p, u32 r) { x.push_back(p.x); y.push_back(p.y); z.push_back(p.z); row.push_back(r); own.push_back(0); }
    };
    using Cell = Prefix; // key: high `depth` Morton bits
    struct Rect { double a0, a1, b0, b1; };         // bounds on the minor components
    struct Node { u32 kid[2]; };
    static constexpr u32 hotLeaf = ~0u, coldLeaf = ~0u - 1; // in kid[0]; kid[1] is the entry

    static constexpr int maxDepth = 56;
    Index& ix;
    const Point* points; size_t n;
    vector<Node> nodes;
    // Records of cells with and without points, each plus slack for SIMD loads.
    vector<u8> data[2]; size_t filled[2] = {}, used = 0, done = 0;
    static constexpr size_t slack = 1024;
    vector<List> stack;
    vector<double> dist;          // four corner distances per candidate
    vector<std::pair<double, u32>> sorted;
    vector<double> keptDist;
    vector<u32> kept;
    bool needTree = false;
    double diagonal = 0, tenth = 1; // of the cell last reduced: squared diagonal, bound on d10^2

    explicit Builder(Index& i) : ix(i), points(i.points), n(i.n), stack(maxDepth + 2) {}

    static Rect rect(const Cell& c) {
        u64 u = 0, v = 0; int nu = 0, nv = 0;
        for (int i = 0; i < c.depth; i++) {
            u64 bit = c.key >> (63 - i) & 1;
            if (i & 1) v = v * 2 + bit, nv++; else u = u * 2 + bit, nu++;
        }
        auto at = [](u64 k, int bits) { return (std::ldexp(double(k), 32 - bits) - 0x1p31) / cellScale; };
        return {at(u, nu), at(u + 1, nu), at(v, nv), at(v + 1, nv)};
    }
    static Point lift(u32 face, double a, double b, double m) { // normalize (a,b,m)
        double c[3]; int axis = face / 2;
        double s = 1 / std::sqrt(a * a + b * b + m * m);
        c[axis] = face & 1 ? -m * s : m * s; c[axes[axis][0]] = a * s; c[axes[axis][1]] = b * s;
        return {c[0], c[1], c[2], 0};
    }
    // Face points have a^2 + b^2 <= 2/3, so some corner squares are unreachable.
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
        double rr = a * a + b * b, side = std::max(r.a1 - r.a0, r.b1 - r.b0);
        double q[4][2];
        // Images of cell edges bend by at most max|F''| side^2 / 8, and
        // |F''| <= 3 r / m^5 along either axis. Push each chord out that far.
        double m = std::sqrt(std::max(.1, 1 - rr)), e = 3 * std::sqrt(rr) / (m * m * m * m * m) * side * side / 8 + slack;
        if (rr < .75 && e < .12 * side) {
            double p[4][2] = {{r.a0, r.b0}, {r.a1, r.b0}, {r.a1, r.b1}, {r.a0, r.b1}}, n[4][2]; // n: unit outward normals
            for (auto& v : p) { double t = 1 / std::sqrt(1 - v[0] * v[0] - v[1] * v[1]); v[0] *= t; v[1] *= t; }
            for (int i = 0; i < 4; i++) {
                double* s = p[i]; double* t = p[(i + 1) & 3];
                double x = t[1] - s[1], y = s[0] - t[0], l = 1 / std::sqrt(x * x + y * y);
                n[i][0] = x * l; n[i][1] = y * l;
            }
            for (int i = 0; i < 4; i++) { // the shift d of corner i has n.d = e for both its edges
                double *s = n[(i + 3) & 3], *t = n[i], det = s[0] * t[1] - s[1] * t[0];
                q[i][0] = p[i][0] + e * (t[1] - s[1]) / det; q[i][1] = p[i][1] + e * (s[0] - t[0]) / det;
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

    // Keep points with fewer than ten dominators. A point nearer to all four
    // corner directions is nearer everywhere in their cone.
    void reduce(const Cell& cell, const List& in, const vector<u8>& own, List& out) {
        size_t m = in.size();
        Point c[4]; corners(cell, c);
        double diag = std::max(dist2(c[0], c[2]), dist2(c[1], c[3]));
        dist.resize(4 * m + 4);
        double best[10]; std::fill(best, best + 10, 1e9);
        for (size_t i = 0; i < m; i++) {
            double top = 0;
            for (int j = 0; j < 4; j++) {
                double dx = in.x[i] - c[j].x, dy = in.y[i] - c[j].y, dz = in.z[i] - c[j].z;
                double d = dx * dx + dy * dy + dz * dz;
                dist[4 * i + j] = d; top = std::max(top, d);
            }
            if (top < best[9]) {
                int k = 9;
                while (k && top < best[k - 1]) { best[k] = best[k - 1]; k--; }
                best[k] = top;
            }
        }
        const double rel = 1 + 1e-14, abs = 1e-14 * diag;
        double limit = best[9] * rel + abs;
        diagonal = diag; tenth = best[9];
        out.clear();
        sorted.clear();
        for (size_t i = 0; i < m; i++) {
            const double* d = &dist[4 * i];
            double low = std::min(std::min(d[0], d[1]), std::min(d[2], d[3]));
            if (low > limit) continue;
            sorted.push_back({d[0] + d[1] + d[2] + d[3], u32(i)});
        }
        // Large lists contain mostly interior points; exact dominance pays later.
        if (sorted.size() > 400) {
            for (auto& s : sorted) { out.add(in, s.second); out.own.back() = own[s.second]; }
            return;
        }
        std::sort(sorted.begin(), sorted.end(), [&](auto& a, auto& b) {
            return a.first < b.first || (a.first == b.first && points[in.row[a.second]].id < points[in.row[b.second]].id); });
        keptDist.clear(); kept.clear();
        D2 scale = vdupq_n_f64(rel), add = vdupq_n_f64(abs);
        for (auto& s : sorted) {
            const double* d = &dist[4 * s.second];
            D2 a = vld1q_f64(d), b = vld1q_f64(d + 2);
            int count = 0; size_t k = kept.size();
            for (size_t j = 0; j < k && count < 10; j++) {
                D2 e = vfmaq_f64(add, vld1q_f64(&keptDist[4 * j]), scale), f = vfmaq_f64(add, vld1q_f64(&keptDist[4 * j + 2]), scale);
                uint64x2_t less = vandq_u64(vcltq_f64(e, a), vcltq_f64(f, b));
                if (vgetq_lane_u64(less, 0) & vgetq_lane_u64(less, 1)) count++;
                else if (in.x[kept[j]] == in.x[s.second] && in.y[kept[j]] == in.y[s.second] && in.z[kept[j]] == in.z[s.second]) count++;
            }
            if (count >= 10) continue;
            kept.push_back(s.second); keptDist.insert(keptDist.end(), d, d + 4);
            out.add(in, s.second); out.own.back() = own[s.second];
        }
    }

    static size_t fastBytes(size_t m) { m = (m + 3) & ~size_t(3); return sizeof(Head) + 10 * m; }
    static size_t exactBytes(size_t m) { return 8 + 28 * m; }

    u32 place(size_t bytes, bool cold) {
        size_t at = filled[cold];
        // Keep frequently accessed lists on cache-line boundaries.
        size_t alignment = cold ? 8 : 128;
        bytes = (bytes + alignment - 1) & ~(alignment - 1);
        if ((used + bytes) / 8 > lowbits) throw std::length_error("atlas too large");
        filled[cold] += bytes; used += bytes;
        if (data[cold].size() < filled[cold] + slack) data[cold].resize(std::max(filled[cold] + slack, data[cold].size() * 3 / 2));
        return u32(at / 8);
    }
    bool leafFast(const Cell& c, const List& l, bool cold, u32& entry) {
        u32 rows[maxList]; size_t m = l.size();
        std::copy(l.row.begin(), l.row.end(), rows);
        auto plane = [&](const Point& p, double out[2]) { // stereographic, face c.face
            const double* v = &p.x; int axis = c.face / 2;
            double t = 1 + (c.face & 1 ? -v[axis] : v[axis]);
            out[0] = v[axes[axis][0]] / t; out[1] = v[axes[axis][1]] / t;
            return t > .5;
        };
        double lo[2] = {9, 9}, hi[2] = {-9, -9}, pos[maxList][2];
        for (size_t i = 0; i < m; i++) {
            if (!plane(points[rows[i]], pos[i])) return false;
            for (int k = 0; k < 2; k++) lo[k] = std::min(lo[k], pos[i][k]), hi[k] = std::max(hi[k], pos[i][k]);
        }
        double span = std::max(std::max(hi[0] - lo[0], hi[1] - lo[1]) * (1 + 0x1p-22), minWidth);
        double width = std::exp2(std::ceil(std::log2(span)));
        if (width > maxWidth) return false;
        Point corner[4]; corners(c, corner);
        for (auto& k : corner) {
            double p[2]; plane(k, p);
            if (std::fabs(p[0] - lo[0]) > maxOffset * width || std::fabs(p[1] - lo[1]) > maxOffset * width) return false;
        }
        Rect r = rect(c);
        u32 at = place(fastBytes(m), cold);
        u8* q = &data[cold][size_t(at) * 8];
        Head h{lo[0] / width, lo[1] / width, float(1 / width), u32(m)};
        u32 code[maxList][2];
        for (size_t i = 0; i < m; i++) {
            for (int k = 0; k < 2; k++) {
                double v = std::nearbyint((pos[i][k] - lo[k]) / width * 0x1p24);
                u32 t = code[i][k] = u32(std::min(v, 0x1p24 - 1));
                u8 b[3] = {u8(t), u8(t >> 8), u8(t >> 16)};
                memcpy(q + sizeof h + i / 4 * 24 + 12 * k + i % 4 * 3, b, 3);
            }
            memcpy(q + sizeof h + 6 * ((m + 3) & ~size_t(3)) + 4 * i, &points[rows[i]].id, 4);
        }
        h.count |= distinctFlag;
        for (size_t i = 0; i < m; i++) for (size_t j = 0; j < i; j++)
            if (code[i][0] == code[j][0] && code[i][1] == code[j][1]) {
                auto &s = points[rows[i]], &t = points[rows[j]];
                if (s.x != t.x || s.y != t.y || s.z != t.z) h.count &= ~distinctFlag;
            }
        memcpy(q, &h, sizeof h);
        // Distant dense groups can defeat single precision. Probe at the cell's own
        // points, or inside an empty cell, before accepting the compact form.
        int bad = 0, probes = 0; double x[2]; u32 out[10];
        for (size_t i = 0; i < l.size() && probes < 5; i++) {
            if (!l.own[i]) continue;
            bad += !Index::fast(q, vld1q_f64(pos[i]), out); probes++;
        }
        for (int i = 0; probes < 5 && i < 5; i++) {
            if (!i && probes) break;
            double a = r.a0 + (.1 + .2 * i) * (r.a1 - r.a0), b = r.b0 + (.1 + .2 * (i * 3 % 5)) * (r.b1 - r.b0);
            plane(lift(c.face, a, b, std::sqrt(std::max(.3, 1 - a * a - b * b))), x);
            bad += !Index::fast(q, vld1q_f64(x), out); probes++;
        }
        if (2 * bad > probes && (h.count & distinctFlag)) {
            bool twins = false;
            for (size_t i = 0; i < m; i++) for (size_t j = 0; j < i; j++) twins |= code[i][0] == code[j][0] && code[i][1] == code[j][1];
            if (!twins) { used -= filled[cold] - size_t(at) * 8; filled[cold] = size_t(at) * 8; return false; }
        }
        entry = FAST << 30 | at; ix.cells[FAST]++; ix.listed += m;
        return true;
    }
    Node leaf(const Cell& c, const List& l) {
        u32 entry; size_t m = l.size();
        bool cold = !owns(l);
        u32 tag = cold ? coldLeaf : hotLeaf;
        if (m > size_t(maxList) || used > hardBytes) return tree();
        if (leafFast(c, l, cold, entry)) return {{tag, entry}};
        u32 at = place(exactBytes(m), cold);
        u8* q = &data[cold][size_t(at) * 8];
        u64 count = m; memcpy(q, &count, 8);
        memcpy(q + 8, l.x.data(), 8 * m); memcpy(q + 8 + 8 * m, l.y.data(), 8 * m); memcpy(q + 8 + 16 * m, l.z.data(), 8 * m);
        for (size_t i = 0; i < m; i++) memcpy(q + 8 + 24 * m + 4 * i, &points[l.row[i]].id, 4);
        ix.cells[EXACT]++;
        return {{tag, EXACT << 30 | at}};
    }
    Node tree() { needTree = true; ix.cells[TREE]++; return {{hotLeaf, TREE << 30}}; }

    struct Pending {
        double gain; u32 node; Cell cell; vector<u32> rows;
        bool operator<(const Pending& o) const { return gain < o.gain; }
    };
    std::priority_queue<Pending> later;
    // Expected queries per candidate examined. Assume origins resemble points:
    // mostly the local ten-neighbor density, plus a tenth spread uniformly.
    void defer(u32 node, const Cell& c, const List& l) {
        double area = diagonal, mass = 10 * area / (3.14 * tenth) + .1 * n * area / 12.6;
        later.push({mass / l.size(), node, c, l.row});
    }
    size_t softBytes, hardBytes, maxWork;

    static Cell half(const Cell& c, int s) { return c.child(s); }
    // Mark which of the parent's own points fall in half `s`. Only a heuristic.
    static void claim(const Cell& c, int s, const List& parent, vector<u8>& own) {
        Rect r = rect(half(c, 0)); int axis = axes[c.face / 2][c.depth & 1];
        const vector<double>& x = axis == 0 ? parent.x : axis == 1 ? parent.y : parent.z;
        double cut = c.depth & 1 ? r.b1 : r.a1;
        own.resize(parent.size());
        for (size_t i = 0; i < own.size(); i++) own[i] = parent.own[i] & ((x[i] >= cut) == (s == 1));
    }
    // A list must serve every query in the cell, but each subcell needs less. Keep
    // the union of the subcells' lists. Gives up, returning false, past maxList.
    List sub[ATLAS_TIGHT + 2]; vector<u32> stamp; u32 mark = 0; size_t met = 0;
    bool survey(const Cell& c, const List& l, int levels) {
        if (!levels || c.depth >= maxDepth) {
            for (u32 r : l.row) if (stamp[r] != mark) stamp[r] = mark, met++;
            return met <= size_t(maxList);
        }
        for (int s = 0; s < 2; s++) {
            Cell k = half(c, s);
            if (!reachable(k)) continue;
            reduce(k, l, l.own, sub[levels]);
            if (!survey(k, sub[levels], levels - 1)) return false;
        }
        return true;
    }
    bool tighten(const Cell& c, List& l) {
        if (stamp.empty()) stamp.resize(n);
        ++mark; met = 0;
        if (!survey(c, l, ATLAS_TIGHT)) return false;
        List& t = sub[0]; t.clear();
        for (size_t i = 0; i < l.size(); i++) if (stamp[l.row[i]] == mark) t.add(l, i);
        std::swap(l, t);
        return true;
    }
    static bool owns(const List& l) { return std::find(l.own.begin(), l.own.end(), 1) != l.own.end(); }
    // Unreachable cells keep the initial entry, which is never followed.
    u32 fresh() { nodes.push_back({{hotLeaf, TREE << 30}}); return u32(nodes.size() - 1); }

    // First pass, depth first: resolve every cell that contains points. Empty
    // cells that still need too many candidates wait for leftover budget.
    void grow(u32 me, const Cell& c, const List& parent, vector<u8>& own) {
        if (!reachable(c)) return;
        List& l = stack[c.depth]; done += parent.size();
        reduce(c, parent, own, l);
        bool mine = owns(l);
        if (mine && l.size() > 10 && l.size() <= size_t(maxList) * 4 / 3) tighten(c, l);
        if (l.size() > size_t(maxList) && c.depth < maxDepth && used < hardBytes && done < maxWork) {
            if (!mine) { defer(me, c, l); return; }
            for (int s = 0; s < 2; s++) {
                claim(c, s, l, own);
                u32 kid = fresh(); if (!s) nodes[me].kid[0] = kid; else nodes[me].kid[1] = kid;
                grow(kid, half(c, s), l, own);
            }
        } else nodes[me] = leaf(c, l);
    }
    // Second pass, best first: refine empty space until the budget ends.
    void fill() {
        List in, out; vector<u8> own;
        while (!later.empty()) {
            Pending p = later.top(); later.pop();
            if (used >= softBytes || done >= maxWork || p.cell.depth == maxDepth) {
                nodes[p.node] = tree(); continue;
            }
            in.clear(); for (u32 r : p.rows) in.add(points[r], r);
            own.assign(in.size(), 0);
            for (int s = 0; s < 2; s++) {
                Cell k = half(p.cell, s); u32 kid = fresh(); nodes[p.node].kid[s] = kid;
                if (!reachable(k)) continue;
                done += in.size(); reduce(k, in, own, out);
                if (out.size() > size_t(maxList)) defer(kid, k, out);
                else nodes[kid] = leaf(k, out);
            }
        }
    }

    bool isLeaf(u32 v) const { return nodes[v].kid[0] >= coldLeaf; }
    // Cold records follow the hot ones in the final arena.
    u32 entry(u32 v) const { return nodes[v].kid[1] + (nodes[v].kid[0] == coldLeaf ? u32(filled[0] / 8) : 0); }
    // Level-compressed trie over the binary cells.
    void emit(u32 node, size_t slot) {
        if (isLeaf(node)) { ix.trie[slot] = entry(node); return; }
        vector<u32> level{node}, next; int bits = 0;
        for (int b = 1; b <= 16; b++) {
            next.clear(); size_t fresh = 0;
            for (u32 v : level) for (int s = 0; s < 2; s++) {
                bool leaf = isLeaf(v);
                next.push_back(leaf ? v : nodes[v].kid[s]); fresh += !leaf;
            }
            if (b > 1 && fresh * ATLAS_FILL < next.size()) break;
            level.swap(next); bits = b;
        }
        size_t base = ix.trie.size();
        if (base / 2 > 0x1ffffff) throw std::length_error("atlas trie too large");
        ix.trie.resize(base + level.size());
        ix.trie[slot] = u32(bits) << 25 | u32(base / 2);
        for (size_t i = 0; i < level.size();) {
            size_t j = i + 1;
            while (j < level.size() && level[j] == level[i]) j++;
            if (isLeaf(level[i])) std::fill(ix.trie.begin() + base + i, ix.trie.begin() + base + j, entry(level[i]));
            else emit(level[i], base + i);
            i = j;
        }
    }
    void run() {
        List all;
        for (size_t i = 0; i < n; i++) all.add(points[i], u32(i));
        softBytes = size_t(ATLAS_BYTES) * n + 65536; hardBytes = 2 * softBytes;
        maxWork = size_t(ATLAS_WORK) * (n + std::min<size_t>(n, 100000));
        u32 root[6]; vector<u8> face(n), own(n);
        for (size_t i = 0; i < n; i++) face[i] = u8(locate(points[i]).face);
        for (u32 f = 0; f < 6; f++) {
            for (size_t i = 0; i < n; i++) own[i] = face[i] == f;
            root[f] = fresh(); own.resize(n); grow(root[f], {f, 0, 0}, all, own); own.resize(n);
        }
        fill();
        ix.work = double(done) / n;
        all = {}; stack.clear(); stack.shrink_to_fit();
        int top = 0;
        while (top < 20 && (size_t(12) << top) * 4 <= nodes.size()) top++;
        // Widen the root for broad, evenly occupied faces. Avoid paying
        // for uniform expansion when most points share a few prefixes.
        size_t population[6][256] = {};
        for (size_t i=0;i<n;++i) {
            Place w=locate(points[i]);
            ++population[w.face][w.key>>56];
        }
        size_t peak=0;
        for (auto& f:population) for (auto v:f) peak=std::max(peak,v);
        top = std::max(top, 1);
        if (peak*200 < n) top=std::min(20,top+3);
        ix.topShift = 64 - top;
        ix.trie.assign(size_t(6) << top, 0);
        for (u32 f = 0; f < 6; f++) for (size_t i = 0; i < size_t(1) << top; i++) {
            u32 v = root[f];
            for (int b = top - 1; b >= 0 && !isLeaf(v); b--) v = nodes[v].kid[i >> b & 1];
            emit(v, (size_t(f) << top) + i);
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
        ix.arenaBytes = (used + slack + 16383) & ~size_t(16383);
        ix.arena = static_cast<u8*>(aligned_alloc(16384, ix.arenaBytes));
        if (!ix.arena) throw std::bad_alloc();
        for (int k : {1, 0}) { memcpy(ix.arena + (k ? filled[0] : 0), data[k].data(), filled[k]); data[k] = {}; }
        memset(ix.arena + used, 0, ix.arenaBytes - used);
#ifndef ATLAS_NO_WARM
        // Read everything once. Records that own points, then the trie, come last
        // and so stay cached if the whole arena does not fit.
        u64 sum = 0;
        for (size_t i = (used + 127) / 128; i--;) sum += ix.arena[i * 128];
        asm volatile("" : : "r"(sum));
#endif
        nodes = {};
        ix.trie = vector<u32>(ix.trie); // compact, and most recently touched
    }
};

inline Index* make(const Point* p, size_t n) {
    auto start = std::chrono::steady_clock::now();
    auto ix = std::make_unique<Index>();
    ix->points = p; ix->n = n;
    if (ix->bands.construct(p,n)) {
        ix->order.resize(n);
        for (size_t i = 0; i < n; ++i) ix->order[i] = u32(i);
        ix->plant(1,0,n);
    } else Builder(*ix).run();
    ix->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (getenv("ATLAS_STATS"))
        fprintf(stderr, "atlas n=%zu build=%.2fs work/pt=%.0f bytes/pt=%.1f (records %.1f trie %.1f) cells fast=%zu exact=%zu tree=%zu mean list=%.1f\n",
                n, ix->seconds, ix->work, double(ix->bytes()) / n, double(ix->arenaBytes) / n, 4. * ix->trie.size() / n,
                ix->cells[FAST], ix->cells[EXACT], ix->cells[TREE], double(ix->listed) / std::max<size_t>(1, ix->cells[FAST]));
    return ix.release();
}
} // namespace atlas
