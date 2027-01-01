// The gate: tree.h against base.h (an earlier tree.h, namespace renamed) on both
// projects' data. Fails if any answer differs, or if mean time or index size grows
// more than 5% on any workload. Usage: ab N SEED
#include "tree.h"
#include "base.h"
#include "shapes.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
using Clock = std::chrono::steady_clock;
static int failures = 0;
template <class T, class P> void pass(const T& t, const std::vector<P>& q, const std::vector<double>& r2, std::vector<float>& best, std::vector<std::array<uint32_t, 11>>& got) {
    for (size_t i = 0; i < q.size(); i++) {
        uint32_t* o = got[i].data(); auto s = Clock::now(); size_t n = t.search(q[i], o, r2[i]); float ns = std::chrono::duration<float, std::nano>(Clock::now() - s).count();
        best[i] = std::min(best[i], ns); for (size_t k = n; k < 10; k++) o[k] = ~0u; o[10] = uint32_t(n);
    }
}
template <int D, class Make> void compare(const char* project, const char* name, Make make, std::mt19937_64& r, size_t n) {
    std::vector<std::array<double, D>> p(n), q(15000); for (auto& x : p) x = make(); for (auto& x : q) x = make();
    std::vector<double> r2; for (size_t i = 0; i < q.size(); i++) { double d = std::pow(10., -6. + double(r() % 601) * .01); r2.push_back(i % 2 ? d * d : INFINITY); }
    auto a = Clock::now(); core::Tree<D> now(p.data(), n); auto b = Clock::now(); base::Tree<D> old(p.data(), n); auto c = Clock::now();
    std::vector<float> tn(q.size(), INFINITY), to = tn; std::vector<std::array<uint32_t, 11>> gn(q.size()), go = gn;
    for (int i = 0; i < 8; i++) { if (i % 2) pass(now, q, r2, tn, gn), pass(old, q, r2, to, go); else pass(old, q, r2, to, go), pass(now, q, r2, tn, gn); }
    double sn = 0, so = 0; for (float t : tn) sn += t; for (float t : to) so += t;
    double time = sn / so, size = double(now.bytes()) / double(old.bytes()), build = (b - a) / std::chrono::duration<double, std::nano>(c - b);
    bool bad = gn != go || time > 1.05 || size > 1.05; failures += bad;
    printf("%-5s %dD %-9s time %.3f  size %.3f  build %.2f  %s\n", project, D, name, time, size, build, gn != go ? "FAIL answers differ" : bad ? "FAIL" : "ok"); fflush(stdout);
}
// Searches for one label, cycling over common, local, rare and tail labels.
template <class Shape, class New, class Old> void compareLabels(const char* project, const char* name, std::mt19937_64& r, size_t n) {
    if constexpr (requires(const Old& t, std::array<double, Shape::dims> q, uint32_t* o) { t.searchLabel(q, 0u, o); }) {
        Shape make(r); unsigned l[3]; std::vector<std::array<double, Shape::dims>> p(n), q(15000); std::vector<uint32_t> label, start{0}, ask;
        for (auto& x : p) { x = make(l); label.insert(label.end(), l, l + 3); start.push_back(uint32_t(label.size())); }
        for (size_t i = 0; i < q.size(); i++) { q[i] = make(l); ask.push_back(i % 5 == 0 ? 0 : i % 5 == 1 ? 1 : i % 5 == 2 ? l[1] : i % 5 == 3 ? shapes::rareLabels + uint32_t(r() % 4096) : shapes::tailLabels + uint32_t(r() % 32768)); }
        New now(p.data(), n, label.data(), start.data()); Old old(p.data(), n, label.data(), start.data()); bool same = true;
        std::vector<float> tn(q.size(), INFINITY), to = tn; std::vector<std::array<uint32_t, 11>> gn(q.size()), go = gn;
        auto pass = [&](const auto& t, auto& best, auto& got) { for (size_t i = 0; i < q.size(); i++) { uint32_t* o = got[i].data(); auto s = Clock::now(); size_t c = t.searchLabel(q[i], ask[i], o); best[i] = std::min(best[i], std::chrono::duration<float, std::nano>(Clock::now() - s).count()); for (size_t k = c; k < 10; k++) o[k] = ~0u; o[10] = uint32_t(c); } };
        for (int i = 0; i < 8; i++) { if (i % 2) pass(now, tn, gn), pass(old, to, go); else pass(old, to, go), pass(now, tn, gn); same &= gn == go; }
        double sn = 0, so = 0; for (float t : tn) sn += t; for (float t : to) so += t;
        double time = sn / so, size = double(now.bytes()) / double(old.bytes()); bool bad = !same || time > 1.05 || size > 1.05; failures += bad;
        printf("%-5s %dD %-9s time %.3f  size %.3f  labels      %s\n", project, Shape::dims, name, time, size, !same ? "FAIL answers differ" : bad ? "FAIL" : "ok"); fflush(stdout);
    } else printf("%-5s %-9s skipped, base has no labels\n", project, name);
}
int main(int, char** v) {
    size_t n = strtoull(v[1], nullptr, 10); std::mt19937_64 r(strtoull(v[2], nullptr, 10));
    puts("ratios of new to base, below 1 is better");
    for (int m = 0; m < 3; m++) compare<3>("earth", shapes::earthNames[m], [&] { return shapes::earth(r, m); }, r, n);
    for (int m = 0; m < 3; m++) { compare<2>("space", shapes::spaceNames[m], shapes::Space<2>(r, m), r, n); compare<3>("space", shapes::spaceNames[m], shapes::Space<3>(r, m), r, n); compare<4>("space", shapes::spaceNames[m], shapes::Space<4>(r, m), r, n); }
    compareLabels<shapes::City, core::Tree<3>, base::Tree<3>>("earth", "city", r, n); compareLabels<shapes::Tissue, core::Tree<2>, base::Tree<2>>("space", "tissue", r, n);
    return failures != 0;
}
