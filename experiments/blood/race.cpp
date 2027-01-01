#include "open.h"
#include "nopre.h"
#include "shapes.h"
#include <chrono>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <string>
using Clock = std::chrono::steady_clock; using P = std::array<double, 3>; using Got = std::array<uint32_t, 11>;
struct Meta { double center[3], scale; uint32_t node, leaf, leaves, pad; };
extern "C" uint32_t geo_search3(const void*, size_t, const void*, size_t, const double*, size_t, const Meta*, const double*, size_t, double, uint32_t*, size_t);
extern "C" int32_t blood_last_trap_code(void);
template <class F> double batch(const std::vector<P>& q, const std::vector<double>& r2, std::vector<Got>& got, F f) {
    auto s = Clock::now(); for (size_t i = 0; i < q.size(); i++) got[i][10] = uint32_t(f(q[i], got[i].data(), r2[i]));
    return std::chrono::duration<double, std::nano>(Clock::now() - s).count() / double(q.size());
}
template <class F> void single(const std::vector<P>& q, const std::vector<double>& r2, std::vector<float>& best, F f) {
    uint32_t o[10]; for (size_t i = 0; i < q.size(); i++) { auto s = Clock::now(); f(q[i], o, r2[i]); best[i] = std::min(best[i], std::chrono::duration<float, std::nano>(Clock::now() - s).count()); }
}
static std::mutex mu; static std::condition_variable cv; static int built = 0, turn = 0;
template <class Make> bool go(int order, const char* name, Make make, std::mt19937_64 r, size_t n, const char* dump) {
    std::vector<P> p(n), q(20000); for (auto& x : p) x = make(); for (auto& x : q) x = make();
    std::vector<double> r2; for (size_t i = 0; i < q.size(); i++) { double d = std::pow(10., -6. + double(r() % 601) * .01); r2.push_back(i % 2 ? d * d : INFINITY); }
    core::Tree<3> a(p.data(), n); nopre::Tree<3> b(p.data(), 0); { using N = nopre::Tree<3>::Node; using L = nopre::Tree<3>::Leaf; auto* x = reinterpret_cast<const N*>(a.nodes.data()); auto* y = reinterpret_cast<const L*>(a.leaves.data()); b.nodes.assign(x, x + a.nodes.size()); b.leaves.assign(y, y + a.leaves.size()); b.n = n; b.scale = a.scale; b.center = a.center; b.all = {a.all.node, a.all.leaf, a.all.leaves}; }
    { std::unique_lock<std::mutex> l(mu); built++; cv.notify_all(); cv.wait(l, [&] { return built == 6 && turn == order; }); }
    static_assert(sizeof(a.nodes[0]) == 256 && sizeof(a.leaves[0]) == 176);
    Meta m{{a.center[0], a.center[1], a.center[2]}, a.scale, a.all.node, a.all.leaf, a.all.leaves, 0};
    auto fa = [&](const P& q, uint32_t* o, double r) { return a.search(q, o, r); };
    auto fb = [&](const P& q, uint32_t* o, double r) { return b.search(q, o, r); };
    auto fc = [&](const P& q, uint32_t* o, double r) { return geo_search3(a.nodes.data(), a.nodes.size(), a.leaves.data(), a.leaves.size(), p[0].data(), 3 * n, &m, q.data(), 3, r, o, 10); };
    std::vector<Got> ga(q.size(), Got{}), gb = ga, gc = ga; double t[3] = {1e9, 1e9, 1e9}; std::vector<float> best[3]; for (auto& v : best) v.assign(q.size(), 1e9f);
    for (int i = 0; i < 9; i++) for (int k = 0; k < 3; k++) switch ((i + k) % 3) {
        case 0: t[0] = std::min(t[0], batch(q, r2, ga, fa)); single(q, r2, best[0], fa); break;
        case 1: t[1] = std::min(t[1], batch(q, r2, gb, fb)); single(q, r2, best[1], fb); break;
        case 2: t[2] = std::min(t[2], batch(q, r2, gc, fc)); single(q, r2, best[2], fc); break; }
    size_t bad = 0; for (size_t i = 0; i < q.size(); i++) bad += ga[i] != gc[i]; for (auto& v : best) std::sort(v.begin(), v.end());
    printf("%s,%zu,%zu", name, n, bad); for (double x : t) printf(",%.1f", x); for (auto& v : best) printf(",%.0f,%.0f", v[v.size() / 2], v[v.size() * 99 / 100]); printf(",%d\n", blood_last_trap_code()); fflush(stdout);
    if (dump) { // header, then nodes, leaves, points, queries, r2, answers, for the wasm harness
        FILE* f = fopen((std::string(dump) + "/" + name + ".bin").c_str(), "wb"); uint32_t h[4] = {uint32_t(a.nodes.size()), uint32_t(a.leaves.size()), uint32_t(n), uint32_t(q.size())};
        fwrite(h, 4, 4, f); fwrite(&m, 1, sizeof m, f); fwrite(a.nodes.data(), 256, h[0], f); fwrite(a.leaves.data(), 176, h[1], f); fwrite(p.data(), 24, n, f); fwrite(q.data(), 24, h[3], f); fwrite(r2.data(), 8, h[3], f); fwrite(ga.data(), 44, h[3], f); fclose(f);
    }
    { std::lock_guard<std::mutex> l(mu); turn++; cv.notify_all(); }
    return !bad;
}
int main(int c, char** v) {
    size_t n = strtoull(v[1], nullptr, 10); std::mt19937_64 r(strtoull(v[2], nullptr, 10)); const char* d = c > 3 ? v[3] : nullptr; bool ok = true;
    puts("shape,n,wrong,cpp_mean,cpp_noprefetch_mean,blood_mean,cpp_p50,cpp_p99,np_p50,np_p99,blood_p50,blood_p99,trap");
    std::vector<std::thread> t; std::atomic<int> wrong{0}; uint64_t seed = strtoull(v[2], nullptr, 10);
    for (int m = 0; m < 6; m++) t.emplace_back([&, m] { std::mt19937_64 g(seed * 1000 + uint64_t(m)); if (m < 3) wrong += !go(m, shapes::earthNames[m], [&] { return shapes::earth(g, m); }, g, n, d); else wrong += !go(m, shapes::spaceNames[m - 3], shapes::Space<3>(g, m - 3), g, n, d); });
    for (auto& x : t) x.join(); ok = !wrong; (void)r; return !ok;
}
