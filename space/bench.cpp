// Nearest ten: core::Tree against nanoflann and a uniform grid, D = 2, 3 or 4.
// Usage: bench D N SEED. Engines rotate over the same queries; answers must agree.
#include "../core/tree.h"
#include "../core/shapes.h"
#include "nanoflann.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <numeric>
#include <random>
#include <string>
using namespace core; using Clock = std::chrono::steady_clock;
template <int D> struct Cloud { const std::vector<Point<D>>& p; size_t kdtree_get_point_count() const { return p.size(); } double kdtree_get_pt(size_t i, size_t a) const { return p[i][a]; } template <class B> bool kdtree_get_bbox(B&) const { return false; } };
// Cells of equal size over the bounding box, points stored by cell. Search grows
// square shells around the origin's cell until the tenth hit is inside them.
template <int D> struct Grid {
    struct Item { Point<D> v; u32 id; }; std::vector<Item> items; std::vector<u32> start; Point<D> lo; double side; long m[D];
    long cell(double v, int a) const { return long(std::clamp(std::floor((v - lo[a]) / side), 0., double(m[a] - 1))); }
    Grid(const std::vector<Point<D>>& p, double occupancy) {
        Point<D> hi = lo = p[0]; for (auto& x : p) for (int a = 0; a < D; a++) lo[a] = std::min(lo[a], x[a]), hi[a] = std::max(hi[a], x[a]);
        double vol = 1; for (int a = 0; a < D; a++) vol *= hi[a] - lo[a]; side = std::pow(vol * occupancy / double(p.size()), 1. / D);
        size_t cells = 1; for (int a = 0; a < D; a++) m[a] = long((hi[a] - lo[a]) / side) + 1, cells *= size_t(m[a]);
        auto at = [&](const Point<D>& x) { size_t c = 0; for (int a = 0; a < D; a++) c = c * size_t(m[a]) + size_t(cell(x[a], a)); return c; };
        start.assign(cells + 1, 0); for (auto& x : p) start[at(x) + 1]++; std::partial_sum(start.begin(), start.end(), start.begin());
        auto fill = start; items.resize(p.size()); for (size_t i = 0; i < p.size(); i++) items[fill[at(p[i])]++] = {p[i], u32(i)};
    }
    size_t bytes() const { return items.capacity() * sizeof(Item) + start.capacity() * 4; }
    void shell(int a, size_t base, bool edge, const long* c, long r, const Point<D>& q, Top& t) const {
        base *= size_t(m[a]); long b = std::max(0l, c[a] - r), e = std::min(m[a] - 1, c[a] + r);
        if (a == D - 1) {
            auto scan = [&](long x, long y) { for (u32 i = start[base + size_t(x)]; i < start[base + size_t(y) + 1]; i++) t.add({dist2<D>(items[i].v, q), items[i].id}); };
            if (edge) { if (b <= e) scan(b, e); } else { if (c[a] - r >= 0) scan(c[a] - r, c[a] - r); if (r && c[a] + r < m[a]) scan(c[a] + r, c[a] + r); } return;
        }
        for (long x = b; x <= e; x++) shell(a + 1, base + size_t(x), edge || x == c[a] - r || x == c[a] + r, c, r, q, t);
    }
    size_t search(const Point<D>& q, u32* out) const {
        long c[D]; for (int a = 0; a < D; a++) c[a] = cell(q[a], a); Top t;
        for (long r = 0;; r++) {
            shell(0, 0, false, c, r, q, t); double reach = INFINITY;
            for (int a = 0; a < D; a++) { if (c[a] - r > 0) reach = std::min(reach, q[a] - lo[a] - double(c[a] - r) * side); if (c[a] + r + 1 < m[a]) reach = std::min(reach, lo[a] + double(c[a] + r + 1) * side - q[a]); }
            reach = std::max(0., reach * (1 - 1e-12)); if (reach == INFINITY || (t.n == 10 && t.worst() < reach * reach)) break;
        }
        for (int i = 0; i < t.n; i++) out[i] = t.h[i].id; return size_t(t.n);
    }
};
struct Engine { std::string name; double build; size_t bytes; std::function<size_t(const double*, u32*)> search; std::vector<double> best; };
template <int D> void shape(int mode, size_t n, u32 seed) {
    std::mt19937_64 r(seed); shapes::Space<D> make(r, mode); const std::string kind = shapes::spaceNames[mode];
    std::vector<Point<D>> p(n), q(12000); for (auto& x : p) x = make(); for (auto& x : q) x = make();
    std::vector<Engine> es;
    auto add = [&](std::string name, auto build, auto size, auto search) { auto s = Clock::now(); auto e = build(); double t = std::chrono::duration<double>(Clock::now() - s).count(); es.push_back({name, t, size(*e), [e, search](const double* x, u32* o) { return search(*e, x, o); }, {}}); };
    Cloud<D> cloud{p}; using KD = nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<double, Cloud<D>>, Cloud<D>, D>;
    add("tree", [&] { return std::make_shared<Tree<D>>(p.data(), n); }, [](auto& e) { return e.bytes(); }, [](auto& e, const double* x, u32* o) { return e.search(*reinterpret_cast<const Point<D>*>(x), o); });
    for (int leaf : {8, 16, 32}) add("nano" + std::to_string(leaf), [&] { return std::make_shared<KD>(D, cloud, nanoflann::KDTreeSingleIndexAdaptorParams(size_t(leaf))); }, [](auto& e) { return e.usedMemory(e); }, [](auto& e, const double* x, u32* o) { double d[10]; return e.knnSearch(x, 10, o, d); });
    for (int occ : {2, 4}) add("grid" + std::to_string(occ), [&] { return std::make_shared<Grid<D>>(p, occ); }, [](auto& e) { return e.bytes(); }, [](auto& e, const double* x, u32* o) { return e.search(*reinterpret_cast<const Point<D>*>(x), o); });
    std::vector<std::array<u32, 10>> want(q.size()); for (size_t i = 0; i < q.size(); i++) es[0].search(q[i].data(), want[i].data());
    for (size_t i = 0; i < q.size(); i += q.size() / 20) { Top t; for (size_t j = 0; j < n; j++) t.add({dist2<D>(q[i], p[j]), u32(j)}); for (int k = 0; k < 10; k++) if (want[i][size_t(k)] != t.h[k].id) { puts("WRONG against scan"); exit(1); } }
    // Each query's time is its best of five passes, which drops interruptions on a busy host.
    const size_t passes = 5;
    for (size_t round = 0; round < passes; round++) for (size_t k = 0; k < es.size(); k++) {
        auto& e = es[(k + round * 2) % es.size()]; e.best.resize(q.size(), 1e18);
        for (size_t i = 0; i < q.size(); i++) { u32 o[10]; auto s = Clock::now(); e.search(q[i].data(), o); double t = std::chrono::duration<double, std::nano>(Clock::now() - s).count(); e.best[i] = std::min(e.best[i], t); if (memcmp(o, want[i].data(), 40)) { printf("DISAGREE %s\n", e.name.c_str()); exit(1); } }
    }
    for (auto& e : es) { auto& b = e.best; double mean = std::accumulate(b.begin(), b.end(), 0.) / double(b.size()); std::sort(b.begin(), b.end());
        printf("%d,%zu,%s,%s,%.0f,%.0f,%.0f,%.1f,%.2f\n", D, n, kind.c_str(), e.name.c_str(), b[b.size() / 2], b[b.size() * 99 / 100], mean, double(e.bytes) / double(n), e.build); }
    fflush(stdout);
}
int main(int, char** v) {
    size_t n = strtoull(v[2], nullptr, 10); u32 seed = u32(atoi(v[3]));
    for (int k = 0; k < 3; k++) { if (v[1][0] == '2') shape<2>(k, n, seed); else if (v[1][0] == '3') shape<3>(k, n, seed); else shape<4>(k, n, seed); }
}
