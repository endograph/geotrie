// Earth: the shared core::Tree<3> against the Generation 4 tree it came from,
// on unit-sphere points. Usage: earth N SEED [cells]
// "cells" adds Generation 4 with its cell lists, for context (slow build).
#include "../gen4/opus/engine.h"
#include "../core/tree.h"
#include "../core/shapes.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <random>
#include <string>
using Clock = std::chrono::steady_clock; using P3 = core::Point<3>;
static Point place(std::mt19937_64& rng, int mode, uint32_t id) { auto v = shapes::earth(rng, mode); return {v[0], v[1], v[2], id}; }
struct Query { Point q; P3 v; double r2; };
struct Entry { std::string name; double build; size_t bytes; std::function<void(const std::vector<Query>&, std::vector<float>&, std::vector<std::array<uint32_t, 11>>&)> pass; std::vector<float> best; std::vector<double> p50, p99; };
template <class F> auto timed(F f) { // one timing loop per engine, so calls inline alike
    return [f](const std::vector<Query>& qs, std::vector<float>& ns, std::vector<std::array<uint32_t, 11>>& got) {
        for (size_t i = 0; i < qs.size(); i++) { uint32_t* o = got[i].data(); auto s = Clock::now(); size_t n = f(qs[i], o); ns[i] = std::chrono::duration<float, std::nano>(Clock::now() - s).count(); for (size_t k = n; k < 10; k++) o[k] = ~0u; o[10] = uint32_t(n); }
    };
}
int main(int c, char** v) {
    size_t n = strtoull(v[1], nullptr, 10); uint32_t seed = uint32_t(atoi(v[2])); bool cells = c > 3;
    const char* kinds[] = {"nearest", "radius", "offroad"};
    for (int mode = 0; mode < 3; mode++) {
        std::mt19937_64 r(seed); std::vector<Point> p(n); for (size_t i = 0; i < n; i++) p[i] = place(r, mode, uint32_t(i)); // id = row, so ties agree
        std::vector<P3> flat(n); for (size_t i = 0; i < n; i++) flat[i] = {p[i].x, p[i].y, p[i].z};
        std::vector<g4::Tags> tags(n); std::vector<Entry> es;
        auto since = [](auto s) { return std::chrono::duration<double>(Clock::now() - s).count(); };
        auto old = [&](bool atlas) { near4::tuning.atlas = near4::tuning.termAtlas = atlas; auto s = Clock::now(); auto e = std::make_shared<near4::Engine>(p.data(), tags.data(), n); double t = since(s);
            es.push_back({atlas ? "gen4-cells" : "gen4-tree", t, e->bytes(), timed([e](const Query& q, uint32_t* o) { return e->search({q.q, q.r2, {}}, o); }), {}, {}, {}}); };
        auto fresh = [&] { auto s = Clock::now(); auto e = std::make_shared<core::Tree<3>>(flat.data(), n); double t = since(s);
            es.push_back({"core-tree", t, e->bytes(), timed([e](const Query& q, uint32_t* o) { return e->search(q.v, o, q.r2); }), {}, {}, {}}); };
        if (seed % 2) { fresh(); old(false); } else { old(false); fresh(); } // vary placement in memory
        if (cells) old(true);
        for (int kind = 0; kind < (mode == 2 ? 3 : 2); kind++) {
            std::vector<Query> qs(30000);
            for (auto& q : qs) { Point x = place(r, mode, 0); if (kind == 2) { double lat = std::asin(x.z) + .00025, lon = std::atan2(x.y, x.x); x = {std::cos(lat) * std::cos(lon), std::cos(lat) * std::sin(lon), std::sin(lat), 0}; }
                double d = std::pow(10., -6. + double(r() % 601) * .01); q = {x, {x.x, x.y, x.z}, kind == 1 ? d * d : INFINITY}; }
            std::vector<std::array<uint32_t, 11>> want(qs.size()), got(qs.size()); std::vector<float> ns(qs.size()); es[0].pass(qs, ns, want);
            for (size_t i = 0; i < qs.size(); i += qs.size() / 10) { near4::Top t; for (auto& x : p) { double d = dist2(x, qs[i].q); if (d <= qs[i].r2) t.add({d, x.id}); } bool ok = want[i][10] == uint32_t(t.n); for (int k = 0; k < t.n; k++) ok &= want[i][size_t(k)] == t.h[k].id; if (!ok) { puts("WRONG against scan"); return 1; } }
            for (auto& e : es) e.best.assign(qs.size(), INFINITY), e.p50.clear(), e.p99.clear();
            for (size_t pass = 0; pass < 6; pass++) for (size_t k = 0; k < es.size(); k++) {
                Entry& e = es[(k + pass) % es.size()]; e.pass(qs, ns, got); if (got != want) { printf("DISAGREE %s\n", e.name.c_str()); return 1; }
                for (size_t i = 0; i < ns.size(); i++) e.best[i] = std::min(e.best[i], ns[i]); std::sort(ns.begin(), ns.end()); e.p50.push_back(ns[ns.size() / 2]); e.p99.push_back(ns[ns.size() * 99 / 100]);
            }
            for (auto& e : es) { auto& b = e.best; double mean = 0; for (float x : b) mean += x; std::sort(b.begin(), b.end()); std::sort(e.p50.begin(), e.p50.end()); std::sort(e.p99.begin(), e.p99.end());
                printf("%s,%zu,%u,%s,%s,%.0f,%.0f,%.0f,%.0f,%.0f,%.1f,%.2f\n", shapes::earthNames[mode], n, seed, kinds[kind], e.name.c_str(), b[b.size() / 2], b[b.size() * 99 / 100], mean / double(b.size()), e.p50[3], e.p99[3], double(e.bytes) / double(n), e.build); }
            fflush(stdout);
        }
    }
}
