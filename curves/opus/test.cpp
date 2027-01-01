// Independent checks: inversion, prefix tiling, boundaries, compiler edge cases.
#include "entry.cpp"
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
using namespace curve;
using U = uint64_t;
using Wide = __uint128_t;
static const char* now = "";
static size_t checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::printf("FAIL %s: %s line %d\n", now, #x, __LINE__); std::exit(1); } } while (0)

static bool same(XY a, XY b) { return a.x == b.x && a.y == b.y; }
static bool same(Box a, Box b) { return same(a.lo, b.lo) && same(a.hi, b.hi); }
static Wide area(Box b) { return Wide(U(b.hi.x) - b.lo.x + 1) * (U(b.hi.y) - b.lo.y + 1); }
static bool inside(Box b, XY p) { return b.lo.x <= p.x && p.x <= b.hi.x && b.lo.y <= p.y && p.y <= b.hi.y; }

// The two children of a prefix must be disjoint halves whose union is the parent.
static void halves(const Model* m, U key, unsigned d) {
    Box p = bounds(m, key, d), a = bounds(m, key, d + 1), b = bounds(m, key ^ U(1) << (63 - d), d + 1);
    CHECK(area(p) == Wide(1) << (64 - d));
    CHECK(area(a) == area(b) && area(a) * 2 == area(p));
    Box j{{std::min(a.lo.x, b.lo.x), std::min(a.lo.y, b.lo.y)}, {std::max(a.hi.x, b.hi.x), std::max(a.hi.y, b.hi.y)}};
    CHECK(same(j, p));
    bool x = a.lo.y == b.lo.y && a.hi.y == b.hi.y && (a.hi.x < b.lo.x || b.hi.x < a.lo.x);
    bool y = a.lo.x == b.lo.x && a.hi.x == b.hi.x && (a.hi.y < b.lo.y || b.hi.y < a.lo.y);
    CHECK(x != y);
    // Resolution: never longer than 2:1, and square at even depths.
    U w = U(p.hi.x) - p.lo.x + 1, h = U(p.hi.y) - p.lo.y + 1;
    CHECK(d % 2 ? std::max(w, h) == 2 * std::min(w, h) : w == h);
}
static void tile(const Model* m, U key, unsigned d, unsigned deepest) {
    halves(m, key, d);
    if (d + 1 < deepest) { tile(m, key, d + 1, deepest); tile(m, key | U(1) << (63 - d), d + 1, deepest); }
}
static void probe(const Model* m, XY p, std::mt19937_64& rng) {
    U k = encode(m, p);
    CHECK(same(decode(m, k), p));
    for (unsigned d = 0; d <= 64; ++d) {
        U low = d == 64 ? 0 : ~U(0) >> d;
        Box b = bounds(m, k, d);
        CHECK(inside(b, p));
        CHECK(same(b, bounds(m, k ^ (rng() & low), d)));
        if (d < 64) halves(m, k, d);
        // Corners stay in the prefix, and the cells just outside do not.
        for (XY c : {b.lo, b.hi, XY{b.lo.x, b.hi.y}, XY{b.hi.x, b.lo.y}}) CHECK(((encode(m, c) ^ k) & ~low) == 0);
        if (b.lo.x) CHECK(((encode(m, {b.lo.x - 1, p.y}) ^ k) & ~low) != 0);
        if (b.hi.x != UINT32_MAX) CHECK(((encode(m, {b.hi.x + 1, p.y}) ^ k) & ~low) != 0);
        if (b.lo.y) CHECK(((encode(m, {p.x, b.lo.y - 1}) ^ k) & ~low) != 0);
        if (b.hi.y != UINT32_MAX) CHECK(((encode(m, {p.x, b.hi.y + 1}) ^ k) & ~low) != 0);
    }
}
static void exercise(const char* name, std::vector<XY> p, std::vector<Window> t) {
    now = name;
    std::mt19937_64 rng(99);
    auto keep = p;
    auto windows = t;
    Model* m = compile(p.data(), p.size(), t.data(), t.size());
    // Inputs are not retained, and input order does not matter.
    std::shuffle(p.begin(), p.end(), rng);
    Model* again = compile(p.data(), p.size(), t.data(), t.size());
    CHECK(m->nodes == again->nodes);
    for (auto& a : p) a = {};
    for (auto& a : t) a = {};
    release(again);
    CHECK(bytes(m) <= 1 << 20);
    tile(m, 0, 0, 11);
    for (U k : {U(0), ~U(0), U(1) << 63, ~U(0) >> 1}) CHECK(encode(m, decode(m, k)) == k);
    for (int i = 0; i < 20000; ++i) { U k = rng(); CHECK(encode(m, decode(m, k)) == k); }
    for (uint32_t x : {0u, 1u, 0x7fffffffu, 0x80000000u, ~0u}) for (uint32_t y : {0u, 1u, 0x7fffffffu, 0x80000000u, ~0u})
        probe(m, {x, y}, rng);
    for (int i = 0; i < 60; ++i) probe(m, {uint32_t(rng()), uint32_t(rng())}, rng);
    for (size_t i = 0; i < keep.size(); i += keep.size() / 60 + 1) probe(m, keep[i], rng);
    for (XY a : keep) CHECK(same(decode(m, encode(m, a)), a));
    // Consecutive keys at the finest level, across a 16-bit range, are all distinct cells.
    U base = keep.empty() ? 0 : encode(m, keep[0]) & ~U(0xffff);
    Box b = bounds(m, base, 48);
    std::vector<bool> seen(65536);
    for (U i = 0; i < 65536; ++i) {
        XY c = decode(m, base + i);
        CHECK(inside(b, c));
        size_t at = size_t(c.x - b.lo.x) << 8 | (c.y - b.lo.y);
        CHECK(!seen[at]);
        seen[at] = true;
    }
    release(m);
    std::printf("ok %-28s points %zu windows %zu\n", name, keep.size(), windows.size());
}
// The compiler's own cost must equal a from-scratch count over the final pages.
static void accounting(const std::vector<XY>& p, const std::vector<Window>& t) {
    now = "accounting";
    opus::Options o;
    o.prior = 0;
    opus::Compiler c;
    c.opt = o;
    Model* m = c.run(p.data(), p.size(), t.data(), t.size());
    std::vector<std::pair<U, XY>> v;
    for (XY a : p) v.push_back({encode(m, a), a});
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; });
    std::vector<opus::Rect> pages;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i % 64 == 0) pages.push_back({});
        pages.back() = opus::join(pages.back(), opus::dot(v[i].second));
    }
    auto q = c.disks(t.data(), t.size());
    int64_t cost = 0;
    for (size_t i = 0; i < q.size(); ++i) {
        bool was = false;
        for (auto& b : pages) {
            bool hit = opus::touches(b, q.x[i], q.y[i], q.r2[i]);
            cost += hit + int(o.run_cost) * (hit && !was);
            was = hit;
        }
    }
    CHECK(cost * q.scale == c.predicted);
    release(m);
    std::printf("ok accounting: predicted cost equals recount %lld\n", (long long)cost);
}
int main() {
    std::mt19937_64 rng(5);
    auto any = [&] { return XY{uint32_t(rng()), uint32_t(rng())}; };
    auto near = [&](XY c, uint32_t s) { return XY{c.x + uint32_t(rng() % s), c.y + uint32_t(rng() % s)}; };
    std::vector<XY> uniform, clumps, line, deep, mixed;
    for (int i = 0; i < 3000; ++i) uniform.push_back(any());
    XY hubs[5];
    for (auto& h : hubs) h = {uint32_t(rng() >> 33), uint32_t(rng() >> 33)};
    for (int i = 0; i < 3000; ++i) clumps.push_back(near(hubs[i % 5], 1u << (8 + 4 * (i % 5))));
    for (int i = 0; i < 2000; ++i) line.push_back({uint32_t(i) * 2000003u, 0x80000000u});
    for (int i = 0; i < 2000; ++i) deep.push_back({~0u - uint32_t(i % 40), ~0u - uint32_t(i / 40)});
    for (int i = 0; i < 1500; ++i) mixed.push_back(i % 3 ? XY{123456789, 987654321} : any());
    std::vector<Window> w, wild;
    for (int i = 0; i < 300; ++i) w.push_back({clumps[rng() % clumps.size()], uint32_t(rng() % (1u << 29))});
    for (int i = 0; i < 300; ++i) wild.push_back({any(), i % 3 == 0 ? 0u : i % 3 == 1 ? ~0u : uint32_t(rng())});
    exercise("no points", {}, {});
    exercise("no points, windows", {}, w);
    exercise("one point", {{~0u, 0}}, {});
    exercise("corners", {{0, 0}, {0, ~0u}, {~0u, 0}, {~0u, ~0u}}, w);
    exercise("uniform, no training", uniform, {});
    exercise("uniform, extreme radii", uniform, wild);
    exercise("clumps", clumps, w);
    exercise("line on the centre boundary", line, w);
    exercise("dense far corner", deep, w);
    exercise("5000 identical", std::vector<XY>(5000, XY{7, 9}), w);
    exercise("two thirds identical", mixed, wild);
    accounting(clumps, w);
    accounting(uniform, wild);
    accounting(mixed, w);
    // Node budget: a tight limit must still give a valid, smaller model.
    now = "node budget";
    opus::Options o;
    o.max_nodes = 200;
    Model* m = opus::build(uniform.data(), uniform.size(), nullptr, 0, o);
    CHECK(m->nodes.size() <= 200);
    for (XY a : uniform) CHECK(same(decode(m, encode(m, a)), a));
    release(m);
    std::printf("all good, %zu checks\n", checks);
}
