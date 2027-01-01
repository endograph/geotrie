#pragma once
// Cut every object into the cells of one address tree, then freeze the cells.
#include "atlas.h"
#include <cmath>
namespace geo {

// Vertices are stored with Bias added. First..first+count index flat or timed.
struct Object { u32 id; char kind; u64 first = 0, count = 0; i32 lo[3] = {}, hi[3] = {}; }; // lo/hi: P, V only
struct Input {
    std::vector<Object> objects;             // ascending id
    std::vector<std::array<i32, 2>> flat;    // polygons repeat their first vertex
    std::vector<std::array<i32, 3>> timed;
};
struct Options { int cap = 12; double credit = 8; double halo = 0; };

class Builder {
    // What one object leaves inside one cell. lo/hi are integers enclosing it.
    // Path, Track: count vertices steps from start. Ring: a slice of Work::edges.
    struct Piece { i32 lo[3], hi[3]; u32 rank; u8 kind; bool inside; u32 start, count; };
    struct Work { std::vector<Piece> pieces; std::vector<u32> edges; };
    struct Box { i32 lo[3]; u8 log[3]; }; // a cell: lo .. lo + 2^log - 1, walls half a unit outside
    const Input& in; Options opt;

    std::vector<Node> nodes; std::vector<Block> blocks; std::vector<u32> aux; std::vector<Cell> cells;
    std::vector<Patch> patches; std::vector<Run> runs; std::vector<Window> boxes;
    u64 root[2] = {}, present[2] = {}, blockEnd[2] = {};

    i32 top(const Box& c, int a) const { // last integer covered, including the halo
        return std::min<i64>((i64(1) << Bits) - 1, c.lo[a] + (i64(1) << c.log[a]) - 1 + i64(std::ldexp(opt.halo, c.log[a])));
    }
    // Clip segments s..s+n-1 to the walls of c. Shrinks the run to the
    // steps that touch, and sets outward integer bounds.
    template <int D, class P> bool clip(const P* v, const i32 cl[3], const i32 ch[3], Piece& p) const {
        i32 lo[3], hi[3]; i64 wl[3], wh[3];
        for (int a = 0; a < 3; a++) { lo[a] = INT32_MAX; hi[a] = INT32_MIN; wl[a] = 2 * i64(cl[a]) - 1; wh[a] = 2 * i64(ch[a]) + 1; }
        u32 first = 0, last = 0; bool any = false;
        for (u32 s = p.start; s < p.start + p.count; s++) {
            if (!edge<D>(v[s].data(), v[s + 1].data(), wl, wh, lo, hi)) continue;
            if (!any) first = s; last = s; any = true;
        }
        if (!any) return false;
        p.start = first; p.count = last - first + 1;
        for (int a = 0; a < D; a++) p.lo[a] = lo[a], p.hi[a] = hi[a];
        return true;
    }
    template <int D> static bool edge(const i32* p, const i32* q, const i64* wl, const i64* wh, i32* lo, i32* hi) {
        i64 a[D], b[D];
        for (int i = 0; i < D; i++) a[i] = 2 * i64(p[i]), b[i] = 2 * i64(q[i]);
        if constexpr (D == 3) { if (!touch3(a, b, wl, wh)) return false; } else if (!touch2(a, b, wl, wh)) return false;
        // Contact is certain. Bounds may use doubles because they round outward.
        double s = 0, e = 1;
        for (int i = 0; i < D; i++) if (a[i] != b[i]) {
            double d = b[i] - a[i], u = (wl[i] - a[i]) / d, w = (wh[i] - a[i]) / d;
            s = std::max(s, std::min(u, w)); e = std::min(e, std::max(u, w));
        }
        if (s > e) std::swap(s, e); // a single contact point, after rounding
        for (int i = 0; i < D; i++) {
            double x = (a[i] + s * (b[i] - a[i])) / 2, y = (a[i] + e * (b[i] - a[i])) / 2;
            i32 l = std::max<i32>(std::floor(std::min(x, y) - 1e-6), std::min(p[i], q[i]));
            i32 h = std::min<i32>(std::ceil(std::max(x, y) + 1e-6), std::max(p[i], q[i]));
            lo[i] = std::min(lo[i], l); hi[i] = std::max(hi[i], h);
        }
        return true;
    }
    static bool hop(const std::array<i32, 2>* v, const u32* e, u32 n, i64 X, i64 Y, i64 X2, i64 Y2) {
        bool f = false;
        for (u32 i = 0; i < n; i++) { auto *a = &v[e[i]], *b = a + 1;
            f ^= flips(2 * (*a)[0], 2 * (*a)[1], 2 * (*b)[0], 2 * (*b)[1], X, Y, X2, Y2); }
        return f;
    }
    // The part of p inside cell c, where p belongs to the enclosing cell at `from`.
    bool cut(const Piece& p, const Work& w, const Box& from, const Box& c, Work& out) const {
        i32 ch[3]; for (int a = 0; a < 3; a++) ch[a] = top(c, a);
        // One unit of margin: bounds are rounded outward, walls lie half a unit out.
        for (int a = 0; a < 3; a++) if (p.lo[a] > ch[a] + 1 || p.hi[a] < c.lo[a] - 1) return false;
        Piece q = p;
        if (p.kind == Solid) {
            for (int a = 0; a < 3; a++) { q.lo[a] = std::max(p.lo[a], c.lo[a]); q.hi[a] = std::min(p.hi[a], ch[a]); if (q.lo[a] > q.hi[a]) return false; }
        } else if (p.kind != Ring) {
            if (p.kind == Path && (c.lo[2] > Bias || ch[2] < Bias)) return false;
            if (!(p.kind == Path ? clip<2>(in.flat.data(), c.lo, ch, q) : clip<3>(in.timed.data(), c.lo, ch, q))) return false;
        } else {
            if (c.lo[2] > Bias || ch[2] < Bias) return false;
            const u32* e = &w.edges[p.start];
            i64 X = 2 * i64(c.lo[0]) - 1, Y = 2 * i64(c.lo[1]) - 1, X2 = 2 * i64(ch[0]) + 1, Y2 = 2 * i64(ch[1]) + 1;
            bool in00 = p.inside ^ hop(in.flat.data(), e, p.count, 2 * i64(from.lo[0]) - 1, 2 * i64(from.lo[1]) - 1, X, Y);
            q.inside = in00; q.start = out.edges.size();
            i32 lo[2] = {INT32_MAX, INT32_MAX}, hi[2] = {INT32_MIN, INT32_MIN}; i64 wl[2] = {X, Y}, wh[2] = {X2, Y2};
            for (u32 i = 0; i < p.count; i++)
                if (edge<2>(in.flat[e[i]].data(), in.flat[e[i] + 1].data(), wl, wh, lo, hi)) out.edges.push_back(e[i]);
            q.count = out.edges.size() - q.start;
            if (!q.count) {
                if (!in00) return false;
                q.kind = Solid; // the cell is filled, so it behaves like a box
                for (int a = 0; a < 2; a++) q.lo[a] = c.lo[a], q.hi[a] = ch[a];
            } else {
                // The filled part extends to a wall only if an edge or a filled corner does.
                const u32* l = &out.edges[q.start];
                auto corner = [&](i64 x, i64 y, bool inside) {
                    if (!inside) return;
                    i32 cx = x == X ? c.lo[0] - 1 : ch[0] + 1, cy = y == Y ? c.lo[1] - 1 : ch[1] + 1;
                    lo[0] = std::min(lo[0], cx); hi[0] = std::max(hi[0], cx); lo[1] = std::min(lo[1], cy); hi[1] = std::max(hi[1], cy);
                };
                corner(X, Y, in00);
                corner(X2, Y, in00 ^ hop(in.flat.data(), l, q.count, X, Y, X2, Y));
                corner(X, Y2, in00 ^ hop(in.flat.data(), l, q.count, X, Y, X, Y2));
                corner(X2, Y2, in00 ^ hop(in.flat.data(), l, q.count, X, Y, X2, Y2));
                for (int a = 0; a < 2; a++) q.lo[a] = lo[a], q.hi[a] = hi[a];
            }
        }
        out.pieces.push_back(q);
        return true;
    }
    static u32 weight(const Piece& p) { return p.kind == Ring ? (p.count + 7) / 8 : 1; }
    static u64 weight(const Work& w) { u64 s = 0; for (auto& p : w.pieces) s += weight(p); return s; }

    u32 payload(const Piece& p, const Work& w, const Box& c, bool coarseFrame) {
        if (p.kind == Solid) {
            if (!coarseFrame) return 0;
            boxes.push_back({{p.lo[0], p.lo[1], p.lo[2]}, {p.hi[0], p.hi[1], p.hi[2]}});
            return boxes.size() - 1;
        }
        if (p.kind != Ring) {
            if (p.start >> (32 - runBits)) throw std::length_error("too many vertices");
            return p.start << runBits | (p.count - 1);
        }
        Patch h{{c.lo[0], c.lo[1]}, {top(c, 0), top(c, 1)}, 0, 0};
        const u32* e = &w.edges[p.start]; u32 first = runs.size();
        for (u32 i = 0; i < p.count; i++) {
            if (i && e[i] == e[i - 1] + 1) runs.back().count++; else runs.push_back({e[i], 1});
        }
        if (runs.size() == first + 1) { h.start = runs.back().start; h.count = runs.back().count; runs.pop_back(); }
        else { h.start = first; h.count = Split | u32(runs.size() - first); }
        if (p.inside) h.count |= Inside;
        patches.push_back(h);
        return patches.size() - 1;
    }
    // Write w's pieces as the blocks of node `me`, whose bounds are final.
    void store(u32 me, const Work& w, const Box& c) {
        if (w.pieces.empty()) return;
        const Node n = nodes[me]; int s = coarse(n);
        for (size_t i = 0; i < w.pieces.size(); i += 8) {
            Block b; u32 x[8] = {};
            for (size_t j = 0; j < 8; j++) {
                bool real = i + j < w.pieces.size(); const Piece& p = w.pieces[real ? i + j : i];
                for (int a = 0; a < 3; a++) {
                    b.lo[a][j] = real ? (p.lo[a] - n.lo[a]) >> s : 65535;
                    b.hi[a][j] = real ? (p.hi[a] - n.lo[a]) >> s : 0;
                }
                b.owner[j] = u32(p.kind) << 29 | p.rank;
                if (real) x[j] = payload(p, w, c, s > 0);
            }
            blocks.push_back(b); aux.insert(aux.end(), x, x + 8);
        }
    }
    static void extend(Node& n, const i32* lo, const i32* hi) {
        for (int a = 0; a < 3; a++) n.lo[a] = std::min(n.lo[a], lo[a]), n.hi[a] = std::max(n.hi[a], hi[a]);
    }
    // `allow` is the number of references this subtree may hold. Each split
    // hands it down in proportion, so the total never exceeds the root's.
    void grow(u32 me, Box c, Work w, double allow) {
        Work own; Work half[2]; int axis = -1;
        for (;;) {
            // Anything filling the whole cell stays here: it would fill both halves too.
            size_t keep = 0;
            for (auto& p : w.pieces) {
                bool full = p.kind == Solid;
                for (int a = 0; full && a < 3; a++) full = p.lo[a] <= c.lo[a] && p.hi[a] >= top(c, a);
                if (!full && p.kind == Solid && p.lo[2] == Bias && p.hi[2] == Bias) // flat: z = 0 is one test for all
                    full = p.lo[0] <= c.lo[0] && p.hi[0] >= top(c, 0) && p.lo[1] <= c.lo[1] && p.hi[1] >= top(c, 1);
                if (full) own.pieces.push_back(p); else w.pieces[keep++] = p;
            }
            w.pieces.resize(keep);
            u64 m = weight(w); axis = -1;
            if (m <= u64(opt.cap)) break;
            double best = 1e300; int longest = 0;
            for (int a = 0; a < 2; a++) longest = std::max<int>(longest, c.log[a]);
            for (int a = 0; a < 3; a++) {
                if (!c.log[a]) continue;
                i32 mid = c.lo[a] + (1 << (c.log[a] - 1)), reach = mid - 1 + i32(std::ldexp(opt.halo, c.log[a] - 1));
                double l = 0, r = 0;
                for (auto& p : w.pieces) { u32 k = weight(p); l += p.lo[a] <= reach ? k : 0; r += p.hi[a] >= mid ? k : 0; }
                // Lists shrink if queries resemble data. Prefer squarish cells.
                double cost = (l * l + r * r) * (a < 2 ? 1 + .15 * (longest - c.log[a]) : 1.05);
                if (cost < best) best = cost, axis = a;
            }
            if (axis < 0) break;
            for (int s = 0; s < 2; s++) {
                Box k = c; k.log[axis]--; if (s) k.lo[axis] += 1 << k.log[axis];
                half[s] = {}; for (auto& p : w.pieces) cut(p, w, c, k, half[s]);
            }
            u64 l = weight(half[0]), r = weight(half[1]);
            if (l && r) { if (l + r + own.pieces.size() > allow) axis = -1; break; }
            if (opt.halo > 0) break; // a half's halo is shorter than its parent's, so each level needs its node
            c.log[axis]--; if (!l) c.lo[axis] += 1 << c.log[axis]; // one half is empty: skip a level
            w = std::move(half[l ? 0 : 1]);
        }
        Node n{{INT32_MAX, INT32_MAX, INT32_MAX}, u32(blocks.size()), {INT32_MIN, INT32_MIN, INT32_MIN}, 0};
        if (axis < 0) { // leaf. Boxes first: they rarely need the payload
            std::stable_partition(w.pieces.begin(), w.pieces.end(), [](auto& p) { return p.kind == Solid; });
            own.pieces.insert(own.pieces.end(), w.pieces.begin(), w.pieces.end()); own.edges = std::move(w.edges);
        }
        for (auto& p : w.pieces) extend(n, p.lo, p.hi);
        for (auto& p : own.pieces) extend(n, p.lo, p.hi);
        if (axis >= 0) n.child = nodes.size();
        nodes[me] = n;
        cells[me] = {{c.lo[0], c.lo[1], c.lo[2]}, {c.log[0], c.log[1], c.log[2]}, u8(std::max(axis, 0))};
        store(me, own, c);
        if (axis < 0) return;
        nodes.resize(n.child + 2); cells.resize(n.child + 2);
        double l = weight(half[0]), r = weight(half[1]); allow -= own.pieces.size();
        w = {}; own = {};
        for (int s = 0; s < 2; s++) {
            Box k = c; k.log[axis]--; if (s) k.lo[axis] += 1 << k.log[axis];
            grow(n.child + s, k, std::move(half[s]), allow * (s ? r : l) / (l + r));
        }
    }
    Work prepare(int chart) const {
        Work w;
        for (u32 r = 0; r < in.objects.size(); r++) {
            const Object& o = in.objects[r];
            if ((o.kind == 'T') != (chart == 1)) continue;
            Piece p{{}, {}, r, Solid, false, 0, 0};
            if (o.kind == 'P' || o.kind == 'V') {
                for (int a = 0; a < 3; a++) p.lo[a] = o.lo[a], p.hi[a] = o.hi[a];
                w.pieces.push_back(p); continue;
            }
            // Runs share their end vertices. A lone vertex was stored twice.
            u32 steps = o.count - 1, chunk = o.kind == 'G' ? steps : 8;
            p.kind = o.kind == 'G' ? Ring : o.kind == 'L' ? Path : Track;
            for (u32 s = 0; s < steps; s += chunk) {
                p.start = o.first + s; p.count = std::min(chunk, steps - s);
                p.lo[2] = p.hi[2] = Bias;
                for (int a = 0; a < (chart ? 3 : 2); a++) {
                    p.lo[a] = INT32_MAX; p.hi[a] = INT32_MIN;
                    for (u32 i = p.start; i <= p.start + p.count; i++) {
                        i32 x = chart ? in.timed[i][a] : in.flat[i][a];
                        p.lo[a] = std::min(p.lo[a], x); p.hi[a] = std::max(p.hi[a], x);
                    }
                }
                if (p.kind == Ring) { u32 e = p.start; p.start = w.edges.size(); for (u32 i = 0; i < steps; i++) w.edges.push_back(e + i); }
                w.pieces.push_back(p);
            }
        }
        return w;
    }
public:
    Builder(const Input& input, Options o) : in(input), opt(o) {}
    // Returns the file's bytes.
    std::vector<u8> run() {
        for (int c = 0; c < 2; c++) {
            Work w = prepare(c); if (w.pieces.empty()) continue;
            root[c] = nodes.size() + (nodes.size() & 1); present[c] = 1;
            nodes.resize(root[c] + 1); cells.resize(root[c] + 1);
            double allow = opt.credit * weight(w) + 64;
            grow(root[c], {{0, 0, 0}, {Bits, Bits, Bits}}, std::move(w), allow);
            blockEnd[c] = blocks.size();
            nodes.resize(nodes.size() + (nodes.size() & 1)); cells.resize(nodes.size());
        }
        std::vector<u32> ids; for (auto& o : in.objects) ids.push_back(o.id);
        Header h{}; memcpy(h.magic, Magic, 8); h.objects = ids.size(); h.halo = i64(opt.halo * 256);
        for (int c = 0; c < 2; c++) h.root[c] = root[c], h.present[c] = present[c], h.blockEnd[c] = blockEnd[c];
        std::vector<u8> out(sizeof h);
        auto align = [&] { out.resize((out.size() + 127) & ~size_t(127)); };
        auto put = [&](Section s, const auto& v) {
            align(); h.at[s] = out.size(); h.count[s] = v.size();
            if (s == Aux) h.count[s] /= 8;
            const u8* p = reinterpret_cast<const u8*>(v.data()); out.insert(out.end(), p, p + v.size() * sizeof(v[0]));
            if (s == Nodes && h.halo) { align(); p = reinterpret_cast<const u8*>(cells.data()); out.insert(out.end(), p, p + cells.size() * sizeof(Cell)); }
        };
        put(Ids, ids); put(Nodes, nodes); put(Blocks, blocks); put(Aux, aux); put(Patches, patches); put(Runs, runs); put(Boxes, boxes);
        put(Flat, in.flat); put(Timed, in.timed);
        align(); h.size = out.size(); memcpy(out.data(), &h, sizeof h);
        return out;
    }
};
} // namespace geo
