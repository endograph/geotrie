// Nearest ten only, in one process: variants of this engine, earlier generations
// and nanoflann. Engines rotate, so drifting host load hits all of them alike;
// every pass has fresh origins, each call is timed, and every answer is checked.
// Usage: compare N SEED SHAPE PASSES
#define main driver_main
#include "../../arena/gen4/driver.cpp"
#undef main
#define VARIANT(v) void* v##_make(const Point*, const g4::Tags*, size_t); size_t v##_ask(void*, const g4::Query&, uint32_t*); size_t v##_bytes(void*);
extern "C" {
VARIANT(base) VARIANT(packed) VARIANT(wide) VARIANT(slim)
void* rows_build(const Point*, size_t); void rows_nearest(void*, const Point&, uint32_t*);
void* atlas_build(const Point*, size_t); void atlas_nearest(void*, const Point&, uint32_t*);
}
int main(int, char** argv) {
    const size_t n = stoull(argv[1]), warm = 1000, timed = 10000; string shape = argv[3]; int mode = shape == "sphere" ? 0 : shape == "urban" ? 1 : 2, passes = atoi(argv[4]); mt19937_64 rng(stoull(argv[2]));
    Data d; for (size_t i = 0; i < n; i++) d.add(origin4(rng, mode, uint32_t(i * 2654435761u)), {{"a", "a", "a"}});
    Partition tree{{}, {d.p}, {}}; tree.init(16);
    struct Engine { const char* name; function<void(const Point&, uint32_t*)> get; double bytes; vector<double> p50, p99, mean; };
    vector<Engine> engines;
#define ADD(v, name) { void* s = v##_make(d.p.data(), d.t.data(), n); engines.push_back({name, [s](const Point& q, uint32_t* o) { v##_ask(s, {q, INFINITY, {}}, o); }, double(v##_bytes(s)) / double(n), {}, {}, {}}); }
    ADD(base, "gen4 opus: 15 rows, stride 2") ADD(packed, "  15 rows, stride 1") ADD(slim, "  12 rows, stride 2") ADD(wide, "  18 rows, stride 2")
    void *r = rows_build(d.p.data(), n), *a = atlas_build(d.p.data(), n);
    engines.push_back({"gen3 shared rows", [r](const Point& q, uint32_t* o) { rows_nearest(r, q, o); }, 0, {}, {}, {}});
    engines.push_back({"gen2 atlas", [a](const Point& q, uint32_t* o) { atlas_nearest(a, q, o); }, 0, {}, {}, {}});
    engines.push_back({"nanoflann, leaf 16", [&](const Point& q, uint32_t* o) { tree.get({q, INFINITY, {}}, o); }, 0, {}, {}, {}});
    for (int pass = 0; pass < passes; pass++) {
        vector<Point> q; vector<array<uint32_t, 10>> truth(warm + timed);
        for (auto& t : truth) q.push_back(origin4(rng, mode, 0)), tree.get({q.back(), INFINITY, {}}, t.data());
        for (size_t j = 0; j < engines.size(); j++) {
            Engine& e = engines[(j + size_t(pass)) % engines.size()]; vector<double> t;
            for (size_t i = 0; i < q.size(); i++) {
                array<uint32_t, 10> o; auto s = Clock4::now(); e.get(q[i], o.data()); double ns = chrono::duration<double, std::nano>(Clock4::now() - s).count();
                if (i >= warm) t.push_back(ns);
                if (o != truth[i] && !(d.scan({q[i], INFINITY, {}}) == vector<uint32_t>(o.begin(), o.end()))) { printf("WRONG %s\n", e.name); return 1; }
            }
            e.mean.push_back(accumulate(t.begin(), t.end(), 0.) / double(timed)); sort(t.begin(), t.end()); e.p50.push_back(t[timed / 2]); e.p99.push_back(t[timed * 99 / 100]);
        }
    }
    auto mid = [](vector<double> v) { sort(v.begin(), v.end()); return v[v.size() / 2]; };
    for (auto& e : engines) printf("%-7s %8zu %-30s p50 %5.0f  p99 %5.0f  mean %6.1f  %s%.1f\n", shape.c_str(), n, e.name, mid(e.p50), mid(e.p99), mid(e.mean), e.bytes ? "B/point " : "", e.bytes);
    fflush(stdout); _Exit(0); // the old engines have nothing to tell on the way out
}
