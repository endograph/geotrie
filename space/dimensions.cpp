// Where does the exact tree stop paying? Nearest ten by the core tree, nanoflann
// and a plain SIMD scan as dimensions grow. Run by hand, see dimensions.sh.
// Usage: dimensions D N SEED. Times are each query's best of three passes.
static unsigned long long pointsRead;
#define CORE_READ(points) pointsRead += (points)
#include "../core/tree.h"
#include "../core/shapes.h"
#include "nanoflann.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
using namespace core; using Clock = std::chrono::steady_clock; using Ids = std::array<u32, 10>;
template <int D> struct Cloud { const std::vector<Point<D>>& p; size_t kdtree_get_point_count() const { return p.size(); } double kdtree_get_pt(size_t i, size_t a) const { return p[i][a]; } template <class B> bool kdtree_get_bbox(B&) const { return false; } };
// Columns of sixteen floats. Close calls are ranked with the caller's doubles.
template <int D> struct Scan {
    const std::vector<Point<D>>& p; std::vector<std::array<std::array<float, 16>, D>> blocks; double most = 0;
    Scan(const std::vector<Point<D>>& q) : p(q), blocks((q.size() + 15) / 16) { for (size_t i = 0; i < p.size(); i++) for (size_t a = 0; a < D; a++) blocks[i / 16][a][i % 16] = float(p[i][a]), most = std::max(most, std::fabs(p[i][a])); }
    void search(const Point<D>& q, u32* out) const {
        Top t; double reach = most; float f[D]; for (size_t a = 0; a < D; a++) f[a] = float(q[a]), reach = std::max(reach, std::fabs(q[a]));
        double slack = reach * std::sqrt(double(D)) * 0x1p-22; float limit = INFINITY;
        for (size_t b = 0; b < blocks.size(); b++) {
            float32x4_t s[4] = {}; for (size_t a = 0; a < D; a++) { float32x4_t c = vdupq_n_f32(f[a]); for (int i = 0; i < 4; i++) { float32x4_t v = vsubq_f32(vld1q_f32(&blocks[b][a][size_t(i) * 4]), c); s[i] = vfmaq_f32(s[i], v, v); } }
            if (vminvq_f32(vminq_f32(vminq_f32(s[0], s[1]), vminq_f32(s[2], s[3]))) > limit) continue;
            float d[16]; memcpy(d, s, 64);
            for (size_t i = 0; i < 16 && b * 16 + i < p.size(); i++) if (d[i] <= limit) { size_t row = b * 16 + i; t.add({dist2<D>(p[row], q), u32(row)}); if (t.n == 10) { double w = std::sqrt(t.worst()) + slack; limit = float(w * w * (1 + 0x1p-18)); } }
        }
        for (size_t i = 0; i < 10; i++) out[i] = t.h[i].id;
    }
};
template <int D> void run(size_t n, u32 seed) {
    for (int mode = 0; mode < 4; mode++) {
        std::mt19937_64 r(seed); shapes::Space<D> make(r, mode); std::vector<Point<D>> p(n), q(2000); for (auto& x : p) x = make(); for (auto& x : q) x = make();
        struct Engine { const char* name; double build; std::function<void(const Point<D>&, u32*)> f; std::vector<double> best; }; std::vector<Engine> es;
        auto clock = [](auto f) { auto s = Clock::now(); f(); return std::chrono::duration<double>(Clock::now() - s).count(); };
        std::unique_ptr<Tree<D>> tree; double tb = clock([&] { tree = std::make_unique<Tree<D>>(p.data(), n); }); es.push_back({"tree", tb, [&](auto& x, u32* o) { tree->search(x, o); }, {}});
        Cloud<D> cloud{p}; using KD = nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<double, Cloud<D>>, Cloud<D>, D>; std::unique_ptr<KD> kd[2];
        for (int i = 0; i < 2; i++) { double b = clock([&] { kd[i] = std::make_unique<KD>(D, cloud, nanoflann::KDTreeSingleIndexAdaptorParams(i ? 32 : 16)); }); es.push_back({i ? "nano32" : "nano16", b, [&, i](auto& x, u32* o) { double d[10]; kd[i]->knnSearch(x.data(), 10, o, d); }, {}}); }
        std::unique_ptr<Scan<D>> scan; double sb = clock([&] { scan = std::make_unique<Scan<D>>(p); }); es.push_back({"scan", sb, [&](auto& x, u32* o) { scan->search(x, o); }, {}});
        // Enough queries for about a third of a second per pass, 40 to 2000.
        u32 o[10]; double slow = 0; for (auto& e : es) slow = std::max(slow, clock([&] { for (size_t i = 0; i < 8; i++) e.f(q[i], o); }) / 8);
        q.resize(size_t(std::clamp(.33 / slow, 40., 2000.)));
        std::vector<Ids> want(q.size()); for (size_t i = 0; i < q.size(); i++) es[3].f(q[i], want[i].data());
        Top t; for (size_t j = 0; j < n; j++) t.add({dist2<D>(p[j], q[0]), u32(j)}); for (size_t k = 0; k < 10; k++) if (want[0][k] != t.h[k].id) { puts("WRONG scan"); exit(1); }
        pointsRead = 0; for (auto& x : q) tree->search(x, o); double read = 100. * double(pointsRead) / double(q.size()) / double(n);
        for (auto& e : es) e.best.assign(q.size(), 1e18);
        for (size_t pass = 0; pass < 3; pass++) for (size_t k = 0; k < es.size(); k++) { auto& e = es[(k + pass) % es.size()];
            for (size_t i = 0; i < q.size(); i++) { Ids got; e.best[i] = std::min(e.best[i], 1e6 * clock([&] { e.f(q[i], got.data()); })); if (got != want[i]) { printf("DISAGREE %s\n", e.name); exit(1); } } }
        double p50[4]; for (size_t k = 0; k < 4; k++) { auto& b = es[k].best; std::sort(b.begin(), b.end()); p50[k] = b[b.size() / 2]; }
        double nano = std::min(p50[1], p50[2]);
        printf("%d,%zu,%u,%s,%zu,%.2f,%.2f,%.2f,%.2f,%.2f,%.3f,%.1f,%.2f\n", D, n, seed, shapes::spaceNames[mode], q.size(), p50[0], nano, p50[3], nano / p50[0], p50[3] / p50[0], read, double(tree->bytes()) / double(n), tb); fflush(stdout);
    }
}
int main(int, char** v) {
    size_t n = strtoull(v[2], nullptr, 10); u32 seed = u32(atoi(v[3]));
    switch (atoi(v[1])) { case 2: run<2>(n, seed); break; case 3: run<3>(n, seed); break; case 4: run<4>(n, seed); break; case 5: run<5>(n, seed); break; case 6: run<6>(n, seed); break; case 8: run<8>(n, seed); break; case 12: run<12>(n, seed); break; case 16: run<16>(n, seed); break; case 24: run<24>(n, seed); break; default: return 2; }
}
