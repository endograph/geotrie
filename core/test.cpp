// Every answer against an exhaustive scan. Usage: test SEED ROUNDS
// Compile with -DDEEP for 5 to 24 dimensions instead of 2 to 4.
#include "tree.h"
#include <cstdio>
#include <cstdlib>
#include <random>
using namespace core;
template <int D> size_t trial(std::mt19937_64& r, int round) {
    std::uniform_real_distribution<double> u(-1, 1); std::normal_distribution<double> g;
    const size_t sizes[] = {0, 1, 9, 10, 16, 17, 64, 65, 300, 1000, 4097};
    const double scales[] = {1, 1000, 1e-9, 1e12}, shifts[] = {0, 5, -1e4, 1e9};
    size_t n = sizes[r() % 11]; int shape = round % 6; double scale = scales[r() % 4], shift = shifts[r() % 4] * scale;
    auto make = [&] { Point<D> p; for (int a = 0; a < D; a++) {
        double v = shape == 0 ? u(r) : shape == 1 ? double(int(r() % 5)) : shape == 2 ? 1e-7 * g(r) + double(r() % 3) : shape == 3 ? (a ? 0 : u(r)) : shape == 4 ? .25 : std::pow(10, 8 * u(r));
        p[a] = shift + scale * v; } return p; };
    std::vector<Point<D>> p(n); for (auto& x : p) x = make();
    Tree<D> t(p.data(), n); size_t checks = 0;
    for (int i = 0; i < 60; i++) {
        Point<D> q = n && i % 3 == 0 ? p[r() % n] : make(); if (i == 1) for (auto& v : q) v += 1e4 * scale; if (i == 2) for (auto& v : q) v += 1e9 * scale;
        double edge = n ? dist2<D>(q, p[r() % n]) : 1;
        for (double r2 : {double(INFINITY), 0., edge, std::nextafter(edge, 0.), scale * scale * .01}) {
            Top want; for (size_t j = 0; j < n; j++) { double d = dist2<D>(q, p[j]); if (d <= r2) want.add({d, u32(j)}); }
            u32 out[10]; size_t got = t.search(q, out, r2); bool ok = got == size_t(want.n); for (size_t j = 0; ok && j < got; j++) ok = out[j] == want.h[j].id;
            if (!ok) { printf("MISMATCH D=%d n=%zu shape=%d scale=%g shift=%g query=%d r2=%g\n", D, n, shape, scale, shift, i, r2); exit(1); }
            checks++;
        }
    }
    return checks;
}
int main(int, char** v) {
#ifdef DEEP
    std::mt19937_64 deep(strtoull(v[1], nullptr, 10)); size_t k = 0;
    for (int i = 0; i < atoi(v[2]); i++) k += trial<5>(deep, i) + trial<6>(deep, i) + trial<8>(deep, i) + trial<12>(deep, i) + trial<16>(deep, i) + trial<24>(deep, i);
    printf("seed %s: exact on %zu queries in 5, 6, 8, 12, 16 and 24 dimensions\n", v[1], k); return 0;
#endif
    std::mt19937_64 r(strtoull(v[1], nullptr, 10)); size_t c[9] = {};
    for (int i = 0; i < atoi(v[2]); i++) c[2] += trial<2>(r, i), c[3] += trial<3>(r, i), c[4] += trial<4>(r, i);
    printf("seed %s: exact on %zu 2D, %zu 3D, %zu 4D queries\n", v[1], c[2], c[3], c[4]);
}
