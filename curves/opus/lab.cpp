// Ablation tool: lab N SEED SHAPE key=value... Uses the shared fixtures and page layout.
#define main driver_main
#include "driver8.cpp"
#undef main
#include "entry.cpp"
#include <cstring>
using namespace lab;
struct Result { double pages, runs; size_t p95p, p95r; };
struct Layout { vector<Box> boxes; };
template<class F> Layout layout(const vector<XY>& pts, F key) {
    vector<pair<U,XY>> v;
    for (auto p : pts) v.push_back({key(p), p});
    sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; });
    Layout l;
    for (size_t i = 0; i < v.size(); ++i) {
        Box b{v[i].second, v[i].second};
        if (i % 64) extend(l.boxes.back(), b); else l.boxes.push_back(b);
    }
    return l;
}
Result score(const Layout& l, const Window* w, size_t n) {
    Result r{};
    vector<size_t> P, R;
    for (size_t i = 0; i < n; ++i) {
        size_t p = 0, c = 0; bool was = false;
        for (auto& b : l.boxes) { bool t = intersects(b, w[i]); p += t; c += t && !was; was = t; }
        P.push_back(p); R.push_back(c); r.pages += double(p) / n; r.runs += double(c) / n;
    }
    r.p95p = p95(P); r.p95r = p95(R);
    return r;
}
int64_t objective(const Layout& l, const opus::Disks& q, unsigned run_cost) {
    int64_t sum = 0;
    for (size_t i = 0; i < q.size(); ++i) {
        bool was = false;
        for (auto& b : l.boxes) {
            bool t = opus::touches({{float(b.lo.x), float(b.lo.y), -float(b.hi.x), -float(b.hi.y)}}, q.x[i], q.y[i], q.r2[i]);
            sum += int64_t(1) * (t + int(run_cost) * (t && !was)); was = t;
        }
    }
    return sum;
}
int main(int argc, char** argv) {
    size_t n = stoull(argv[1]); U seed = stoull(argv[2]); int shape = atoi(argv[3]);
    opus::Options o;
    bool heldout = false;
    for (int i = 4; i < argc; ++i) {
        char* v = strchr(argv[i], '='); string k(argv[i], v++);
        if (k == "beam") o.beam = atoi(v); else if (k == "prior") o.prior = atof(v); else if (k == "diag") o.diagonal = atoi(v); else if (k == "wide") o.wide = atoi(v); else if (k == "leaf") o.leaf = atoi(v);
        else if (k == "run") o.run_cost = atoi(v); else if (k == "extra") o.extra = atoi(v);

        else if (k == "jumps") o.jumps = atoi(v); else if (k == "reach") o.reach = atoi(v);
        else if (k == "heldout") heldout = atoi(v); else return 2;
    }
    Fixture f(n, shape, seed + shape);
    opus::Compiler k; k.opt = o;
    auto t = Clock::now();
    Model* m = k.run(f.points.data(), n, f.training.data(), f.training.size());
    double ms = elapsed(t) / 1e6;
    auto pts = f.points;
    if (heldout) { // the next n points of the same generator, unseen by the compiler
        Fixture more(2 * n, shape, seed + shape);
        check(same(more.points[n - 1], pts[n - 1]), "generator prefix");
        pts.assign(more.points.begin() + long(n), more.points.end());
    }
    auto A = layout(pts, [&](XY p) { return encode(m, p); });
    auto H = layout(pts, [&](XY p) { return Fixed<true>{}.key(p); });
    printf("shape %d n %zu compile %.0f ms bytes %zu cells %zu\n", shape, n, ms, bytes(m), k.cells.size());
    if (!heldout) {
        auto q = k.disks(f.training.data(), f.training.size());
        printf("  objective predicted %lld actual %lld hilbert %lld\n", (long long)k.predicted,
               (long long)objective(A, q, o.run_cost), (long long)objective(H, q, o.run_cost));
    }
    auto show = [&](const char* name, const Window* w, size_t c) {
        auto h = score(H, w, c), a = score(A, w, c);
        // Relative change against Hilbert, the smooth signal behind integer p95s.
        printf("  %-8s %+5.1f%% pages %+5.1f%% runs |", name, 100 * (a.pages / h.pages - 1), 100 * (a.runs / h.runs - 1));
        printf(" pages %.3f/%.3f p95 %zu/%zu  runs %.3f/%.3f p95 %zu/%zu  \n",
               a.pages, h.pages, a.p95p, h.p95p, a.runs, h.runs, a.p95r, h.p95r);
    };
    show("matched", f.test.data(), 8192);
    show("shifted", f.test.data() + 8192, 8192);
    release(m);
}
