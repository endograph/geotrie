// Phase-aware adaptive quad order. See README.md for the design.
#include "api.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>
#pragma STDC FP_CONTRACT OFF

namespace curve {
namespace opus {
using U = uint64_t;

// ---- Immutable lookup tables -------------------------------------------
// A quad order is axis | swap halves<<1 | flip first half<<2 | flip second<<3.
// Both halves are cut along the other axis, so every odd prefix is a 2:1 domino.
struct Orders { uint8_t pos[16][4], quad[16][4]; };
constexpr Orders make_orders() {
    Orders t{};
    for (unsigned o = 0; o < 16; ++o)
        for (unsigned q = 0; q < 4; ++q) {
            unsigned major = o & 1 ? q & 1 : q >> 1, minor = o & 1 ? q >> 1 : q & 1;
            unsigned half = major ^ (o >> 1 & 1);
            unsigned p = half << 1 | (minor ^ (o >> (2 + half) & 1));
            t.pos[o][q] = uint8_t(p);
            t.quad[o][p] = uint8_t(q);
        }
    return t;
}
// Hilbert tail. State = swap | flip x<<1 | flip y<<2, four levels per lookup.
// enc: [state][x nibble][y nibble] -> key byte | next<<8.
// dec: [state][key byte] -> x nibble<<4 | y nibble | next<<8.
struct Tail { uint16_t enc[8][256], dec[8][256]; };
constexpr Tail make_tail() {
    Tail t{};
    for (unsigned s0 = 0; s0 < 8; ++s0)
        for (unsigned in = 0; in < 256; ++in) {
            unsigned s = s0, key = 0;
            for (int i = 3; i >= 0; --i) {
                unsigned x = (in >> (4 + i) & 1) ^ (s >> 1 & 1), y = (in >> i & 1) ^ (s >> 2 & 1);
                unsigned a = s & 1 ? y : x, b = s & 1 ? x : y;
                key = key << 2 | ((3 * a) ^ b);
                if (!b) { if (a) s ^= 6; s ^= 1; }
            }
            t.enc[s0][in] = uint16_t(key | s << 8);
            t.dec[s0][key] = uint16_t(in | s << 8);
        }
    return t;
}
constexpr Orders orders = make_orders();
constexpr Tail tail = make_tail();

// ---- Model ---------------------------------------------------------------
// Node: leaf -> 0x80000000 | Hilbert state; branch -> order<<27 | first child.
// Children are stored in key order. A 64x64 directory skips the top levels.
constexpr uint32_t leaf_bit = 0x80000000u, base_mask = (1u << 27) - 1;
constexpr unsigned top_levels = 6;
struct Jump { uint32_t node; uint16_t key; uint16_t level; };
} // namespace opus
struct Model {
    std::vector<uint32_t> nodes;
    std::vector<opus::Jump> jump;
};
namespace opus {

// ---- Compiler ------------------------------------------------------------
struct Options {
    unsigned beam = 16;       // arrangements kept per square and page phase, at most 16
    unsigned wide = 32;       // arrangements kept per half square
    unsigned jumps = 2;       // best candidates also joined without touching corners, at least 1
    unsigned diagonal = 1;    // also keep squares that end opposite where they start
    unsigned reach = 1;       // price unfinished pages out to their exit corner
    unsigned leaf = 32;       // stop splitting at this many points
    unsigned run_cost = 2;    // price of starting a run, in pages
    unsigned extra = 2;       // synthetic windows per training window
    double prior = 0.25;      // share of the analytic estimate in page prices
    size_t max_nodes = 200000;
};
constexpr unsigned page = 64;
constexpr float inf = std::numeric_limits<float>::infinity();

struct Rect { // lower corner and negated upper corner: union is a plain minimum
    float v[4] = {inf, inf, inf, inf};
    bool operator==(const Rect&) const = default;
};
inline Rect join(const Rect& a, const Rect& b) {
    Rect r;
    for (int i = 0; i < 4; ++i) r.v[i] = a.v[i] < b.v[i] ? a.v[i] : b.v[i];
    return r;
}
inline Rect dot(XY p) { return {{float(p.x), float(p.y), -float(p.x), -float(p.y)}}; }

struct Disks {
    std::vector<float> x, y, r2;
    int64_t covering = 0; // disks that contain the whole square
    // Analytic demand: four radius classes at the local density of points.
    float radius[4] = {}, demand[4] = {}, local[4] = {}; // local = demand * density
    int32_t scale = 1;    // multiplier of sampled touches against the analytic part
    void add(float a, float b, float c) { x.push_back(a); y.push_back(b); r2.push_back(c); }
    size_t size() const { return x.size(); }
};
inline bool touches(const Rect& b, float x, float y, float r2) {
    float dx = std::max(std::max(b.v[0] - x, x + b.v[2]), 0.f);
    float dy = std::max(std::max(b.v[1] - y, y + b.v[3]), 0.f);
    return dx * dx + dy * dy <= r2;
}
// Price of page b: pages touched, plus run_cost for every run start.
// A page continues a run when its neighbour a or c is touched as well.
inline int64_t price(const Disks& q, unsigned run_cost, const Rect& b, const Rect& a = {}, const Rect& c = {}) {
    if (b.v[0] == inf) return 0;
    int32_t sum = 0, full = int32_t(1 + run_cost), join = int32_t(run_cost);
    const float *x = q.x.data(), *y = q.y.data(), *r2 = q.r2.data();
    for (size_t i = 0, n = q.size(); i < n; ++i) {
        int32_t in = -int32_t(touches(b, x[i], y[i], r2[i]));
        int32_t ia = -int32_t(touches(a, x[i], y[i], r2[i])), ic = -int32_t(touches(c, x[i], y[i], r2[i]));
        sum += in & (full - (ia & join) - (ic & join));
    }
    int64_t sampled = sum + q.covering * (full - (a.v[0] != inf ? join : 0) - (c.v[0] != inf ? join : 0));
    // Expected touches when disk centres are uniform around the page: the area
    // within reach of b, and the part of it also within reach of a or c.
    float area = 0;
    for (int k = 0; k < 4; ++k) {
        float d = 2 * q.radius[k];
        auto overlap = [&](const Rect& p) {
            float w = d - std::max(b.v[2], p.v[2]) - std::max(b.v[0], p.v[0]);
            float h = d - std::max(b.v[3], p.v[3]) - std::max(b.v[1], p.v[1]);
            return std::max(w, 0.f) * std::max(h, 0.f);
        };
        float own = (d - b.v[2] - b.v[0]) * (d - b.v[3] - b.v[1]);
        area += q.local[k] * (float(full) * own - float(join) * (overlap(a) + overlap(c)));
    }
    return sampled * q.scale + int64_t(area);
}

// An ordered stretch of records starting at a known offset within a page.
// open: no page boundary inside, everything is in lead.
// closed: lead | complete pages (second ... last) | trail.
constexpr uint8_t any = 255; // no points, so no ends
struct Part {
    int64_t cost = 0;           // finished pages
    int64_t head = 0, foot = 0; // estimates for the unfinished first and last page
    int64_t rank = 0;           // cost + head + foot
    Rect lead, second, last, trail;
    bool closed = false, inner = false;
    // Ends in the parent's 3x3 corner lattice (x*3+y), and the quadrants they lie in.
    // A finished square reports its own corners: 0, 2, 6 or 8.
    uint8_t in = any, out = any, in_quad = 0, out_quad = 0;
    uint32_t trace = 0;
};
struct Table { std::vector<Part> at[page]; };

struct Compiler {
    Options opt;
    std::vector<XY> p;       // Morton sorted
    std::vector<U> z;
    std::vector<XY> scratch;
    struct Cell { uint32_t first, count; int32_t child = -1; uint32_t stride = 0; size_t trace = 0; U phases = 0; };
    std::vector<Cell> cells;
    std::vector<uint32_t> traces; // [cell][requested phase][candidate] back pointers

    static U spread(U x) {
        x = (x | x << 16) & 0x0000ffff0000ffffULL;
        x = (x | x << 8) & 0x00ff00ff00ff00ffULL;
        x = (x | x << 4) & 0x0f0f0f0f0f0f0f0fULL;
        x = (x | x << 2) & 0x3333333333333333ULL;
        return (x | x << 1) & 0x5555555555555555ULL;
    }
    static U hilbert(XY a, unsigned level, unsigned s) {
        if (level == 32) return 0;
        uint32_t x = a.x << level, y = a.y << level;
        U k = 0;
        for (int i = 28; i >= 0; i -= 4) {
            unsigned e = tail.enc[s][(x >> i & 15) << 4 | (y >> i & 15)];
            k = k << 8 | (e & 255);
            s = e >> 8;
        }
        return k;
    }

    // Converts lattice ends to coordinates.
    struct Frame { float x, y, half; };
    Rect reach(const Rect& b, uint8_t at, const Frame& f) const {
        if (!opt.reach || at == any) return b;
        float x = f.x + float(at / 3) * f.half, y = f.y + float(at % 3) * f.half;
        return join(b, Rect{{x, y, -x, -y}});
    }
    // Unfinished pages are priced as if they extend to the corner where the curve
    // leaves. A page that starts at phase 0 has nothing before it to reach for.
    void rate_head(const Disks& q, Part& a, const Frame& f, bool fresh) const {
        Rect b = fresh ? a.lead : reach(a.lead, a.in, f);
        a.head = a.closed ? price(q, opt.run_cost, b, a.inner ? a.second : a.trail)
                          : price(q, opt.run_cost, reach(b, a.out, f));
    }
    void rate_foot(const Disks& q, Part& a, const Frame& f) const {
        a.foot = a.closed && !(a.trail == Rect{})
            ? price(q, opt.run_cost, reach(a.trail, a.out, f), a.inner ? a.last : Rect{}) : 0;
    }
    // Joins two stretches. New ends are rated only when the join changed them.
    Part merge(const Disks& q, const Part& a, const Part& b, const Frame& f, bool fresh) const {
        Part r;
        bool new_head = true, new_foot = true;
        if (!a.closed) {
            r = b;
            r.cost = a.cost + b.cost;
            r.lead = join(a.lead, b.lead);
            new_foot = b.closed && !b.inner;
        } else if (!b.closed) {
            r = a;
            r.cost = a.cost + b.cost;
            r.trail = join(a.trail, b.lead);
            new_head = !a.inner;
        } else {
            Rect j = join(a.trail, b.lead);
            r.closed = r.inner = true;
            r.lead = a.lead;
            r.trail = b.trail;
            r.second = a.inner ? a.second : j;
            r.last = b.inner ? b.last : j;
            r.cost = a.cost + b.cost + price(q, opt.run_cost, j, a.inner ? a.last : Rect{}, b.inner ? b.second : Rect{});
            r.head = a.head;
            r.foot = b.foot;
            new_head = !a.inner;
            new_foot = !b.inner;
        }
        bool first = a.in != any, last = b.in != any;
        r.in = first ? a.in : b.in;
        r.in_quad = first ? a.in_quad : b.in_quad;
        r.out = last ? b.out : a.out;
        r.out_quad = last ? b.out_quad : a.out_quad;
        if (new_head) rate_head(q, r, f, fresh);
        if (new_foot) rate_foot(q, r, f);
        r.rank = r.cost + r.head + r.foot;
        return r;
    }
    // Keep the cheapest candidate for each pair of ends, sorted by estimated cost.
    static void keep(std::vector<Part>& list, const Part& a, size_t limit) {
        size_t i = 0;
        while (i < list.size() && !(list[i].in == a.in && list[i].out == a.out &&
                                    list[i].in_quad == a.in_quad && list[i].out_quad == a.out_quad)) ++i;
        if (i < list.size()) {
            if (a.rank >= list[i].rank) return;
            list[i] = a;
        } else if (list.size() < limit) {
            list.push_back(a);
        } else {
            if (a.rank >= list.back().rank) return;
            list[--i] = a;
        }
        for (; i && list[i].rank < list[i - 1].rank; --i) std::swap(list[i], list[i - 1]);
    }
    // Without a page boundary inside, all phases past 0 share one table.
    struct Twins {
        unsigned count, seen = 0;
        bool copy(Table& t, unsigned s) {
            if (!s || s + count >= page) return false;
            if (seen) { t.at[s] = t.at[seen]; return true; }
            seen = s;
            return false;
        }
    };
    static uint8_t corner(uint8_t quad, uint8_t at) {
        return at == any ? any : uint8_t((quad >> 1) * 6 + (quad & 1) * 2);
    }
    bool joins(const Part& a, const Part& b, size_t i, size_t j) const {
        return a.out == any || b.in == any || a.out == b.in || (i < opt.jumps && j < opt.jumps);
    }

    void split(size_t max_leaf) {
        cells.clear();
        cells.push_back({0, uint32_t(p.size())});
        std::vector<unsigned> level{0};
        for (size_t i = 0; i < cells.size(); ++i) {
            Cell c = cells[i];
            if (c.count <= max_leaf || level[i] == 32) continue;
            cells[i].child = int32_t(cells.size());
            unsigned shift = 62 - 2 * level[i];
            uint32_t at = c.first, end = c.first + c.count;
            for (U k = 0; k < 4; ++k) {
                uint32_t next = k == 3 ? end : uint32_t(std::partition_point(z.begin() + at, z.begin() + end,
                    [&](U v) { return (v >> shift & 3) <= k; }) - z.begin());
                cells.push_back({at, next - at});
                level.push_back(level[i] + 1);
                at = next;
            }
            if (cells.size() > opt.max_nodes) return;
        }
    }

    Part scan(const Disks& q, const XY* a, size_t n, unsigned phase) const {
        Part r;
        Rect b, before;
        unsigned pages = 0;
        for (size_t i = 0; i < n; ++i) {
            b = join(b, dot(a[i]));
            if (++phase == page) {
                phase = 0;
                if (!pages) { r.closed = true; r.lead = b; }
                else {
                    r.cost += price(q, opt.run_cost, b, pages > 1 ? before : Rect{});
                    if (pages == 1) r.second = b;
                    r.inner = true;
                    r.last = b;
                }
                before = b;
                b = {};
                ++pages;
            }
        }
        (r.closed ? r.trail : r.lead) = b;
        return r;
    }

    // Fill every requested phase with the best arrangements of one square.
    void solve(uint32_t id, unsigned level, uint32_t x, uint32_t y, U phases, const Disks& above, Table& out) {
        arrange(id, level, x, y, phases, above, out);
        cells[id].phases = phases;
        cells[id].trace = traces.size();
        size_t stride = 0;
        for (auto& list : out.at) stride = std::max(stride, list.size());
        cells[id].stride = uint32_t(stride);
        for (unsigned s = 0; s < page; ++s) if (phases >> s & 1)
            for (size_t i = 0; i < stride; ++i)
                traces.push_back(i < out.at[s].size() ? out.at[s][i].trace : 0);
    }
    void arrange(uint32_t id, unsigned level, uint32_t x, uint32_t y, U phases, const Disks& above, Table& out) {
        Cell c = cells[id];
        for (auto& v : out.at) v.clear();
        if (!c.count) {
            for (unsigned s = 0; s < page; ++s) if (phases >> s & 1) out.at[s].push_back({});
            return;
        }
        // Drop disks that miss the square. Those covering it touch every page in it.
        float side = std::ldexp(1.f, int(32 - level)), fx = float(x), fy = float(y);
        Rect r{{fx, fy, -(fx + side), -(fy + side)}};
        Disks q;
        q.covering = above.covering;
        q.scale = above.scale;
        std::copy_n(above.radius, 4, q.radius);
        std::copy_n(above.demand, 4, q.demand);
        // The cap keeps tight clumps from claiming more than the total demand.
        for (int k = 0; k < 4; ++k) {
            float d = 2 * q.radius[k];
            q.local[k] = q.demand[k] * std::min(float(c.count) / (side * side), float(p.size()) / (d * d));
        }
        for (size_t i = 0; i < above.size(); ++i) {
            if (!touches(r, above.x[i], above.y[i], above.r2[i])) continue;
            float dx = std::max(above.x[i] - fx, fx + side - above.x[i]);
            float dy = std::max(above.y[i] - fy, fy + side - above.y[i]);
            if (dx * dx + dy * dy <= above.r2[i]) { ++q.covering; continue; }
            q.add(above.x[i], above.y[i], above.r2[i]);
        }
        Frame frame{fx, fy, side / 2};
        // Square tables use lattice corners 0, 2, 6, 8 for their own ends.
        if (c.child < 0) {
            auto first = p.begin() + c.first;
            for (unsigned o = 0; o < (level < 32 ? 8u : 1u); ++o) {
                std::vector<std::pair<U, XY>> v;
                for (size_t i = 0; i < c.count; ++i) v.push_back({hilbert(first[i], level, o), first[i]});
                std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; });
                scratch.clear();
                for (auto& a : v) scratch.push_back(a.second);
                unsigned ex = (o >> 1 & 1) ^ (o & 1 ? 0 : 1), ey = (o >> 2 & 1) ^ (o & 1);
                for (unsigned s = 0; s < page; ++s) if (phases >> s & 1) {
                    Part a = scan(q, scratch.data(), c.count, s);
                    a.trace = o;
                    a.in = uint8_t((o >> 1 & 1) * 6 + (o >> 2 & 1) * 2);
                    a.out = uint8_t(ex * 6 + ey * 2);
                    rate_head(q, a, frame, s == 0);
                    rate_foot(q, a, frame);
                    a.rank = a.cost + a.head + a.foot;
                    keep(out.at[s], a, opt.beam);
                }
            }
            return;
        }
        constexpr unsigned mask = page - 1;
        uint32_t n[4];
        for (int i = 0; i < 4; ++i) n[i] = cells[c.child + i].count;
        auto add = [&](U m, unsigned by) { by &= mask; return by ? m << by | m >> (64 - by) : m; };
        auto kids = std::make_unique<Table[]>(4);
        for (unsigned i = 0; i < 4; ++i) {
            unsigned sx = i ^ 1, sy = i ^ 2, far = i ^ 3; // neighbours in y, x, both
            U want = phases | add(phases, n[sx]) | add(phases, n[sy]) | add(phases, n[sy] + n[far]) |
                     add(phases, n[sx] + n[far]) | add(phases, n[0] + n[1] + n[2] + n[3] - n[i]);
            uint32_t half = level < 31 ? 1u << (31 - level) : 1u;
            solve(uint32_t(c.child) + i, level + 1, x + (i >> 1) * half, y + (i & 1) * half, want, q, kids[i]);
            // Shift ends from child corners to this square's 3x3 lattice.
            for (auto& list : kids[i].at) for (Part& a : list) if (a.in != any) {
                a.in = uint8_t((a.in / 6 + (i >> 1)) * 3 + (a.in % 3 / 2 + (i & 1)));
                a.out = uint8_t((a.out / 6 + (i >> 1)) * 3 + (a.out % 3 / 2 + (i & 1)));
                a.in_quad = a.out_quad = uint8_t(i);
            }
        }
        U work = 0;
        unsigned twin = 0;
        for (unsigned s = 0; s < page; ++s) if (phases >> s & 1) {
            if (s && s + c.count < page) { if (twin) continue; twin = s; }
            work |= U(1) << s;
        }
        for (unsigned axis = 0; axis < 2; ++axis) {
            Table half[2];
            uint32_t total[2];
            U both[2];
            auto cell = [&](unsigned h, unsigned k) { return axis ? k << 1 | h : h << 1 | k; };
            for (unsigned h = 0; h < 2; ++h) total[h] = n[cell(h, 0)] + n[cell(h, 1)];
            for (unsigned h = 0; h < 2; ++h) {
                both[h] = phases | add(phases, total[h ^ 1]);
                Twins twins{total[h]};
                for (unsigned s = 0; s < page; ++s) if (both[h] >> s & 1 && !twins.copy(half[h], s))
                    for (unsigned flip = 0; flip < 2; ++flip) {
                        auto& A = kids[cell(h, flip)].at[s];
                        auto& B = kids[cell(h, flip ^ 1)].at[(s + n[cell(h, flip)]) & mask];
                        for (uint32_t i = 0; i < A.size(); ++i) for (uint32_t j = 0; j < B.size(); ++j) {
                            if (!joins(A[i], B[j], i, j)) continue;
                            Part m = merge(q, A[i], B[j], frame, s == 0);
                            m.trace = flip | i << 1 | j << 5;
                            keep(half[h].at[s], m, opt.wide);
                        }
                    }
            }
            for (unsigned s = 0; s < page; ++s) if (work >> s & 1)
                for (unsigned flip = 0; flip < 2; ++flip) {
                    // The square's own ends are its outer corners, so price them there.
                    auto A = half[flip].at[s], B = half[flip ^ 1].at[(s + total[flip]) & mask];
                    for (Part& a : A) { a.in = corner(a.in_quad, a.in); rate_head(q, a, frame, s == 0); }
                    for (Part& b : B) { b.out = corner(b.out_quad, b.out); rate_foot(q, b, frame); }
                    for (size_t i = 0; i < A.size(); ++i) for (size_t j = 0; j < B.size(); ++j) {
                        const Part &a = A[i], &b = B[j];
                        if (!joins(a, b, i, j)) continue;
                        Part m = merge(q, a, b, frame, s == 0);
                        // An empty half leaves one end unconverted.
                        uint8_t in = corner(m.in_quad, m.in), out_at = corner(m.out_quad, m.out);
                        if (in != m.in || out_at != m.out) {
                            m.in = in;
                            m.out = out_at;
                            rate_head(q, m, frame, s == 0);
                            rate_foot(q, m, frame);
                            m.rank = m.cost + m.head + m.foot;
                        }
                        if (!opt.diagonal && m.in + m.out == 8 && n[0] && n[1] && n[2] && n[3]) continue;
                        m.in_quad = m.out_quad = 0;
                        m.trace = axis | flip << 1 | (a.trace & 1) << 2 | (b.trace & 1) << 3 |
                                  (a.trace >> 1) << 4 | (b.trace >> 1) << 12;
                        keep(out.at[s], m, opt.beam);
                    }
                }
        }
        for (unsigned s = 0; s < page; ++s) if ((phases & ~work) >> s & 1) out.at[s] = out.at[twin];
    }

    // ---- Training disks --------------------------------------------------
    Disks disks(const Window* t, size_t count) const {
        struct Raw { float x, y, r; };
        std::vector<Raw> raw;
        U state = 0x9e3779b97f4a7c15ULL;
        auto next = [&] { // splitmix64
            U v = state += 0x9e3779b97f4a7c15ULL;
            v = (v ^ v >> 30) * 0xbf58476d1ce4e5b9ULL;
            v = (v ^ v >> 27) * 0x94d049bb133111ebULL;
            return v ^ v >> 31;
        };
        constexpr size_t cap = 4096;
        size_t used = std::min(count, cap);
        for (size_t i = 0; i < used; ++i) {
            Window w = t[count > cap ? U(i) * count / cap : i];
            raw.push_back({float(w.center.x), float(w.center.y), float(w.radius)});
        }
        // Without training, assume disks a few pages wide at typical points.
        if (!used) for (size_t i = 0; i < 2048; ++i) {
            XY c = p[next() % p.size()];
            float r = 4294967296.f * std::sqrt(float(page) / float(p.size())) * (.1f + float(next() % 1024) / 1024.f);
            raw.push_back({float(c.x), float(c.y), r});
        }
        used = raw.size();
        for (unsigned e = 0; e < opt.extra; ++e) for (size_t i = 0; i < used; ++i) {
            XY c = p[next() % p.size()];
            raw.push_back({float(c.x), float(c.y), raw[i].r * (e & 1 ? 2.f : 1.f)});
        }
        Disks q;
        for (auto& d : raw) q.add(d.x, d.y, d.r * d.r);
        if (opt.prior > 0) {
            // Blend in units of 1/64 so integer costs keep fine distinctions.
            q.scale = std::max(0, int32_t(std::lround(64 * (1 - opt.prior))));
            std::vector<float> radii;
            for (auto& d : raw) radii.push_back(d.r);
            std::sort(radii.begin(), radii.end());
            for (size_t k = 0; k < 4; ++k) {
                size_t from = radii.size() * k / 4, to = radii.size() * (k + 1) / 4;
                double sum = 0;
                for (size_t i = from; i < to; ++i) sum += radii[i];
                q.radius[k] = float(sum / double(std::max<size_t>(to - from, 1)));
                q.demand[k] = float(64 * opt.prior * double(to - from) / double(p.size()));
            }
        }
        return q;
    }

    // ---- Emission --------------------------------------------------------
    struct Leaf { uint32_t node, x, y; unsigned level; bool free; };
    std::vector<Leaf> leaves;
    int64_t predicted = 0; // objective of the chosen order, for tests
    void emit(Model& m, uint32_t node, uint32_t id, unsigned level, uint32_t x, uint32_t y, unsigned phase, unsigned pick) {
        const Cell c = cells[id];
        uint32_t t = 0;
        if (c.count) {
            size_t row = size_t(__builtin_popcountll(c.phases & ((U(1) << phase) - 1)));
            t = traces[c.trace + row * c.stride + pick];
        }
        if (c.child < 0) {
            m.nodes[node] = leaf_bit | t;
            leaves.push_back({node, x, y, level, c.count < 2});
            return;
        }
        unsigned o = t & 15;
        uint32_t base = uint32_t(m.nodes.size());
        m.nodes[node] = o << 27 | base;
        m.nodes.resize(base + 4);
        uint32_t half = 1u << (31 - level);
        for (unsigned i = 0; i < 4; ++i) {
            unsigned quad = orders.quad[o][i];
            uint32_t child = uint32_t(c.child) + quad;
            emit(m, base + i, child, level + 1, x + (quad >> 1) * half, y + (quad & 1) * half,
                 phase, t >> (4 + 4 * i) & 15);
            phase = (phase + cells[child].count) & (page - 1);
        }
    }
    // Squares with fewer than two points have no preferred orientation yet.
    // Choose the chain of orientations with the shortest total jump distance.
    void connect(Model& m) const {
        std::vector<std::array<uint8_t, 8>> from(leaves.size());
        std::array<double, 8> cost{};
        auto corner = [](const Leaf& l, unsigned s, bool exit) {
            unsigned a = s >> 1 & 1, b = s >> 2 & 1;
            if (exit) (s & 1 ? b : a) ^= 1;
            double side = l.level ? double(1u << (32 - l.level)) - 1 : 4294967295.;
            return std::array<double, 2>{l.x + a * side, l.y + b * side};
        };
        for (size_t i = 0; i < leaves.size(); ++i) {
            std::array<double, 8> now;
            unsigned fixed = m.nodes[leaves[i].node] & 7;
            for (unsigned s = 0; s < 8; ++s) {
                now[s] = 1e300;
                if (!leaves[i].free && s != fixed) continue;
                auto in = corner(leaves[i], s, false);
                for (unsigned r = 0; r < 8; ++r) {
                    double d = 0;
                    if (i) {
                        auto out = corner(leaves[i - 1], r, true);
                        d = std::abs(out[0] - in[0]) + std::abs(out[1] - in[1]);
                    }
                    if (cost[r] + d < now[s]) { now[s] = cost[r] + d; from[i][s] = uint8_t(r); }
                }
            }
            cost = now;
        }
        unsigned s = unsigned(std::min_element(cost.begin(), cost.end()) - cost.begin());
        for (size_t i = leaves.size(); i--; s = from[i][s]) m.nodes[leaves[i].node] = leaf_bit | s;
    }

    Model* run(const XY* points, size_t count, const Window* t, size_t windows) {
        auto m = std::make_unique<Model>();
        m->nodes.assign(1, leaf_bit);
        if (count) {
            std::vector<std::pair<U, XY>> v;
            v.reserve(count);
            for (size_t i = 0; i < count; ++i) v.push_back({spread(points[i].x) * 2 + spread(points[i].y), points[i]});
            std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; });
            for (auto& a : v) { z.push_back(a.first); p.push_back(a.second); }
            for (size_t cap = opt.leaf;; cap *= 2) {
                split(cap);
                if (cells.size() <= opt.max_nodes) break;
            }
            auto best = std::make_unique<Table>();
            Disks q = disks(t, windows);
            solve(0, 0, 0, 0, 1, q, *best);
            std::fill_n(q.local, 4, 0.f);
            // Nothing follows the root, so the last page is priced as it stands.
            auto& list = best->at[0];
            opt.reach = 0;
            for (Part& a : list) {
                rate_head(q, a, {}, true);
                rate_foot(q, a, {});
                a.rank = a.cost + a.head + a.foot;
            }
            size_t pick = size_t(std::min_element(list.begin(), list.end(),
                [](auto& a, auto& b) { return a.rank < b.rank; }) - list.begin());
            predicted = list[pick].rank;
            emit(*m, 0, 0, 0, 0, 0, 0, unsigned(pick));
            connect(*m);
        }
        // Directory over the top six levels.
        m->jump.resize(size_t(1) << 2 * top_levels);
        for (uint32_t x = 0; x < 64; ++x) for (uint32_t y = 0; y < 64; ++y) {
            uint32_t node = 0, key = 0;
            unsigned l = 0;
            for (; l < top_levels && !(m->nodes[node] & leaf_bit); ++l) {
                uint32_t e = m->nodes[node];
                unsigned q = orders.pos[e >> 27][(x >> (5 - l) & 1) << 1 | (y >> (5 - l) & 1)];
                key = key << 2 | q;
                node = (e & base_mask) + q;
            }
            m->jump[x << 6 | y] = {m->nodes[node], uint16_t(key), uint16_t(l)};
        }
        m->nodes.shrink_to_fit();
        return m.release();
    }
};
inline Model* build(const XY* p, size_t n, const Window* t, size_t c, Options o = {}) {
    Compiler k;
    k.opt = o;
    return k.run(p, n, t, c);
}
} // namespace opus

// ---- Public codec ---------------------------------------------------------
Model* compile(const XY* points, size_t n, const Window* training, size_t count) {
    return opus::build(points, n, training, count);
}

uint64_t encode(const Model* m, XY p) {
    using namespace opus;
    Jump j = m->jump[(p.x >> 26) << 6 | p.y >> 26];
    uint64_t k = j.key;
    uint32_t e = j.node;
    unsigned left = 32 - j.level;
    const uint32_t* nodes = m->nodes.data();
    while (!(e & leaf_bit)) {
        --left;
        unsigned q = orders.pos[e >> 27][(p.x >> left & 1) << 1 | (p.y >> left & 1)];
        k = k << 2 | q;
        e = nodes[(e & base_mask) + q];
    }
    if (!left) return k;
    // Left-align the remaining bits, then drop the padding from the last byte.
    uint32_t x = p.x << (32 - left), y = p.y << (32 - left);
    unsigned s = e & 7, steps = (left + 3) / 4;
    uint64_t t = 0;
    for (unsigned i = 0; i < steps; ++i, x <<= 4, y <<= 4) {
        unsigned v = tail.enc[s][(x >> 28) << 4 | y >> 28];
        t = t << 8 | (v & 255);
        s = v >> 8;
    }
    t >>= 2 * (4 * steps - left);
    return left == 32 ? t : k << 2 * left | t;
}

XY decode(const Model* m, uint64_t key) {
    using namespace opus;
    uint32_t e = m->nodes[0], x = 0, y = 0;
    unsigned left = 32;
    while (!(e & leaf_bit)) {
        --left;
        unsigned q = key >> 2 * left & 3, v = orders.quad[e >> 27][q];
        x = x << 1 | v >> 1;
        y = y << 1 | (v & 1);
        e = m->nodes[(e & base_mask) + q];
    }
    if (!left) return {x, y};
    uint64_t k = key << (64 - 2 * left);
    unsigned s = e & 7, steps = (left + 3) / 4;
    uint32_t a = 0, b = 0;
    for (unsigned i = 0; i < steps; ++i, k <<= 8) {
        unsigned v = tail.dec[s][k >> 56];
        a = a << 4 | (v >> 4 & 15);
        b = b << 4 | (v & 15);
        s = v >> 8;
    }
    unsigned pad = 4 * steps - left;
    a >>= pad;
    b >>= pad;
    return left == 32 ? XY{a, b} : XY{x << left | a, y << left | b};
}

Box bounds(const Model* m, uint64_t key, unsigned depth) {
    if (!depth) return {{0, 0}, {UINT32_MAX, UINT32_MAX}};
    if (depth > 64) depth = 64;
    // Two sibling squares at odd depths, one square at even depths.
    unsigned level = (depth + 1) / 2;
    uint32_t mask = level == 32 ? 0 : UINT32_MAX >> level;
    XY a = decode(m, key), b = a;
    if (depth & 1) b = decode(m, key ^ uint64_t(1) << (63 - depth));
    return {{std::min(a.x, b.x) & ~mask, std::min(a.y, b.y) & ~mask},
            {std::max(a.x, b.x) | mask, std::max(a.y, b.y) | mask}};
}

size_t bytes(const Model* m) {
    return sizeof(Model) + m->nodes.capacity() * sizeof(uint32_t) + m->jump.capacity() * sizeof(opus::Jump);
}
void release(Model* m) { delete m; }
} // namespace curve
