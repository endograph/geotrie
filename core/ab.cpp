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
int main(int, char** v) {
    size_t n = strtoull(v[1], nullptr, 10); std::mt19937_64 r(strtoull(v[2], nullptr, 10));
    puts("ratios of new to base, below 1 is better");
    for (int m = 0; m < 3; m++) compare<3>("earth", shapes::earthNames[m], [&] { return shapes::earth(r, m); }, r, n);
    for (int m = 0; m < 3; m++) { compare<2>("space", shapes::spaceNames[m], shapes::Space<2>(r, m), r, n); compare<3>("space", shapes::spaceNames[m], shapes::Space<3>(r, m), r, n); compare<4>("space", shapes::spaceNames[m], shapes::Space<4>(r, m), r, n); }
    return failures != 0;
}
