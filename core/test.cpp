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
        for (double r2 : {double(INFINITY), 0., edge, std::nextafter(edge, 0.), scale * scale * .01, -1., double(NAN)}) {
            Top want; for (size_t j = 0; j < n; j++) { double d = dist2<D>(q, p[j]); if (d <= r2) want.add({d, u32(j)}); }
            u32 out[10]; size_t got = t.search(q, out, r2); bool ok = got == size_t(want.n); for (size_t j = 0; ok && j < got; j++) ok = out[j] == want.h[j].id;
            if (!ok) { printf("MISMATCH D=%d n=%zu shape=%d scale=%g shift=%g query=%d r2=%g\n", D, n, shape, scale, shift, i, r2); exit(1); }
            checks++;
        }
    }
    return checks;
}
// Labels of every storage kind: common, regional, rare, repeated, absent, universal.
template <int D> size_t labeled(std::mt19937_64& r, int round) {
    std::uniform_real_distribution<double> u(-1, 1); const size_t sizes[] = {1, 12, 13, 64, 65, 400, 3000};
    size_t n = sizes[r() % 7]; double scale = round % 3 ? 1 : 1e5; bool single = round % 5 == 0;
    auto make = [&] { Point<D> p; for (auto& v : p) v = scale * (round % 4 == 1 ? double(int(r() % 7)) / 7 : u(r)); return p; };
    std::vector<Point<D>> p(n); std::vector<u32> start{0}, labels;
    for (auto& x : p) {
        x = make();
        if (single) labels.push_back(u32(r() % 3 ? r() % 4 : r() % 300));
        else {
            if (r() % 50) labels.push_back(x[0] > .6 * scale ? 1 : 0); // label 1 is all on one side
            if (round % 2) labels.push_back(2);                        // on every row
            if (r() % 8 == 0) labels.push_back(3), labels.push_back(3);
            for (size_t k = r() % 3; k--;) labels.push_back(u32(5 + r() % (1 + n / 9)));
        }
        start.push_back(u32(labels.size()));
    }
    const Options options[] = {{}, {0, 0.}, {0, 2.}, {1000000, 2.}, {3, .02}};
    Tree<D> t(p.data(), n, labels.data(), single ? nullptr : start.data(), options[r() % 5]); size_t checks = 0;
    for (int i = 0; i < 60; i++) {
        Point<D> q = i % 3 ? make() : p[r() % n]; if (i == 1) for (auto& v : q) v += 1e9 * scale;
        u32 label = i % 2 ? u32(r() % 5) : u32(r() % (8 + n / 9)); if (i == 2) label = ~0u;
        for (double r2 : {double(INFINITY), 0., dist2<D>(q, p[r() % n]), scale * scale * .05, double(NAN)}) {
            Top want; for (size_t j = 0; j < n; j++) if (std::find(labels.begin() + start[j], labels.begin() + start[j + 1], label) != labels.begin() + start[j + 1]) { double d = dist2<D>(q, p[j]); if (d <= r2) want.add({d, u32(j)}); }
            u32 out[10]; size_t got = t.searchLabel(q, label, out, r2); bool ok = got == size_t(want.n); for (size_t j = 0; ok && j < got; j++) ok = out[j] == want.h[j].id;
            if (!ok) { printf("LABEL MISMATCH D=%d n=%zu round=%d label=%u query=%d r2=%g\n", D, n, round, label, i, r2); exit(1); }
            checks++;
        }
    }
    return checks;
}
int main(int, char** v) {
#ifdef DEEP
    std::mt19937_64 deep(strtoull(v[1], nullptr, 10)); size_t k = 0;
    for (int i = 0; i < atoi(v[2]); i++) k += labeled<8>(deep, i) + trial<5>(deep, i) + trial<6>(deep, i) + trial<8>(deep, i) + trial<12>(deep, i) + trial<16>(deep, i) + trial<24>(deep, i);
    printf("seed %s: exact on %zu queries in 5, 6, 8, 12, 16 and 24 dimensions\n", v[1], k); return 0;
#endif
    std::mt19937_64 r(strtoull(v[1], nullptr, 10)); size_t c[9] = {};
    for (int i = 0; i < atoi(v[2]); i++) c[2] += trial<2>(r, i), c[3] += trial<3>(r, i), c[4] += trial<4>(r, i);
    size_t tagged = 0; for (int i = 0; i < atoi(v[2]); i++) tagged += labeled<2>(r, i) + labeled<3>(r, i) + labeled<4>(r, i);
    printf("seed %s: exact on %zu labeled queries\n", v[1], tagged);
    printf("seed %s: exact on %zu 2D, %zu 3D, %zu 4D queries\n", v[1], c[2], c[3], c[4]);
}
