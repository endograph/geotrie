#pragma once
#include "cells.h"
// Construction of one atlas. Halve rectangles of each cube face, carrying every
// point that can be among the ten nearest of some query inside, until the list
// fits one record. Cells that contain points come first; empty space gets what
// remains of the byte budget, by expected queries per candidate examined. Given the
// origins to expect, all cells go in that order, and those without any are left out.
// Carried over from gen4/opus/build.h.
namespace earth {
struct AtlasBuilder {
    struct List { // candidates of one cell, structure of arrays; all but `at` may be longer than size()
        vector<double> x, y, z; vector<u32> at; vector<u8> own; // at: position in p; own: lies in the cell
        size_t size() const { return at.size(); }
        void clear() { at.clear(); }
        void room(size_t m) { if (x.size() < m) { m += m / 2; x.resize(m); y.resize(m); z.resize(m); own.resize(m); } }
        void add(const List& s, size_t i) { size_t k = size(); room(k + 1); x[k] = s.x[i]; y[k] = s.y[i]; z[k] = s.z[i]; own[k] = s.own[i]; at.push_back(s.at[i]); }
        void add(const Site& p, u32 i, u8 o) { size_t k = size(); room(k + 1); x[k] = p.x; y[k] = p.y; z[k] = p.z; own[k] = o; at.push_back(i); }
    };
    struct Cell { u32 face; int da, db; u32 a, b; };  // high da (db) bits of each coordinate
    struct Rect { double a0, a1, b0, b1; };           // bounds on the minor components
    enum : u32 { SPLIT_A, SPLIT_B, LEAF, NONE };
    struct Node { u32 kid[2]; u32 kind; };            // LEAF: offset in drafts, size
    static constexpr int maxDepth = 28;               // per axis

    static constexpr int tightLevels = 4; // levels of subcells used to tighten a final list
    Chart& ix;
    vector<Site> p; size_t n; size_t lineBudget, maxWork, done = 0, lines = 0;
    vector<Node> nodes; vector<u32> drafts;
    vector<std::unique_ptr<List>> pool;
    static constexpr size_t smallest = 256; // points worth an atlas; records must be able to fill up
    // Where searches are expected, as cell addresses by face. For a label this is where
    // places of any kind are, not only its own. Empty: assume origins resemble the points.
    using Origins = std::array<vector<std::array<u32, 2>>, 6>; Origins origins; bool aimed; double worth; // least gain for which empty space is refined
    AtlasBuilder(Chart& i, vector<Site> points, size_t budget, double work, double least, const Origins* o = nullptr) : // work: candidates examined per point before giving up
        ix(i), p(std::move(points)), n(p.size()), lineBudget(budget / lineBytes),
        maxWork(size_t(work * double(n + std::min<size_t>(n, 200000)))), origins(o ? *o : Origins{}), aimed(o), worth(least) {}
#include "geometry.inc"
    // ------------------------------------------------------------- refinement
    vector<u32> stamp;
    List& scratch(size_t i) { while (pool.size() <= i) pool.push_back(std::make_unique<List>()); return *pool[i]; }
    static bool bottom(const Cell& c) { return c.da >= maxDepth && c.db >= maxDepth; }
    static int longer(const Cell& c) { // axis of the longer side, allowing for foreshortening
        Rect r = rect(c); double a = (r.a0 + r.a1) / 2, b = (r.b0 + r.b1) / 2, m = std::max(.3, 1 - a * a - b * b);
        double la = (r.a1 - r.a0) * std::sqrt(1 + a * a / m), lb = (r.b1 - r.b0) * std::sqrt(1 + b * b / m);
        if (c.da >= maxDepth) return 1; if (c.db >= maxDepth) return 0;
        return lb > la;
    }
    // A list must serve every query in the cell, but each subcell needs less.
    // Keep the union of the subcells' lists.
    List tight[6]; u32 surveys = 0; size_t needed = 0; // points some subcell needs so far
    void survey(const Cell& c, const List& l, int levels) {
        if (!levels || bottom(c)) { for (u32 i : l.at) needed += stamp[i] != surveys, stamp[i] = surveys; return; }
        int axis = longer(c);
        for (int s = 0; s < 2 && needed <= size_t(maxList); s++) {
            Cell k = half(c, axis, s); if (!reachable(k)) continue;
            List& t = tight[levels]; reduce(k, l, t); survey(k, t, levels - 1);
        }
    }
    bool tighten(const Cell& c, List& l) { // false, with l as it was, if too many remain
        ++surveys; needed = 0; survey(c, l, std::min(tightLevels, 5)); if (needed > size_t(maxList)) return false;
        List& t = tight[0]; t.clear();
        for (size_t i = 0; i < l.size(); i++) if (stamp[l.at[i]] == surveys) t.add(l, i);
        std::swap(l, t); return true;
    }
    static bool owns(const List& l) { return l.size() && memchr(l.own.data(), 1, l.size()); }
    u32 fresh() { nodes.push_back({{0, 0}, NONE}); return u32(nodes.size() - 1); }
    // Record frame: origin and a power-of-two width that spans the candidates and
    // keeps every query of the cell within maxOffset widths.
    bool frame(const Cell& c, const u32* at, size_t m, double lo[2], double& width) const {
        double hi[2] = {-9, -9}, from[2], to[2], s[2]; lo[0] = lo[1] = 9;
        for (size_t i = 0; i < m; i++) { if (!plane(c.face, p[at[i]], s)) return false; for (int k : {0, 1}) lo[k] = std::min(lo[k], s[k]), hi[k] = std::max(hi[k], s[k]); }
        extent(c, from, to); double off = 0, span = minWidth;
        for (int k : {0, 1}) { span = std::max(span, (hi[k] - lo[k]) * (1 + 0x1p-22)); off = std::max(off, std::max(to[k] - lo[k], lo[k] - from[k])); }
        width = std::exp2(std::ceil(std::log2(std::max(span, off / maxOffset * (1 + 0x1p-22)))));
        return width <= maxWidth;
    }
    bool settled(const Cell& c, List& l, const List* parent) { // parent: a longer list to fill up from
        if (l.size() > size_t(maxList) * 4 / 3) return false;
        spare = l.at; if (!tighten(c, l)) return false;
        if (l.at.empty()) for (size_t i = 0; i < std::min(spare.size(), size_t(maxList)); i++) l.add(p[spare[i]], spare[i], 0); // no query can land here
        if (parent) spare.insert(spare.end(), parent->at.begin(), parent->at.end());
        complete(c, l); double lo[2], w; return l.size() % perLine == 0 && frame(c, l.at.data(), l.size(), lo, w);
    }
    // Fill the last line with other points of the set, nearest first, so that every
    // lane is real. Tree order supplies neighbors when the cell runs out.
    vector<u32> spare;
    void complete(const Cell& c, List& l) {
        size_t want = linesFor(l.size()) * size_t(perLine); if (l.size() == want) return;
        ++surveys; for (u32 i : l.at) stamp[i] = surveys;
        Site k[4]; corners(c, k); Site m{(k[0].x + k[2].x) / 2, (k[0].y + k[2].y) / 2, (k[0].z + k[2].z) / 2, 0};
        std::erase_if(spare, [&](u32 i) { return stamp[i] == surveys; });
        std::sort(spare.begin(), spare.end(), [&](u32 i, u32 j) { return dist2(p[i], m) < dist2(p[j], m); });
        for (u32 i : spare) if (l.size() < want && stamp[i] != surveys) stamp[i] = surveys, l.add(p[i], i, 0);
        size_t from = l.at.empty() ? 0 : l.at[0];
        for (size_t step = 1; l.size() < want && step < n; step++) for (size_t v : {from + step, from - step}) if (v < n && l.size() < want && stamp[v] != surveys) stamp[v] = surveys, l.add(p[v], u32(v), 0);
    }
    Node leaf(const List& l) {
        Node k{{u32(drafts.size()), u32(l.size())}, LEAF}; lines += linesFor(l.size()); ix.cells++; ix.listed += l.size();
        drafts.insert(drafts.end(), l.at.begin(), l.at.end()); return k;
    }
    struct Pending {
        double gain; u32 node; Cell cell; vector<u32> at; size_t from, to; // range of origins inside
        bool operator<(const Pending& o) const { return gain < o.gain; }
    };
    std::priority_queue<Pending> later;
    // No record of the cell or of any part of it can hold these points: each is too far
    // from all of the cell for a frame. Splitting would go on for ever, as it did on the
    // far side of the globe from a city.
    bool hopeless(const Cell& c, const List& l) const {
        double from[2], to[2], s[2]; extent(c, from, to);
        for (u32 i : l.at) if (plane(c.face, p[i], s) && std::max(std::max(from[0] - s[0], s[0] - to[0]), std::max(from[1] - s[1], s[1] - to[1])) <= maxOffset * maxWidth) return false;
        return true;
    }
    // Assume origins resemble points: mostly the local ten-neighbor density, plus
    // a tenth spread uniformly.
    void defer(u32 node, const Cell& c, const List& l, size_t from = 0, size_t to = 0) {
        if (hopeless(c, l)) return;
        if (aimed) { if (to > from) later.push({double(to - from) / double(l.size()), node, c, l.at, from, to}); return; }
        Site k[4]; corners(c, k);
        double area = std::sqrt(dist2(k[0], k[1]) * dist2(k[1], k[2])), worst = DBL_MAX; // bound on d10^2
        vector<double> top;
        for (size_t i = 0; i < l.size(); i++) { double d = 0; for (auto& q : k) d = std::max(d, dist2({l.x[i], l.y[i], l.z[i], 0}, q)); top.push_back(d); }
        if (top.size() >= 10) std::nth_element(top.begin(), top.begin() + 9, top.end()), worst = top[9];
        double mass = 10 * area / (3.14 * worst) + .1 * double(n) * area / 12.6;
        later.push({mass / double(l.size()), node, c, l.at, 0, 0});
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
    bool spent() const { return lines >= lineBudget || done > maxWork; }
    void grow(u32 me, const Cell& c, List& l, const List* parent, size_t depth) { // cells that contain points
        bool mine = owns(l);
        if (settled(c, l, parent)) { nodes[me] = leaf(l); return; }
        if (bottom(c) || spent()) return;
        if (!mine) { defer(me, c, l); return; }
        List* kid[2] = {&scratch(4 * depth), &scratch(4 * depth + 1)}; List* other[2] = {&scratch(4 * depth + 2), &scratch(4 * depth + 3)};
        int axis = split(c, l, kid, other);
        u32 k0 = fresh(), k1 = fresh(); nodes[me] = {{k0, k1}, u32(axis)};
        for (int s = 0; s < 2; s++) { Cell k = half(c, axis, s); if (reachable(k)) grow(s ? k1 : k0, k, *kid[s], &l, depth + 1); }
    }
    void fill() { // empty space, best first
        List in;
        while (!later.empty() && !spent() && (aimed || later.top().gain >= worth)) {
            Pending w = std::move(const_cast<Pending&>(later.top())); later.pop(); if (bottom(w.cell)) continue; // moving keeps its rank
            in.clear(); for (u32 i : w.at) in.add(p[i], i, 0);
            List* kid[2] = {&scratch(0), &scratch(1)}; List* other[2] = {&scratch(2), &scratch(3)};
            int axis = split(w.cell, in, kid, other), bit = 31 - (axis ? w.cell.db : w.cell.da); auto& o = origins[w.cell.face]; using Skip = std::ptrdiff_t;
            size_t ends[3] = {w.from, size_t(std::partition(o.begin() + Skip(w.from), o.begin() + Skip(w.to), [&](auto& q) { return !(q[size_t(axis)] >> bit & 1); }) - o.begin()), w.to};
            u32 k0 = fresh(), k1 = fresh(); nodes[w.node] = {{k0, k1}, u32(axis)};
            for (int s = 0; s < 2; s++) {
                Cell k = half(w.cell, axis, s); if (!reachable(k) || (aimed && ends[s] == ends[s + 1])) continue;
                if (settled(k, *kid[s], &in)) nodes[s ? k1 : k0] = leaf(*kid[s]); else defer(s ? k1 : k0, k, *kid[s], ends[s], ends[s + 1]);
            }
        }
    }

    // -------------------------------------------------- directory and records
    struct Ref { u32 node; int da, db; bool operator==(const Ref& o) const { return node == o.node; } };
    vector<u32> weight, lineOf; struct Record { Cell cell; u32 at, size, line; }; vector<Record> placed;
    size_t lane[2] = {0, 1}; // next free line of each interleaved half
    u32 reserve(u32 count) {
        if (stride == 1) { u32 at = u32(lane[0]); lane[0] += count; return at; }
        size_t& l = lane[lane[1] < lane[0]]; u32 at = u32(l); l += 2 * size_t(count); return at;
    }
    size_t firstFree() const { return stride == 1 ? lane[0] : std::min(lane[0], lane[1]); }
    // weight: leaves below
    u32 weigh(u32 v) { const Node& k = nodes[v]; return weight[v] = k.kind < LEAF ? weigh(k.kid[0]) + weigh(k.kid[1]) : 1; }
    Ref resolve(Ref r, const Cell& c) const { // descend while the rectangle lies on one side
        for (;;) {
            const Node& k = nodes[r.node];
            if (k.kind == SPLIT_A && r.da < c.da) r.node = k.kid[c.a >> (c.da - ++r.da) & 1];
            else if (k.kind == SPLIT_B && r.db < c.db) r.node = k.kid[c.b >> (c.db - ++r.db) & 1];
            else return r;
        }
    }
    bool inner(const Ref& r) const { return nodes[r.node].kind < LEAF; }
    // Records are numbered as the directory reaches them, so neighbors are close.
    u32 line(const Ref& r, const Cell& c, u32 first = 0) {
        const Node& k = nodes[r.node]; if (k.kind != LEAF) return none;
        if (lineOf[r.node] == none || lineOf[r.node] < first) { // out of reach of a 16-bit offset: store it again
            lineOf[r.node] = reserve(linesFor(k.kid[1]));
            placed.push_back({{c.face, r.da, r.db, c.a >> (c.da - r.da), c.b >> (c.db - r.db)}, k.kid[0], k.kid[1], lineOf[r.node]});
        }
        return lineOf[r.node];
    }
    void emit(Ref at, const Cell& c, size_t slot) {
        vector<u32>& t = ix.dir;
        if (!inner(at)) { u32 v = line(at, c); t[slot] = v == none ? OPEN << 30 : RECORD << 30 | v; return; }
        vector<Ref> level; int ba = 0, bb = 0; size_t below = weight[at.node];
        auto cellAt = [&](size_t i) { return Cell{c.face, c.da + ba, c.db + bb, c.a << ba | u32(i >> bb), c.b << bb | u32(i & ((1u << bb) - 1))}; };
        // Widen along the axis that separates more, to at most `most` slots.
        // True if every slot then lies within one leaf.
        auto widen = [&](size_t most) {
            level.assign(1, at); ba = bb = 0;
            for (;;) {
                size_t fresh[2] = {0, 0}; Ref prev{~0u, 0, 0}; bool any = false;
                for (auto& r : level) { if (!(r == prev) && inner(r)) fresh[nodes[r.node].kind]++, any = true; prev = r; }
                if (!any) return true;
                if (ba == 7) fresh[0] = 0; if (bb == 7) fresh[1] = 0;
                size_t size = level.size() * 2; if ((!fresh[0] && !fresh[1]) || size > most) return false;
                int axis = fresh[1] > fresh[0] || (fresh[1] == fresh[0] && bb < ba);
                vector<Ref> next(size); if (axis) bb++; else ba++;
                for (size_t i = 0; i < size; i++) {
                    size_t from = axis ? i >> 1 : ((i >> bb >> 1) << bb | (i & ((size_t(1) << bb) - 1)));
                    next[i] = resolve(level[from], cellAt(i));
                }
                level.swap(next);
            }
        };
        // Finish here if the cells are even enough, else branch once more toward
        // tables that are. Most queries then follow two or three entries.
        bool last = widen(std::min<size_t>(8192, below > 256 ? below * 3 / 2 : std::max<size_t>(16, below * 4)));
        if (!last) last = widen(std::max<size_t>(4, below / (below > 256 ? 8 : 4)));
        size_t base = (t.size() + 3) / 4, words = last ? 1 + (level.size() + 1) / 2 : level.size();
        if (base + words / 4 > 0xffffff) throw std::length_error("directory too large");
        t.resize(base * 4 + words);
        t[slot] = (last ? LEAVES : INNER) << 30 | u32(ba) << 27 | u32(bb) << 24 | u32(base);
        if (!last) { for (size_t i = 0; i < level.size(); i++) emit(level[i], cellAt(i), base * 4 + i); return; }
        u32 first = u32(firstFree()); t[base * 4] = first; vector<u16> v(level.size());
        for (size_t i = 0; i < v.size(); i++) { u32 l = line(level[i], cellAt(i), first); v[i] = l == none ? openLeaf : u16(l - first); ix.open += l == none; }
        memcpy(&t[base * 4 + 1], v.data(), 2 * v.size());
    }
    void write(const Record& r, u8* out) const {
        const Cell& c = r.cell; const u32* at = &drafts[r.at]; size_t m = r.size; double lo[2], w, s[2];
        if (!frame(c, at, m, lo, w)) throw std::logic_error("frame");
        Head h{lo[0] / w, lo[1] / w, 1 / w}; u64 bits; memcpy(&bits, &h.inverse, 8); bits |= linesFor(m); memcpy(&h.inverse, &bits, 8);
        memcpy(out, &h.s, 8); memcpy(out + lineStep, &h.t, 8); memcpy(out + 2 * lineStep, &h.inverse, 8);
        for (size_t i = 0; i < m; i++) {
            plane(c.face, p[at[i]], s); u8* line = out + i / perLine * lineStep; size_t k = i % perLine;
            for (int a : {0, 1}) { u32 code = u32(std::min(std::nearbyint((s[a] - lo[a]) / w * 0x1p24), 0x1p24 - 1)); memcpy(line + 8 + k / 4 * 24 + size_t(12 * a) + k % 4 * 3, &code, 3); }
            memcpy(line + 80 + 4 * k, &p[at[i]].id, 4);
        }
    }
    void run() {
        findTwins(); stamp.assign(n, 0);
        vector<u8> face(n); for (size_t i = 0; i < n; i++) face[i] = u8(locate(&p[i].x).face);
        u32 root[6]; for (u32& r : root) r = fresh();
        for (u32 f = 0; f < 6; f++) {
            List all, l; for (size_t i = 0; i < n; i++) all.add(p[i], u32(i), face[i] == f);
            Cell c{f, 0, 0, 0, 0}; reduce(c, all, l); all = {};
            if (aimed) defer(root[f], c, l, 0, origins[f].size()); else grow(root[f], c, l, nullptr, 1);
        }
        fill(); later = {}; pool.clear(); stamp = {};
        weight.assign(nodes.size(), 0); lineOf.assign(nodes.size(), none); for (u32 r : root) weigh(r);
        int top = 1; while (top < 9 && (size_t(6) << (2 * top + 2)) * 24 <= ix.cells) top++;
        ix.view.topBits = u64(top); ix.dir.assign(size_t(6) << (2 * top), 0);
        for (u32 f = 0; f < 6; f++) for (u32 i = 0; i < 1u << top; i++) for (u32 j = 0; j < 1u << top; j++) {
            Cell c{f, top, top, i, j}; emit(resolve({root[f], 0, 0}, c), c, ((size_t(f) << top | i) << top) | j);
        }
        ix.dir = vector<u32>(ix.dir); // drop spare capacity
        ix.block.allocate((std::max(lane[0], lane[1]) + 2 * maxLines) * lineBytes); // kernels read whole records
        for (auto& r : placed) write(r, ix.block.data.get() + size_t(r.line) * lineBytes);
        ix.work = double(done) / double(n); ix.view.dir = ix.dir.data(); ix.view.lines = ix.block.get();
    }
};
} // namespace earth
