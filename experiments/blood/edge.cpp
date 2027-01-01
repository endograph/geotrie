#include "open.h"
#include <cstdio>
#include <random>
using P = std::array<double, 3>;
struct Meta { double center[3], scale; uint32_t node, leaf, leaves, pad; };
extern "C" uint32_t geo_search3(const void*, size_t, const void*, size_t, const double*, size_t, const Meta*, const double*, size_t, double, uint32_t*, size_t);
extern "C" int32_t blood_last_trap_code(void);
int main() { // against exhaustive scans, not against the C++ tree
    std::mt19937_64 r(7); auto u = [&] { return double(r() % 2000001) / 1e6 - 1; }; size_t tests = 0, bad = 0, traps = 0, capped = 0;
    for (int round = 0; round < 600; round++) {
        int kind = round % 6; size_t n = round < 60 ? size_t(round) : 1 + r() % 3000; double big = std::pow(10., double(r() % 40) - 20); std::vector<P> p(n);
        for (auto& x : p) { for (auto& v : x) v = kind == 0 ? double(r() % 4) : kind == 1 ? double(r() % 20) / 7 : kind == 2 ? u() * big : kind == 3 ? 1 + 1e-15 * double(r() % 50) : u(); if (kind == 4) x[2] = 0; if (kind == 5) x = {.5, .25, .125}; }
        core::Tree<3> a(p.data(), n); Meta m{{a.center[0], a.center[1], a.center[2]}, a.scale, a.all.node, a.all.leaf, a.all.leaves, 0};
        for (int i = 0; i < 60; i++) {
            P q{u() * 2, u() * 2, u() * 2}; if (kind == 2) for (auto& v : q) v *= big; if (n && i % 3 == 0) q = p[r() % n]; if (i % 17 == 1) q[0] = 1e9 / a.scale; if (i % 29 == 2) q[1] = 1e149;
            double r2 = i % 2 ? INFINITY : n ? core::dist2<3>(q, p[r() % n]) : 1; if (i == 10) r2 = -1; if (i == 12) r2 = 0;
            core::Top t; for (size_t k = 0; k < n; k++) { double v = core::dist2<3>(p[k], q); if (v <= r2) t.add({v, uint32_t(k)}); }
            uint32_t o[10] = {}; uint32_t got = geo_search3(a.nodes.data(), a.nodes.size(), a.leaves.data(), a.leaves.size(), n ? p[0].data() : nullptr, 3 * n, &m, q.data(), 3, r2, o, 10);
            traps += blood_last_trap_code() != 0; bool ok = got == uint32_t(t.n); for (int k = 0; k < t.n; k++) ok &= o[k] == t.h[k].id; tests++; bad += !ok; capped += t.n == 10;
            if (!ok && bad < 6) printf("bad kind %d n %zu i %d got %u want %d trap %d\n", kind, n, i, got, t.n, blood_last_trap_code());
        }
    }
    P q{NAN, 0, 0}, p{1, 2, 3}; core::Tree<3> a(&p, 1); Meta m{{1, 2, 3}, 1, ~0u, 0, 1, 0}; uint32_t o[10];
    printf("%zu tests, %zu wrong, %zu traps, %zu full; NaN gives %x; short out gives %u trap %d\n", tests, bad, traps, capped, geo_search3(a.nodes.data(), 0, a.leaves.data(), 1, p.data(), 3, &m, q.data(), 3, 1, o, 10), geo_search3(a.nodes.data(), 0, a.leaves.data(), 1, p.data(), 3, &m, p.data(), 3, 1, o, 0), blood_last_trap_code());
}
