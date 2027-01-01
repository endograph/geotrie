#pragma once
#include <chrono>
#include "build.h"
#include "tree.h"
// Every token names a set of points, and the empty token names all of them. A set
// is stored by size: a list of rows, a box tree of its own, or a bitmap over the
// tree of everything. Everything, and heavy terms while bytes last, also get an
// atlas that answers most queries with a single memory access.
namespace near4 {
using g4::Query; using g4::Tags; using g4::Token;

G4_INLINE u64 mix(u64 a, u64 b) { unsigned __int128 m = (unsigned __int128)a * b; return u64(m) ^ u64(m >> 64); }
// Bytes of a token of at most 16, without reading outside it. Distinct tokens of
// one length give distinct pairs.
struct Text { u64 a, b; };
G4_INLINE Text text16(const char* s, size_t n) {
    u64 a = 0, b = 0;
    if (n >= 8) { memcpy(&a, s, 8); memcpy(&b, s + n - 8, 8); }
    else if (n >= 4) { u32 x, y; memcpy(&x, s, 4); memcpy(&y, s + n - 4, 4); a = x | u64(y) << 32; }
    else if (n) a = u8(s[0]) | u32(u8(s[n / 2])) << 8 | u32(u8(s[n - 1])) << 16;
    return {a, b};
}
G4_INLINE u64 hashToken(const char* s, size_t n, Text& t) {
    u64 h = n * 0x9E3779B97F4A7C15ull;
    for (; n > 16; s += 8, n -= 8) { u64 v; memcpy(&v, s, 8); h = mix(h ^ v, 0xD6E8FEB86659FD93ull); }
    t = text16(s, n); // all of a short token
    h = mix(h ^ t.a ^ 0xA0761D6478BD642Full, t.b ^ 0xE7037ED1A0B428DBull) * 0x9E3779B97F4A7C15ull;
#ifdef WEAK_HASH // tests: make distinct tokens collide
    h &= 7ull << 61;
#endif
    return h;
}

struct Set { // sits just before the root node of its tree
    Text text; u32 length, witness; // a caller row and word with this token
    u32 count; u32 atlas;           // atlas number, or none
    u64 mask, leaves;               // byte offset of a bitmap (then no tree), and of the leaves
    u64 nodes;                      // byte offset, or 0 if the root is a leaf
    u64 pad;
};
static_assert(sizeof(Set) == 64);

struct Engine {
    Atlas all; const Point* points; const Tags* tags; size_t n; // all: null if there is no atlas of everything
    Rows rows;
    Tree everything; Block treeBlock;
    vector<u64> slots;      // high half hash, low half: 2 bits of kind, 30 of reference
    vector<u32> few;        // for small sets: count, then 3 * row + word of each posting
    Block sets;
    vector<Atlas> atlases; vector<std::unique_ptr<Chart>> charts; // the first is for everything, if present
    double seconds = 0, atlasSeconds = 0; size_t terms = 0;
    enum : u32 { SET = 0, ONE = 1, FEW = 2 };
    static constexpr u32 fewest = 12; // largest set kept as a list of rows

    size_t bytes() const {
        size_t b = sizeof *this + rows.slot.capacity() * 4 + treeBlock.size + slots.capacity() * 8 + few.capacity() * 4 + sets.size + atlases.capacity() * sizeof(Atlas) + charts.capacity() * sizeof(charts[0]);
        for (auto& c : charts) b += c->bytes();
        return b;
    }
    Tree treeOf(const Set& s) const {
        if (s.mask) { Tree t = everything; t.mask = reinterpret_cast<const u16*>(sets.get() + s.mask); return t; }
        return {s.nodes ? reinterpret_cast<const Node*>(sets.get() + s.nodes) : nullptr, reinterpret_cast<const Leaf*>(sets.get() + s.leaves), nullptr, s.count};
    }
    size_t slotOf(u64 h) const { return size_t((unsigned __int128)h * slots.size() >> 64); }
    G4_INLINE size_t within(const Atlas& a, u32 line, const Place& w, const Tree& t, const Point& q, double r2, u32 out[10]) const {
        if (__builtin_expect(line == none, 0)) return t.search(q, r2, rows, out);
        double r = std::min(r2, 1e30);
        int got = a.fast(line, w, float(r), out);
        return __builtin_expect(got < 0, 0) ? a.careful(line, w, q, r, rows, out) : size_t(got);
    }
    size_t list(const u32* word, u32 count, const Point& q, double r2, u32 out[10]) const {
        for (u32 i = 0; i < count; i++) __builtin_prefetch(points + word[i] / 3);
        Top top;
        for (u32 i = 0; i < count; i++) { const Point& p = points[word[i] / 3]; double d = dist2(p, q); if (d <= r2) top.add({d, p.id}); }
        for (int i = 0; i < top.n; i++) out[i] = top.h[i].id;
        return size_t(top.n);
    }
    Token word(u32 w) const { return tags[w / 3].words[w % 3]; }
    size_t search(const Query& q, u32 out[10]) const {
        if (__builtin_expect(!(q.radius2 >= 0), 0)) return 0;
        if (__builtin_expect(all.dir == nullptr, 0)) return q.term.empty() ? everything.search(q.center, q.radius2, rows, out) : tagged(q, locate(q.center), out);
        Place w = locate(q.center);
        if (q.term.empty()) return within(all, all.find(w), w, everything, q.center, q.radius2, out);
        return tagged(q, w, out);
    }
    size_t tagged(const Query& q, const Place& w, u32 out[10]) const {
        Text t; u64 h = hashToken(q.term.data(), q.term.size(), t);
        for (size_t s = slotOf(h);;) {
            u64 v = slots[s]; u32 ref = u32(v); if (ref == none) return 0;
            if (v >> 32 == (h >> 8 & 0xffffffff)) { // the slot number uses the top bits
                u32 at = ref & lowbits;
                if (ref >> 30 == SET) {
                    const Set& x = *reinterpret_cast<const Set*>(sets.get() + size_t(at) * 64);
                    for (size_t i = 64; i < 448; i += 128) __builtin_prefetch(reinterpret_cast<const u8*>(&x) + i);
                    if (x.length == q.term.size() && x.text.a == t.a && x.text.b == t.b &&
                        (x.length <= 16 || word(x.witness) == q.term))
                        return x.atlas != none ? within(atlases[x.atlas], atlases[x.atlas].find(w), w, treeOf(x), q.center, q.radius2, out) : treeOf(x).search(q.center, q.radius2, rows, out);
                } else {
                    const u32* words = ref >> 30 == ONE ? &at : &few[at + 1];
                    if (word(*words) == q.term) return list(words, ref >> 30 == ONE ? 1 : few[at], q.center, q.radius2, out);
                }
            }
            if (++s == slots.size()) s = 0;
        }
    }

    // ---------------------------------------------------------- construction
    Engine(const Point* p, const Tags* t, size_t count) : points(p), tags(t), n(count) {
        auto start = std::chrono::steady_clock::now();
        if (n > lowbits / 3) throw std::length_error("too many points");
        const Tuning tune = tuning;
        rows.build(p, n);
        // The tree of everything. Remember where each row landed for the bitmaps.
        TreeBuilder b; vector<u32> order, slotOfRow(n);
        for (size_t i = 0; i < n; i++) b.p.push_back({{p[i].x, p[i].y, p[i].z}, u32(i), p[i].id});
        b.build(); order.swap(b.order);
        for (size_t i = 0; i < order.size(); i++) if (order[i] != ~0u) slotOfRow[order[i]] = u32(i);
        size_t nodeBytes = b.nodes.size() * sizeof(Node), leafBytes = b.nodes.empty() ? b.stripBytes() : b.leaves.size() * sizeof(Leaf);
        treeBlock.allocate(nodeBytes + leafBytes);
        if (nodeBytes) memcpy(treeBlock.data.get(), b.nodes.data(), nodeBytes);
        if (b.nodes.empty()) b.store(treeBlock.data.get()); else memcpy(treeBlock.data.get() + nodeBytes, b.leaves.data(), leafBytes);
        everything = {nodeBytes ? reinterpret_cast<const Node*>(treeBlock.get()) : nullptr, reinterpret_cast<const Leaf*>(treeBlock.get() + nodeBytes), nullptr, u32(n)};
        size_t leafCount = b.leaves.size(); b.leaves = {}; b.nodes = {};
        vector<std::pair<u32, size_t>> heavy; // postings, set offset / 64
        index(b, slotOfRow, leafCount, tune, heavy);
        b = TreeBuilder{}; slotOfRow = {};
        // Atlases get what the exact structures leave of the byte target.
        auto mark = std::chrono::steady_clock::now();
        if (tune.atlas && n >= AtlasBuilder::smallest) {
            size_t target = size_t(tune.bytesPerPoint) * n; auto spare = [&] { size_t used = bytes() + 65536; return used < target ? target - used : 0; };
            atlases.reserve(1 + heavy.size()); charts.reserve(1 + heavy.size());
            auto chart = [&](vector<Point> set, size_t budget) { charts.push_back(std::make_unique<Chart>()); AtlasBuilder(*charts.back(), std::move(set), budget).run(); atlases.push_back(charts.back()->view); };
            vector<Point> all; all.reserve(n); for (u32 r : order) if (r != ~0u) all.push_back(p[r]);
            // Heavy terms need what points cost everything; leave empty space the rest.
            size_t room = spare() * 24 / 25, planned = 0; // the directory takes the remainder
            vector<size_t> chosen; std::sort(heavy.rbegin(), heavy.rend());
            constexpr size_t perPoint = 60; // a typical cost, sphere
            if (tune.termAtlas) for (size_t i = 0; i < heavy.size(); i++) if (size_t want = heavy[i].first * perPoint, left = room - std::min(room, n * perPoint + planned); left >= want * 4 / 5) planned += std::min(want, left), chosen.push_back(i); // somewhat less only leaves more cells open
            chart(std::move(all), room - planned); this->all = atlases[0];
            for (size_t i : chosen) {
                Set& s = *reinterpret_cast<Set*>(sets.data.get() + heavy[i].second * 64);
                const u16* m = reinterpret_cast<const u16*>(sets.get() + s.mask); vector<Point> set; set.reserve(s.count);
                for (size_t k = 0; k < order.size(); k++) if (m[k / 16] >> (k % 16) & 1) set.push_back(p[order[k]]);
                size_t left = spare() * 24 / 25, want = s.count * perPoint; if (left < want / 2) continue;
                s.atlas = u32(atlases.size()); chart(std::move(set), std::min(left, want * 5 / 4));
            }
        }
        auto end = std::chrono::steady_clock::now();
        atlasSeconds = std::chrono::duration<double>(end - mark).count(); seconds = std::chrono::duration<double>(end - start).count();
    }
    void index(TreeBuilder& b, const vector<u32>& slotOfRow, size_t leafCount, const Tuning& tune, vector<std::pair<u32, size_t>>& heavy) {
        struct Posting { u64 h; u32 word; }; // word: 3 * row + position
        vector<Posting> all; all.reserve(3 * n); Text t;
        for (size_t i = 0; i < n; i++) for (u32 j = 0; j < 3; j++) {
            Token w = tags[i].words[j]; bool again = false; for (u32 k = 0; k < j; k++) again |= tags[i].words[k] == w;
            if (!again && !w.empty()) all.push_back({hashToken(w.data(), w.size(), t), u32(3 * i + j)});
        }
        std::sort(all.begin(), all.end(), [](auto& s, auto& u) { return s.h < u.h || (s.h == u.h && s.word < u.word); });
        // Runs of one hash are one token, unless the hash collides.
        vector<Range> runs;
        for (size_t i = 0; i < all.size();) {
            size_t j = i; while (j < all.size() && all[j].h == all[i].h) j++;
            while (i < j) { Token w = word(all[i].word); auto mid = std::stable_partition(all.begin() + long(i), all.begin() + long(j), [&](auto& x) { return word(x.word) == w; }); size_t k = size_t(mid - all.begin()); runs.push_back({i, k}); i = k; }
        }
        terms = runs.size(); slots.assign(runs.size() + runs.size() / 3 + 1, none); few.reserve(0);
        size_t fewWords = 0; for (auto& r : runs) if (size_t c = r.hi - r.lo; c > 1 && c <= fewest) fewWords += c + 1;
        few.reserve(fewWords); vector<u8> out; // vectors double; the final block is exact
        auto grow = [&](size_t bytes, size_t align) { size_t at = (out.size() + align - 1) / align * align; out.resize(at + bytes); return at; };
        grow(64, 64); // offset zero means absent
        for (auto& r : runs) {
            size_t c = r.hi - r.lo; u32 ref, first = all[r.lo].word; u64 h = all[r.lo].h;
            if (c == 1) ref = ONE << 30 | first;
            else if (c <= fewest) { ref = FEW << 30 | u32(few.size()); few.push_back(u32(c)); for (size_t i = r.lo; i < r.hi; i++) few.push_back(all[i].word); }
            else {
                Token w = word(first); Set s{}; hashToken(w.data(), w.size(), s.text); s.length = u32(w.size()); s.witness = first; s.count = u32(c); s.atlas = none;
                size_t at;
                if (tune.masks && c * 8 >= n) {
                    at = grow(64, 64); s.mask = grow(2 * leafCount, 64); u16* m = reinterpret_cast<u16*>(&out[s.mask]);
                    for (size_t i = r.lo; i < r.hi; i++) { u32 k = slotOfRow[all[i].word / 3]; m[k / 16] |= u16(1u << (k % 16)); }
                    if (c >= AtlasBuilder::smallest) heavy.push_back({u32(c), at / 64});
                } else {
                    b.p.clear(); for (size_t i = r.lo; i < r.hi; i++) { const Point& p = points[all[i].word / 3]; b.p.push_back({{p.x, p.y, p.z}, all[i].word / 3, p.id}); }
                    b.build();
                    if (b.nodes.empty()) { at = grow(64, 64); s.leaves = grow(b.stripBytes(), 16); b.store(&out[s.leaves]); }
                    else { // the set ends a line and its root fills the next
                        at = grow(64, 64); if (at % 128 == 0) at = grow(64, 64);
                        s.nodes = grow(b.nodes.size() * sizeof(Node), 128); s.leaves = grow(b.leaves.size() * sizeof(Leaf), 16);
                        memcpy(&out[s.nodes], b.nodes.data(), b.nodes.size() * sizeof(Node)); memcpy(&out[s.leaves], b.leaves.data(), b.leaves.size() * sizeof(Leaf));
                    }
                }
                if (at / 64 > lowbits) throw std::length_error("term index too large");
                memcpy(&out[at], &s, sizeof s); ref = SET << 30 | u32(at / 64);
            }
            size_t s = slotOf(h); while (u32(slots[s]) != none) if (++s == slots.size()) s = 0;
            slots[s] = (h >> 8 & 0xffffffff) << 32 | ref;
        }
        sets.allocate(out.size() + 128); memcpy(sets.data.get(), out.data(), out.size());
    }
    using Range = TreeBuilder::Range;
    void report(FILE* f) const {
        auto per = [&](size_t b) { return double(b) / double(n); };
        fprintf(f, "n=%zu terms=%zu build=%.2fs (atlases %.2fs) B/pt %.1f = tree %.1f ids %.1f slots %.1f few %.1f sets %.1f", n, terms, seconds, atlasSeconds, per(bytes()), per(treeBlock.size), per(rows.slot.capacity() * 4), per(slots.capacity() * 8), per(few.capacity() * 4), per(sets.size));
        for (auto& a : charts) fprintf(f, " | atlas %.1f records %.1f dir %.2f cells=%zu open=%zu list=%.1f work=%.0f", per(a->bytes()), per(a->block.size), per(a->dir.capacity() * 4), a->cells, a->open, double(a->listed) / double(a->cells), a->work);
        fputc('\n', f);
    }
};
} // namespace near4
