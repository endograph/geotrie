// Nearest ten with one label: core::Tree against one nanoflann tree per label. Run by
// hand, see labels.sh. Usage: labels N SEED [sweep]   "sweep" varies core::Options.
// Kinds are interleaved and each query's time is its best of five passes.
#include "tree.h"
#include "shapes.h"
#include "nanoflann.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
using namespace core; using Clock = std::chrono::steady_clock; using Ids = std::array<u32, 11>;
template <int D> struct Cloud { const std::vector<Point<D>>& p; size_t kdtree_get_point_count() const { return p.size(); } double kdtree_get_pt(size_t i, size_t a) const { return p[i][a]; } template <class B> bool kdtree_get_bbox(B&) const { return false; } };
template <int D> struct PerLabel { // the reference: copied points and a tree for each label, one for everything
    using KD = nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<double, Cloud<D>>, Cloud<D>, D>;
    struct Part { std::vector<Point<D>> p; std::vector<u32> row; Cloud<D> cloud{p}; std::unique_ptr<KD> kd; }; std::vector<Part> part; Cloud<D> cloud; KD all;
    PerLabel(const std::vector<Point<D>>& p, const std::vector<u32>& label, size_t leaf) : part(shapes::labelCount), cloud{p}, all(D, cloud, nanoflann::KDTreeSingleIndexAdaptorParams(leaf)) {
        for (size_t i = 0; i < label.size(); i++) part[label[i]].p.push_back(p[i / 3]), part[label[i]].row.push_back(u32(i / 3));
        for (auto& x : part) if (!x.p.empty()) x.kd = std::make_unique<KD>(D, x.cloud, nanoflann::KDTreeSingleIndexAdaptorParams(leaf));
    }
    size_t bytes() { size_t b = all.usedMemory(all); for (auto& x : part) { b += sizeof x + x.p.capacity() * sizeof(Point<D>) + x.row.capacity() * 4; if (x.kd) b += sizeof(KD) + x.kd->usedMemory(*x.kd); } return b; }
    size_t search(const Point<D>& q, u32 label, u32* out) const { double d[10]; if (label >= part.size()) return 0; auto& x = part[label]; if (!x.kd) return 0; size_t n = x.kd->knnSearch(q.data(), 10, out, d); for (size_t i = 0; i < n; i++) out[i] = x.row[out[i]]; return n; }
};
template <class Shape> void run(const char* shape, size_t n, u32 seed, bool sweep) {
    constexpr int D = Shape::dims; std::mt19937_64 r(seed); Shape make(r); unsigned l[3]; const bool tissue = D == 2;
    std::vector<Point<D>> p(n); std::vector<u32> label, start{0}; for (auto& x : p) { x = make(l); label.insert(label.end(), l, l + 3); start.push_back(u32(label.size())); }
    const char* kinds[] = {tissue ? "tumor" : "shop", tissue ? "immune" : "cafe", "local", "far-local", "rare", "tail", "absent"};
    struct Ask { Point<D> q; u32 label; }; std::vector<Ask> q(35000);
    for (size_t i = 0; i < q.size(); i++) { auto& a = q[i]; a.q = make(l); switch (i % 7) { case 0: a.label = 0; break; case 1: a.label = tissue ? 2 : 1; break; case 2: a.label = Shape::local(a.q); break; case 3: a.label = Shape::local(make(l)); break; case 4: a.label = shapes::rareLabels + u32(r() % 4096); break; case 5: a.label = shapes::tailLabels + u32(r() % 32768); break; default: a.label = shapes::labelCount + 7; } }
    struct Engine { std::string name; double build; size_t bytes; std::function<size_t(const Ask&, u32*)> f; std::vector<float> best; }; std::vector<Engine> es;
    auto tree = [&](std::string name, Options o) { auto s = Clock::now(); auto t = std::make_shared<Tree<D>>(p.data(), n, label.data(), start.data(), o); double b = std::chrono::duration<double>(Clock::now() - s).count(); es.push_back({name, b, t->bytes(), [t](const Ask& a, u32* out) { return t->searchLabel(a.q, a.label, out); }, {}}); };
    if (sweep) { for (double share : {2., .5, .2}) tree("share" + std::to_string(share).substr(0, 4), {12, share}); for (u32 list : {0u, 4u, 8u, 24u, 48u}) tree("list" + std::to_string(list), {list, .5}); }
    else { tree("tree", {}); for (size_t leaf : {8, 16, 32}) { auto s = Clock::now(); auto k = std::make_shared<PerLabel<D>>(p, label, leaf); double b = std::chrono::duration<double>(Clock::now() - s).count(); es.push_back({"nano" + std::to_string(leaf), b, k->bytes(), [k](const Ask& a, u32* out) { return k->search(a.q, a.label, out); }, {}}); } }
    std::vector<Ids> want(q.size());
    for (size_t i = 0; i < q.size(); i++) { auto& w = want[i]; w.fill(~0u); w[10] = u32(es[0].f(q[i], w.data())); }
    for (size_t i = 0; i < 28; i++) { Top t; for (size_t j = 0; j < label.size(); j++) if (label[j] == q[i].label) t.add({dist2<D>(p[j / 3], q[i].q), u32(j / 3)}); bool ok = want[i][10] == u32(t.n); for (int k = 0; k < t.n; k++) ok &= want[i][size_t(k)] == t.h[k].id; if (!ok) { puts("WRONG against scan"); exit(1); } }
    for (auto& e : es) e.best.assign(q.size(), INFINITY);
    for (size_t pass = 0; pass < 5; pass++) for (size_t k = 0; k < es.size(); k++) { auto& e = es[(k + pass * 3) % es.size()];
        for (size_t i = 0; i < q.size(); i++) { Ids o; o.fill(~0u); auto s = Clock::now(); size_t c = e.f(q[i], o.data()); e.best[i] = std::min(e.best[i], std::chrono::duration<float, std::nano>(Clock::now() - s).count()); o[10] = u32(c); if (o != want[i]) { printf("DISAGREE %s %s\n", e.name.c_str(), kinds[i % 7]); exit(1); } } }
    for (size_t k = 0; k < 7; k++) for (auto& e : es) { std::vector<float> b; double mean = 0; for (size_t i = k; i < q.size(); i += 7) b.push_back(e.best[i]), mean += e.best[i]; std::sort(b.begin(), b.end());
        printf("%s,%zu,%u,%s,%s,%.0f,%.0f,%.0f,%.1f,%.2f\n", shape, n, seed, kinds[k], e.name.c_str(), b[b.size() / 2], b[b.size() * 99 / 100], mean / double(b.size()), double(e.bytes) / double(n), e.build); }
    fflush(stdout);
}
int main(int c, char** v) {
    size_t n = strtoull(v[1], nullptr, 10); u32 seed = u32(atoi(v[2]));
    puts("shape,n,seed,label,engine,p50_ns,p99_ns,mean_ns,index_B_per_pt,build_s");
    run<shapes::Tissue>("tissue", n, seed, c > 3); run<shapes::City>("city", n, seed, c > 3);
}
