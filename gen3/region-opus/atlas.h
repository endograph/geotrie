#pragma once
// File format and window search. One reader for every kind of geometry.
#include "geom.h"
#include <cstring>
#include <stdexcept>
#include <vector>
namespace geo {
struct Window { i32 lo[3], hi[3]; }; // x, y and the chart's third axis

// A node owns blocks first .. first+own-1. Its whole subtree is first .. end-1,
// because blocks are written in depth-first order.
struct Node { i32 lo[3]; u32 first, end, own : 24, shift : 8; };
// Eight references, to geometry or to child nodes. Boxes are relative to the
// node's corner, in units of 2^shift. owner = kind << 29 | rank or node. Unused
// lanes repeat an owner and have an impossible box.
struct alignas(128) Block { u16 lo[3][8], hi[3][8]; u32 owner[8]; };
static_assert(sizeof(Node) == 24 && sizeof(Block) == 128);
// The part of a polygon inside the integer cell [lo, hi]: local edges, and
// whether the cell's lower left corner (lo - 1/2) is inside.
struct Patch { i32 lo[2], hi[2]; u32 start, count; };
constexpr u32 Inside = 1u << 31, Split = 1u << 30; // flags in Patch::count
struct Run { u32 start, count; };

constexpr u32 rankMask = (1u << 29) - 1;
constexpr int stackSize = 2048; // at most 64 levels of 16 children
constexpr u32 runBits = 4, maxRun = 1 << runBits;

struct Header {
    char magic[8]; u64 size, objects;
    struct { u32 node, present; Window bounds; } root[2];
    u64 at[9], count[9];
};
enum Section { Ids, Nodes, Blocks, Aux, Patches, Runs, Boxes, Flat, Timed };
constexpr size_t width[9] = {4, sizeof(Node), sizeof(Block), 32, sizeof(Patch), sizeof(Run), sizeof(Window), 8, 12};
constexpr char Magic[8] = {'r', 'e', 'g', 'a', 't', 'l', 's', '2'};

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

struct Stats { u64 nodes = 0, blocks = 0, asked = 0, bulk = 0; };

class Atlas {
    const Header* h; const u8* base;
    template <class T> const T* at(Section s) const { return reinterpret_cast<const T*>(base + h->at[s]); }
    const Node* nodes; const Block* blocks; const u32* aux; const Patch* patches; const Run* runs;
    const Window* boxes; const i32 (*flat)[2]; const i32 (*timed)[3];

    using V = u16 __attribute__((vector_size(16)));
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
    void bulk(const Node& n, Ranks& out, Stats* st) const { // everything below is a hit
        if (st) st->bulk += n.end - n.first;
        for (u32 k = n.first; k < n.end; k++) for (u32 o : blocks[k].owner) if (o >> 29 != Child) out.add(o & rankMask);
    }
    void chart(int c, const Window& w, bool ground, Ranks& out, Stats* st) const {
        const auto& root = h->root[c]; if (!root.present) return;
        bool meet = true, sure = true;
        for (int i = 0; i < 3; i++) {
            meet &= root.bounds.lo[i] <= w.hi[i] && root.bounds.hi[i] >= w.lo[i];
            sure &= root.bounds.lo[i] >= w.lo[i] && root.bounds.hi[i] <= w.hi[i];
        }
        if (!meet) return;
        if (sure) return bulk(nodes[root.node], out, st);
        const V bit = {1, 2, 4, 8, 16, 32, 64, 128};
        u32 stack[stackSize]; int top = 0; stack[top++] = root.node;
        while (top) {
            const Node& n = nodes[stack[--top]]; const int s = n.shift;
            // The window in this node's frame, and the part of the frame it surely covers.
            // A coarse parent frame can admit a window that stops just short of us.
            if (w.hi[0] < n.lo[0] || w.hi[1] < n.lo[1] || w.hi[2] < n.lo[2]) continue;
            V lo[3], hi[3], slo[3], shi[3];
            for (int i = 0; i < 3; i++) {
                i32 a = std::max(w.lo[i] - n.lo[i], 0) >> s, b = (w.hi[i] - n.lo[i]) >> s;
                lo[i] = all(std::min(a, 65535)); hi[i] = all(std::min(b, 65534));
                slo[i] = all(w.lo[i] <= n.lo[i] ? 0 : std::min(a + (s > 0), 65535));
                shi[i] = all(std::clamp(b - (s > 0), 0, 65534));
                if (s && !b) slo[i] = all(65535); // covers less than one unit
            }
            if (st) st->nodes++, st->blocks += n.own;
            for (u32 k = n.first; k < n.first + n.own; k++) {
                const Block& b = blocks[k];
                V l0 = load(b.lo[0]), l1 = load(b.lo[1]), l2 = load(b.lo[2]), h0 = load(b.hi[0]), h1 = load(b.hi[1]), h2 = load(b.hi[2]);
                u32 m = __builtin_reduce_or((V)((l0 <= hi[0]) & (l1 <= hi[1]) & (l2 <= hi[2]) & (h0 >= lo[0]) & (h1 >= lo[1]) & (h2 >= lo[2])) & bit);
                if (!m) continue;
                u32 y = __builtin_reduce_or((V)((l0 >= slo[0]) & (l1 >= slo[1]) & (l2 >= slo[2]) & (h0 <= shi[0]) & (h1 <= shi[1]) & (h2 <= shi[2])) & bit);
                for (; m; m &= m - 1) {
                    int j = __builtin_ctz(m); u32 o = b.owner[j], r = o & rankMask, kind = o >> 29; bool all = y >> j & 1;
                    if (kind == Child) {
                        if (all) bulk(nodes[r], out, st);
                        else { __builtin_prefetch(nodes + r); stack[top++] = r; }
                    } else if (all || (kind == Solid && !s)) out.add(r);
                    else if (!out.has(r)) { if (st) st->asked++; if (exact(kind, aux[8 * size_t(k) + j], w, ground)) out.add(r); }
                }
            }
        }
    }
public:
    const u32* ids; size_t objects;
    Atlas(const void* data, size_t size) : h(static_cast<const Header*>(data)), base(static_cast<const u8*>(data)) {
        auto bad = [] { throw std::runtime_error("not a region atlas, or truncated"); };
        if (size < sizeof(Header) || memcmp(h->magic, Magic, 8) || h->size != size) bad();
        for (int i = 0; i < 9; i++) if (h->at[i] % 128 || h->at[i] > size || h->count[i] > (size - h->at[i]) / width[i]) bad();
        for (int c = 0; c < 2; c++) if (h->root[c].present && h->root[c].node >= h->count[Nodes]) bad();
        ids = at<u32>(Ids); objects = h->objects; nodes = at<Node>(Nodes); blocks = at<Block>(Blocks); aux = at<u32>(Aux);
        patches = at<Patch>(Patches); runs = at<Run>(Runs); boxes = at<Window>(Boxes);
        flat = at<i32[2]>(Flat); timed = at<i32[3]>(Timed);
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
