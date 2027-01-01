#pragma once
// File format and window search. One reader for every kind of geometry.
#include "geom.h"
#include <cstring>
#include <stdexcept>
#include <vector>
namespace geo {
struct Window { i32 lo[3], hi[3]; }; // x, y and the chart's third axis

// Siblings are adjacent and in the same cache line. Bounds are integers that
// enclose everything below. Blocks are in depth-first order: a node's own
// blocks start at first and end where its left child's begin.
struct Node { i32 lo[3]; u32 first; i32 hi[3]; u32 child; };
// Eight references. Boxes are relative to the node's corner, in units of
// 2^shift. owner = kind << 29 | rank. Unused lanes repeat an owner and have
// an impossible box.
struct alignas(128) Block { u16 lo[3][8], hi[3][8]; u32 owner[8]; };
static_assert(sizeof(Node) == 32 && sizeof(Block) == 128);
// The part of a polygon inside the integer cell [lo, hi]: local edges, and
// whether the cell's lower left corner (lo - 1/2) is inside.
struct Patch { i32 lo[2], hi[2]; u32 start, count; };
constexpr u32 Inside = 1u << 31, Split = 1u << 30; // flags in Patch::count
struct Run { u32 start, count; };
struct Cell { i32 lo[3]; u8 log[3], axis; }; // only for the halo experiment

constexpr u32 rankMask = (1u << 29) - 1;
constexpr u32 runBits = 4, maxRun = 1 << runBits;

struct Header {
    char magic[8]; u64 size, objects, root[2], present[2], blockEnd[2];
    u64 at[9], count[9]; i64 halo;
};
enum Section { Ids, Nodes, Blocks, Aux, Patches, Runs, Boxes, Flat, Timed };
constexpr size_t width[9] = {4, sizeof(Node), sizeof(Block), 32, sizeof(Patch), sizeof(Run), sizeof(Window), 8, 12};
constexpr char Magic[8] = {'r', 'e', 'g', 'a', 't', 'l', 's', '1'};

inline int coarse(const Node& n) { // shift that fits the node's extent in 16 bits
    u32 e = 0; for (int i = 0; i < 3; i++) e = std::max(e, u32(n.hi[i] - n.lo[i]));
    int s = 0; while (e >> s > 0xfff0) s++; return s;
}

// Ordered set of ranks: a bitmap with two levels of summaries. Inserting
// deduplicates, and draining visits members in ascending order.
class Ranks {
    std::vector<u64> a, b, c;
public:
    size_t size = 0;
    explicit Ranks(size_t n) : a(n / 64 + 1), b(n / 4096 + 1), c(n / 262144 + 1) {}
    bool has(u32 r) const { return a[r >> 6] >> (r & 63) & 1; }
    void add(u32 r) {
        u64& w = a[r >> 6]; u64 bit = 1ull << (r & 63);
        if (!w) { b[r >> 12] |= 1ull << (r >> 6 & 63); c[r >> 18] |= 1ull << (r >> 12 & 63); }
        size += !(w & bit); w |= bit;
    }
    template <class F> void drain(F f) {
        for (size_t i = 0; i < c.size(); i++) {
            for (u64 x = c[i]; x; x &= x - 1) { size_t j = i * 64 + __builtin_ctzll(x);
                for (u64 y = b[j]; y; y &= y - 1) { size_t k = j * 64 + __builtin_ctzll(y);
                    for (u64 z = a[k]; z; z &= z - 1) f(u32(k * 64 + __builtin_ctzll(z)));
                    a[k] = 0; }
                b[j] = 0; }
            c[i] = 0;
        }
        size = 0;
    }
};

struct Stats { u64 nodes = 0, blocks = 0, asked = 0, bulk = 0, single = 0; };

class Atlas {
    const Header* h; const u8* base;
    template <class T> const T* at(Section s) const { return reinterpret_cast<const T*>(base + h->at[s]); }
    const Node* nodes; const Block* blocks; const u32* aux; const Patch* patches; const Run* runs;
    const Window* boxes; const i32 (*flat)[2]; const i32 (*timed)[3];
    const Cell* cells = nullptr;

    using V = u16 __attribute__((vector_size(16)));
    using W4 = i32 __attribute__((vector_size(16)));
    static V load(const u16* p) { V v; memcpy(&v, p, 16); return v; }
    static V all(u32 x) { u16 k = u16(x); return V{k, k, k, k, k, k, k, k}; }

    bool ring(const Patch& p, const Window& w) const {
        u32 n = p.count & (Split - 1); Run one{p.start, n}; const Run* r = &one; u32 m = 1;
        if (p.count & Split) { r = runs + p.start; m = n; }
        for (u32 i = 0; i < m; i++) for (u32 e = r[i].start; e < r[i].start + r[i].count; e++)
            if (touch2(flat[e], flat[e + 1], w.lo, w.hi)) return true;
        // No local edge meets the window, so one shared point of window and cell decides.
        i32 x = std::max(w.lo[0], p.lo[0]), y = std::max(w.lo[1], p.lo[1]);
        if (x > std::min(w.hi[0], p.hi[0]) || y > std::min(w.hi[1], p.hi[1])) return false;
        bool in = p.count & Inside;
        for (u32 i = 0; i < m; i++) for (u32 e = r[i].start; e < r[i].start + r[i].count; e++) {
            const i32 *a = flat[e], *b = flat[e + 1];
            in ^= flips(2 * a[0], 2 * a[1], 2 * b[0], 2 * b[1], 2 * p.lo[0] - 1, 2 * p.lo[1] - 1, 2 * x, 2 * y);
        }
        return in;
    }
    bool exact(u32 kind, u32 a, const Window& w, bool ground) const {
        if (kind == Solid) {
            const Window& b = boxes[a];
            for (int i = 0; i < 3; i++) if (b.lo[i] > w.hi[i] || b.hi[i] < w.lo[i]) return false;
            return true;
        }
        if (kind == Ring) return ground && ring(patches[a], w);
        u32 s = a >> runBits, e = s + (a & (maxRun - 1)) + 1;
        if (kind == Path) {
            if (ground) for (; s < e; s++) if (touch2(flat[s], flat[s + 1], w.lo, w.hi)) return true;
        } else for (; s < e; s++) if (touch3(timed[s], timed[s + 1], w.lo, w.hi)) return true;
        return false;
    }
    void scan(const Node& n, u32 first, u32 end, const Window& w, bool ground, Ranks& out, Stats* st) const {
        if (first == end) return;
        // The window in the node's frame, and the smallest box it surely contains.
        int s = coarse(n); V lo[3], hi[3], slo[3], shi[3];
        for (int i = 0; i < 3; i++) {
            i32 a = (std::clamp(w.lo[i], n.lo[i], n.hi[i]) - n.lo[i]) >> s, b = (std::clamp(w.hi[i], n.lo[i], n.hi[i]) - n.lo[i]) >> s;
            lo[i] = all(a); hi[i] = all(b);
            u32 c = w.lo[i] <= n.lo[i] ? 0 : a + (s > 0), d = w.hi[i] >= n.hi[i] ? 65535 : s ? b - 1 : b;
            if (d == ~0u) { c = 65535; d = 0; }
            slo[i] = all(c); shi[i] = all(d);
        }
        const V bit = {1, 2, 4, 8, 16, 32, 64, 128};
        if (st) st->blocks += end - first;
        for (u32 k = first; k < end; k++) {
            const Block& b = blocks[k];
            V l0 = load(b.lo[0]), l1 = load(b.lo[1]), l2 = load(b.lo[2]), h0 = load(b.hi[0]), h1 = load(b.hi[1]), h2 = load(b.hi[2]);
            V meet = (V)((l0 <= hi[0]) & (l1 <= hi[1]) & (l2 <= hi[2]) & (h0 >= lo[0]) & (h1 >= lo[1]) & (h2 >= lo[2]));
            u32 m = __builtin_reduce_or(meet & bit);
            if (!m) continue;
            V sure = (V)((l0 >= slo[0]) & (l1 >= slo[1]) & (l2 >= slo[2]) & (h0 <= shi[0]) & (h1 <= shi[1]) & (h2 <= shi[2]));
            u32 y = __builtin_reduce_or(sure & bit);
            for (; m; m &= m - 1) {
                int j = __builtin_ctz(m); u32 o = b.owner[j], r = o & rankMask, kind = o >> 29;
                if ((y >> j & 1) || (kind == Solid && !s)) out.add(r);
                else if (!out.has(r)) { if (st) st->asked++; if (exact(kind, aux[8 * size_t(k) + j], w, ground)) out.add(r); }
            }
        }
    }
    static W4 quad(const i32* p) { W4 v; memcpy(&v, p, 16); return v; }
    bool meets(const Node& n, W4 lo, W4 hi) const {
        W4 bad = (quad(n.lo) > hi) | (quad(n.hi) < lo); bad[3] = 0;
        return !__builtin_reduce_or(bad);
    }
    bool within(const Node& n, W4 lo, W4 hi) const {
        W4 bad = (quad(n.lo) < lo) | (quad(n.hi) > hi); bad[3] = 0;
        return !__builtin_reduce_or(bad);
    }
    bool meetsCell(u32 i, const Window& w) const {
        const Cell& c = cells[i];
        for (int a = 0; a < 3; a++) if (w.hi[a] < c.lo[a] || w.lo[a] >= c.lo[a] + (1 << c.log[a])) return false;
        return true;
    }
    // Generation 2 style: one path to the record compiled for windows that
    // start in this cell. False if the window is too long for the halo.
    bool routed(u32 root, u32 end, const Window& w, bool ground, Ranks& out, Stats* st) const {
        struct Step { u32 node, end; } path[64]; int n = 0; u32 i = root;
        for (;;) {
            path[n++] = {i, end};
            const Node& v = nodes[i]; if (!v.child) break;
            const Cell& c = cells[i]; int a = c.axis;
            bool right = w.lo[a] >= c.lo[a] + (1 << (c.log[a] - 1));
            if (!right) end = nodes[v.child + 1].first;
            i = v.child + right;
        }
        const Cell& c = cells[i];
        for (int a = 0; a < 3; a++)
            if (w.lo[a] < c.lo[a] || w.hi[a] > c.lo[a] + (1 << c.log[a]) - 1 + ((i64(1) << c.log[a]) * h->halo >> 8)) return false;
        W4 lo{w.lo[0], w.lo[1], w.lo[2], 0}, hi{w.hi[0], w.hi[1], w.hi[2], 0};
        for (int k = 0; k < n; k++) {
            const Node& v = nodes[path[k].node]; if (!meets(v, lo, hi)) break;
            scan(v, v.first, v.child ? nodes[v.child].first : path[k].end, w, ground, out, st);
        }
        if (st) st->nodes += n, st->single++;
        return true;
    }
    void chart(int c, const Window& w, bool ground, Ranks& out, Stats* st) const {
        if (!h->present[c]) return;
        struct Item { u32 node, end; } stack[128]; int top = 0;
        Item it{u32(h->root[c]), u32(h->blockEnd[c])};
        if (cells && routed(it.node, it.end, w, ground, out, st)) return;
        W4 lo{w.lo[0], w.lo[1], w.lo[2], 0}, hi{w.hi[0], w.hi[1], w.hi[2], 0};
        if (!meets(nodes[it.node], lo, hi)) return;
        for (;;) {
            const Node& n = nodes[it.node]; if (st) st->nodes++;
            if (within(n, lo, hi)) { // everything below is a hit, no tests needed
                if (st) st->bulk += it.end - n.first;
                for (u32 k = n.first; k < it.end; k++) for (u32 o : blocks[k].owner) out.add(o & rankMask);
            } else {
                u32 l = n.child; scan(n, n.first, l ? nodes[l].first : it.end, w, ground, out, st);
                if (l) {
                    bool a = meets(nodes[l], lo, hi) && (!cells || meetsCell(l, w));
                    bool b = meets(nodes[l + 1], lo, hi) && (!cells || meetsCell(l + 1, w));
                    u32 mid = nodes[l + 1].first;
                    if (a && b) { stack[top++] = {l + 1, it.end}; it = {l, mid}; continue; }
                    if (a) { it = {l, mid}; continue; }
                    if (b) { it = {l + 1, it.end}; continue; }
                }
            }
            if (!top) return;
            it = stack[--top];
        }
    }
public:
    const u32* ids; size_t objects;
    Atlas(const void* data, size_t size) : h(static_cast<const Header*>(data)), base(static_cast<const u8*>(data)) {
        auto bad = [] { throw std::runtime_error("not a region atlas, or truncated"); };
        if (size < sizeof(Header) || memcmp(h->magic, Magic, 8) || h->size != size) bad();
        for (int i = 0; i < 9; i++) if (h->at[i] % 128 || h->at[i] > size || h->count[i] > (size - h->at[i]) / width[i]) bad();
        for (int c = 0; c < 2; c++) if (h->present[c] && (h->root[c] >= h->count[Nodes] || h->blockEnd[c] > h->count[Blocks])) bad();
        ids = at<u32>(Ids); objects = h->objects; nodes = at<Node>(Nodes); blocks = at<Block>(Blocks); aux = at<u32>(Aux);
        patches = at<Patch>(Patches); runs = at<Run>(Runs); boxes = at<Window>(Boxes);
        flat = at<i32[2]>(Flat); timed = at<i32[3]>(Timed);
        if (h->halo) cells = reinterpret_cast<const Cell*>(base + ((h->at[Nodes] + h->count[Nodes] * sizeof(Node) + 127) & ~u64(127)));
    }
    // q: xlo ylo zlo tlo xhi yhi zhi thi, as given by the user.
    void query(const i64 q[8], Ranks& out, Stats* st = nullptr) const {
        i32 lo[4], hi[4];
        for (int i = 0; i < 4; i++) { // nothing lies beyond the domain, so overshoot is harmless
            lo[i] = q[i] <= -Reach ? -1 : i32(std::min<i64>(q[i], Reach + 1)) + Bias;
            hi[i] = q[i + 4] >= Reach ? 1 << Bits : i32(std::max<i64>(q[i + 4], -Reach - 1)) + Bias;
        }
        bool ground = lo[2] <= Bias && hi[2] >= Bias; // the window meets z = 0
        chart(0, {{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}}, ground, out, st);
        if (ground) chart(1, {{lo[0], lo[1], lo[3]}, {hi[0], hi[1], hi[3]}}, true, out, st);
    }
};
} // namespace geo
