// Nearest ten on real points: earth::Places, its tree alone, and nanoflann with one
// tree per label. Single calls, kinds interleaved, 2000 warm-up and 10000 timed each.
// Usage: real PREFIX places|streets SEED...   reads the files written by osm.cpp
#include "places.h"
#include "names.h"
#include "nanoflann.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <random>
using Clock = std::chrono::steady_clock; using earth::Spot; using Ids = std::array<uint32_t, 10>;
struct Data { std::vector<Spot> spots; std::vector<std::array<double, 2>> at; std::vector<uint32_t> labels, start{0}; earth::Names names; };
static void load(const std::string& file, Data& d) {
    std::ifstream in(file); std::string l; if (!in) { perror(file.c_str()); exit(1); }
    while (std::getline(in, l)) {
        char* e; double a = strtod(l.c_str(), &e), b = strtod(e, &e); d.at.push_back({a, b}); d.spots.push_back(earth::spot(a, b)); if (*e == '\t') e++;
        for (std::string_view s(e); !s.empty();) { size_t k = s.find(','); d.labels.push_back(d.names.add(s.substr(0, k))); s = k == s.npos ? std::string_view{} : s.substr(k + 1); } d.start.push_back(uint32_t(d.labels.size()));
    }
}
struct Cloud { const std::vector<Spot>& p; size_t kdtree_get_point_count() const { return p.size(); } double kdtree_get_pt(size_t i, size_t a) const { return p[i][a]; } template <class B> bool kdtree_get_bbox(B&) const { return false; } };
struct Nano { // the reference
    using KD = nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<double, Cloud>, Cloud, 3>;
    struct Part { std::vector<Spot> p; std::vector<uint32_t> row; Cloud cloud{p}; std::unique_ptr<KD> kd; }; std::vector<Part> part; Cloud cloud; KD all;
    Nano(const Data& d, size_t leaf) : part(d.names.size()), cloud{d.spots}, all(3, cloud, nanoflann::KDTreeSingleIndexAdaptorParams(leaf)) {
        for (size_t i = 0; i < d.spots.size(); i++) for (uint32_t k = d.start[i]; k < d.start[i + 1]; k++) { auto& x = part[d.labels[k]]; if (x.row.empty() || x.row.back() != i) x.p.push_back(d.spots[i]), x.row.push_back(uint32_t(i)); }
        for (auto& x : part) x.kd = std::make_unique<KD>(3, x.cloud, nanoflann::KDTreeSingleIndexAdaptorParams(leaf));
    }
    size_t bytes() { size_t b = all.usedMemory(all); for (auto& x : part) b += sizeof x + sizeof(KD) + x.kd->usedMemory(*x.kd) + x.p.capacity() * sizeof(Spot) + x.row.capacity() * 4; return b; }
    size_t search(const Spot& q, uint32_t label, double r2, uint32_t* out) const {
        double d[10]; if (label != earth::none && label >= part.size()) return 0; const Part* x = label == earth::none ? nullptr : &part[label]; const KD& t = x ? *x->kd : all;
        size_t n = r2 == INFINITY ? t.knnSearch(q.data(), 10, out, d) : t.rknnSearch(q.data(), 10, out, d, std::nextafter(r2, INFINITY)); if (x) for (size_t i = 0; i < n; i++) out[i] = x->row[out[i]]; return n;
    }
};
int main(int c, char** v) {
    if (c < 4) return 2; const std::string prefix = v[1], set = v[2]; const bool streets = set == "streets"; Data d, other; load(prefix + "-" + set + ".tsv", d); load(prefix + (streets ? "-places.tsv" : "-streets.tsv"), other);
    const size_t n = d.spots.size(); double lo[2] = {90, 180}, hi[2] = {-90, -180}; for (auto& x : (streets ? d : other).at) for (int a : {0, 1}) lo[a] = std::min(lo[a], x[size_t(a)]), hi[a] = std::max(hi[a], x[size_t(a)]);
    struct Engine { std::string name; double build; size_t bytes; std::function<size_t(const Spot&, uint32_t, double, uint32_t*)> f; }; std::vector<Engine> es; std::shared_ptr<earth::Places> cells;
    auto add = [&](std::string name, auto make, auto size, auto f) { auto s = Clock::now(); auto e = make(); double t = std::chrono::duration<double>(Clock::now() - s).count(); es.push_back({name, t, size(*e), [e, f](const Spot& q, uint32_t l, double r, uint32_t* o) { return f(*e, q, l, r, o); }}); return e; };
    auto ours = [](const earth::Places& e, const Spot& q, uint32_t l, double r, uint32_t* o) { return l == earth::none ? e.search(q, o, r) : e.searchLabel(q, l, o, r); }; auto bytes = [](auto& e) { return e.bytes(); };
    cells = add("cells", [&] { return std::make_shared<earth::Places>(d.spots.data(), n, d.labels.data(), d.start.data()); }, bytes, ours);
    earth::Plan bare; bare.cells = false; add("tree", [&] { return std::make_shared<earth::Places>(d.spots.data(), n, d.labels.data(), d.start.data(), bare); }, bytes, ours);
    for (size_t leaf : {8, 16, 32, 64}) add("nano" + std::to_string(leaf), [&] { return std::make_shared<Nano>(d, leaf); }, bytes, [](const Nano& e, const Spot& q, uint32_t l, double r, uint32_t* o) { return e.search(q, l, r, o); });
    fprintf(stderr, "%s: %zu points, %zu labels, %.2f per point\n", set.c_str(), n, d.names.size(), double(d.labels.size()) / double(n));
    // Origins: about 15 m from a street vertex or a place, or anywhere in the map.
    const char* kinds[] = {"by-street", "by-place", "anywhere", "within-200m", streets ? "residential" : "cafe", streets ? "same-street" : "same-label", streets ? "any-street" : "any-label"};
    const uint32_t common = d.names.find(streets ? "highway=residential" : "amenity=cafe"); const Data &ways = streets ? d : other, &shops = streets ? other : d;
    puts("set,n,seed,query,engine,p50_ns,p99_ns,p999_ns,bytes_per_point,build_s,record_pct,compared_pct,tree_pct");
    for (int a = 3; a < c; a++) {
        std::mt19937_64 r(strtoull(v[a], nullptr, 10)); std::normal_distribution<double> g; auto u = [&] { return std::generate_canonical<double, 53>(r); };
        auto by = [&](const Data& s, size_t i) { double m = 15 / 111195., k = std::cos(s.at[i][0] * M_PI / 180); return earth::spot(s.at[i][0] + m * g(r), s.at[i][1] + m * g(r) / k); };
        auto label = [&](size_t i) { uint32_t x = d.start[i], y = d.start[i + 1]; return d.labels[streets ? y - 1 : x + r() % (y - x)]; }; // a street's name if it has one
        struct Ask { Spot q; uint32_t label; double r2; int kind; }; std::vector<Ask> q;
        for (int i = 0; i < 12000; i++) for (int k = 0; k < 7; k++) {
            size_t w = r() % ways.spots.size(), s = r() % shops.spots.size(), mine = r() % n; Ask x{by(ways, w), earth::none, INFINITY, k};
            if (k == 1) x.q = by(shops, s); if (k == 2) x.q = earth::spot(lo[0] + (hi[0] - lo[0]) * u(), lo[1] + (hi[1] - lo[1]) * u()); if (k == 3) x.r2 = earth::chord2(200);
            if (k == 4) x.label = common; if (k == 5) x.q = by(d, mine), x.label = label(mine); if (k == 6) x.label = label(mine); q.push_back(x);
        }
        std::shuffle(q.begin(), q.end(), r); std::vector<Ids> want(q.size()); std::vector<uint32_t> count(q.size());
        for (size_t i = 0; i < q.size(); i++) { // ours must agree with a scan now and then, and with each other always
            want[i].fill(~0u); count[i] = uint32_t(es[1].f(q[i].q, q[i].label, q[i].r2, want[i].data())); if (i % (n > 500000 ? 400 : 60)) continue;
            core::Top t; for (size_t j = 0; j < n; j++) { double e = core::dist2<3>(d.spots[j], q[i].q); if (e <= q[i].r2 && (t.n < 10 || e <= t.worst()) && (q[i].label == earth::none || std::find(d.labels.begin() + d.start[j], d.labels.begin() + d.start[j + 1], q[i].label) != d.labels.begin() + d.start[j + 1])) t.add({e, uint32_t(j)}); }
            bool ok = count[i] == uint32_t(t.n); for (int k = 0; k < t.n; k++) ok &= want[i][size_t(k)] == t.h[k].id; if (!ok) { puts("WRONG against scan"); return 1; }
        }
        double path[7][3] = {}; for (auto& x : q) { uint32_t l = x.label; path[x.kind][cells->path(x.q, l == earth::none ? nullptr : &l)] += 100 / 12000.; }
        for (size_t e = 0; e < es.size(); e++) { // nanoflann may order exact ties differently
            auto& E = es[(e + size_t(a)) % es.size()]; std::vector<float> t[7]; int seen[7] = {};
            for (size_t i = 0; i < q.size(); i++) {
                Ids o; o.fill(~0u); auto s = Clock::now(); size_t m = E.f(q[i].q, q[i].label, q[i].r2, o.data()); float ns = std::chrono::duration<float, std::nano>(Clock::now() - s).count(); if (++seen[q[i].kind] > 2000) t[q[i].kind].push_back(ns);
                if (m != count[i] || !std::equal(o.begin(), o.begin() + m, want[i].begin())) { bool tie = E.name[0] == 'n' && m == count[i]; for (size_t k = 0; tie && k < m; k++) tie = core::dist2<3>(d.spots[o[k]], q[i].q) == core::dist2<3>(d.spots[want[i][k]], q[i].q); if (!tie) { // settle it with a full scan and show both answers
                    std::vector<std::pair<double, uint32_t>> all; for (size_t j = 0; j < n; j++) { double x = core::dist2<3>(d.spots[j], q[i].q); if (x <= q[i].r2 && (q[i].label == earth::none || std::find(d.labels.begin() + d.start[j], d.labels.begin() + d.start[j + 1], q[i].label) != d.labels.begin() + d.start[j + 1])) all.push_back({x, uint32_t(j)}); } std::sort(all.begin(), all.end());
                    fprintf(stderr, "DISAGREE %s %s ask %zu: found %zu, tree %u, scan %zu, r2 %.17g, q %.17g %.17g %.17g\n", E.name.c_str(), kinds[q[i].kind], i, m, count[i], all.size(), q[i].r2, q[i].q[0], q[i].q[1], q[i].q[2]);
                    for (size_t k = 0; k < 10; k++) { fprintf(stderr, "  %zu:", k); for (uint32_t x : {o[k], want[i][k], k < all.size() ? all[k].second : ~0u}) { if (x < n) fprintf(stderr, "  %u %.17g", x, core::dist2<3>(d.spots[x], q[i].q)); else fprintf(stderr, "  -"); } fputc('\n', stderr); }
                    return 1; } }
            }
            for (int k = 0; k < 7; k++) { auto& x = t[k]; std::sort(x.begin(), x.end()); printf("%s,%zu,%s,%s,%s,%.0f,%.0f,%.0f,%.1f,%.2f", set.c_str(), n, v[a], kinds[k], E.name.c_str(), x[x.size() / 2], x[x.size() * 99 / 100], x[x.size() * 999 / 1000], double(E.bytes) / double(n), E.build); if (E.name == "cells") printf(",%.2f,%.2f,%.2f\n", path[k][0], path[k][1], path[k][2]); else puts(",,,"); }
            fflush(stdout);
        }
    }
}
