// Adversarial exactness of earth::Places against exhaustive ranking, and an audit of
// the single-precision error in cell records. Ported from gen4/opus/test.cpp.
// Usage: test SEED [LEAST MOST [PART PARTS]]   sizes of the point sets to cover, and
// which share of the shapes
#include "places.h"
#include "names.h"
#include <map>
#include <array>
#include <cstdio>
#include <random>
#include <set>
#include <string>
using namespace std; using namespace earth;
static mt19937_64 rng; static double u() { return generate_canonical<double, 53>(rng); } static double g() { static normal_distribution<double> d; return d(rng); }
static Spot ll(double a, double b) { return {cos(a) * cos(b), cos(a) * sin(b), sin(a)}; }
static Spot any() { return ll(asin(2 * u() - 1), 2 * M_PI * u()); }
static Spot close(Spot p, double r) { double s = 0; for (double& v : p) v += r * g(), s += v * v; for (double& v : p) v /= sqrt(s); return p; }
static size_t asked, paths[3], labelPaths[3]; static long double worst;

static void audit(const Atlas& a, const vector<Spot>& p, const Spot& q) { // how much of the allowed error do keys use?
    auto w = locate(q.data()); u32 l = a.find(w); if (l == none) return;
    const u8* r = a.lines + size_t(l) * lineBytes; Head h = Atlas::head(r); float32x4_t d4[Rs]; float d[maxList]; float scale = Atlas::distances(r, h, w.st, d4); memcpy(d, d4, sizeof d); set<u32> seen;
    for (u32 i = 0; i < Atlas::linesOf(h) * perLine; i++) {
        u32 id; memcpy(&id, r + Atlas::idAt(tables.slot[i]), 4); if (!seen.insert(id).second) { puts("FAIL repeated candidate"); exit(1); }
        long double s = 0; for (size_t k = 0; k < 3; k++) { long double v = (long double)p[id][k] - q[k]; s += v * v; }
        long double root = sqrtl(s * (long double)scale); worst = max(worst, fabsl(sqrtl((long double)d[i]) - root) / (errLinear / 4 + 0x1p-20L * root));
    }
}
static void check(const string& name, const vector<Spot>& p, const vector<Spot>& origins) {
    size_t n = p.size(); vector<u32> start{0}, label; Spot home = p[rng() % n]; double reach = core::dist2<3>(home, p[rng() % n]);
    for (auto& x : p) { // 0 everywhere, 1 half, 2 an eighth, 3 regional, then ever rarer
        if (rng() % 64) label.push_back(0); if (rng() % 2) label.push_back(1); if (rng() % 8 == 0) label.push_back(2), label.push_back(2);
        if (core::dist2<3>(home, x) <= reach) label.push_back(3); for (u32 k = 1; k < 11; k++) if (rng() >> (64 - k) == 0) label.push_back(3 + k); start.push_back(u32(label.size()));
    }
    Plan plan; plan.bytesPerPlace = (rng() % 3 ? 126 : 600) + (rng() % 4 ? 4e5 / double(n) : 0); // small sets need room for whole pages
    plan.cells = rng() % 8; plan.labelCells = rng() % 4; plan.share = rng() % 2 ? .125 : .02; plan.common = rng() % 2 ? 1000 : 1; plan.eachLabel = rng() % 2 ? 60 : 15; plan.each = rng() % 2 ? 70 : 30; plan.worth = rng() % 2 ? .0002 : rng() % 2 ? .02 : 0;
    Places e(p.data(), n, label.data(), start.data(), plan); vector<pair<double, u32>> order(n);
    for (auto& c : origins) {
        for (u32 i = 0; i < n; i++) order[i] = {core::dist2<3>(p[i], c), i}; sort(order.begin(), order.end());
        paths[e.path(c)]++; u32 some = u32(rng() % 4); labelPaths[e.path(c, &some)]++;
        if (const Atlas* t = e.atlas(rng() % 2 ? nullptr : &some)) audit(*t, p, c);
        for (int k = 0; k < 12; k++) {
            bool labeled = k > 3; u32 l = u32(rng() % 15); double d = order[min<size_t>(n - 1, rng() % (rng() % 2 ? 12 : n))].first, r = INFINITY;
            switch (k ? rng() % 9 : 9) { case 0: r = 0; break; case 1: case 2: r = d; break; case 3: r = nextafter(d, 0.); break; case 4: r = nextafter(d, 9.); break; case 5: r = pow(10., -14 * u()); break; case 6: r = rng() % 2 ? 4 : 5e-324; break; case 7: r = rng() % 2 ? 1e300 : DBL_MAX; break; }
            if (rng() % 400 == 0) r = rng() % 2 ? -1. : NAN;
            u32 want[10], out[11]; size_t m = 0; out[10] = 0xabcdef01u;
            for (auto& [v, i] : order) { if (m == 10 || !(v <= r)) break; if (!labeled || find(label.begin() + start[i], label.begin() + start[i + 1], l) != label.begin() + start[i + 1]) want[m++] = i; }
            size_t got = labeled ? e.searchLabel(c, l, out, r) : e.search(c, out, r); asked++;
            if (got != m || !equal(out, out + got, want) || out[10] != 0xabcdef01u) { printf("FAIL %s n=%zu label %d r2=%.17g got %zu want %zu\n", name.c_str(), n, labeled ? int(l) : -1, r, got, m); exit(1); }
        }
    }
}
static void kernels() {
    for (u32 x = 0; x < 1u << Rs; x++) { V k[Rs]; for (int i = 0; i < Rs; i++) k[i] = vdupq_n_u32(x >> i & 1); columns<Rs>(k); for (int i = 1; i < Rs; i++) if (vgetq_lane_u32(k[i - 1], 0) > vgetq_lane_u32(k[i], 0)) { puts("FAIL network"); exit(1); } }
    for (int t = 0; t < 20000; t++) { alignas(16) u32 k[maxList], s[12]; V v[Rs], o[3]; for (int i = 0; i < maxList; i++) k[i] = (u32(rng() >> (t % 3 ? 32 : 55)) & ~laneMask) | u32(i); for (int i = 0; i < Rs; i++) v[i] = vld1q_u32(k + 4 * i); smallest(v, o); for (int i = 0; i < 3; i++) vst1q_u32(s + 4 * i, o[i]); sort(k, k + maxList); if (!equal(s, s + 12, k)) { puts("FAIL selection"); exit(1); } }
}
static void edges() { // the interface
    auto need = [](bool ok, const char* what) { if (!ok) { printf("FAIL %s\n", what); exit(1); } }; auto throws = [](auto f) { try { f(); } catch (const invalid_argument&) { return true; } return false; };
    need(spot(90, 12) == spot(90, -77) && spot(12, 180) == spot(12, -180), "poles and date line"); need(throws([] { spot(91, 0); }) && throws([] { spot(NAN, 0); }), "bad latitude");
    need(throws([] { Spot p{1, 1e-6, 0}; Places e(&p, 1); }), "place off the sphere"); need(fabs(chord2(radius * M_PI) - 4) < 1e-15 && chord2(0) == 0 && chord2(-1) < 0, "chord");
    Names names; map<string, u32> known; // every length, shared ends, NULs, and the same again
    for (int t = 0; t < 20000; t++) {
        string s(rng() % 40, 'a'); for (char& ch : s) if (rng() % 8 == 0) ch = char(rng() % 3); auto it = known.find(s); u32 want = it == known.end() ? Names::missing : it->second;
        need(names.find(s) == want, "name lookup"); if (rng() % 2) { u32 l = names.add(s); need(l == (want == Names::missing ? known.size() : want) && names.name(l) == s, "name numbering"); known[s] = l; }
    }
    need(names.size() == known.size(), "name count");
    vector<Spot> p; for (int i = 0; i < 5000; i++) { p.push_back(any()); need(onSphere(spot(180 * u() - 90, 360 * u() - 180)), "unit vectors"); } Places e(p.data(), p.size());
    for (int t = 0; t < 200; t++) { Spot q = any(); for (double& v : q) v *= t % 2 ? 1.5 : 1 + 1e-9; core::Top top; for (u32 i = 0; i < p.size(); i++) top.add({core::dist2<3>(p[i], q), i}); u32 o[10]; need(e.search(q, o) == 10, "count"); for (int k = 0; k < 10; k++) need(o[k] == top.h[k].id, "origin off the sphere"); }
}
int main(int c, char** v) {
    rng.seed(strtoull(v[1], nullptr, 10)); size_t least = c > 2 ? size_t(atoi(v[2])) : 0, most = c > 3 ? size_t(atoi(v[3])) : 1 << 30; int part = c > 5 ? atoi(v[4]) : 0, parts = c > 5 ? atoi(v[5]) : 1, turn = 0; kernels(); edges();
    for (size_t n : {1, 10, 11, 65, 129, 256, 300, 1000, 4000, 20000}) { if (n < least || n > most) continue;
        auto origins = [&](const vector<Spot>& p, double r) {
            vector<Spot> q = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}}; double s = sqrt(.5), t = sqrt(1 / 3.);
            for (int a = -1; a < 2; a += 2) for (int b = -1; b < 2; b += 2) { q.push_back({a * s, b * s, 0}); q.push_back({0, a * s, b * s}); q.push_back({a * t, b * t, t}); q.push_back({a * t, b * t, -t}); }
            for (int i = 0; i < 16; i++) { auto& x = p[rng() % p.size()]; q.push_back(x); q.push_back(close(x, r)); q.push_back(close(x, r * 30)); q.push_back(any()); }
            for (int i = 0; i < 24; i++) { Spot o = i % 3 ? p[rng() % p.size()] : any(); auto w = locate(o.data()); int d = 2 + int(rng() % 44); // corners and edges of cells
                auto k = AtlasBuilder::rect({w.face, d / 2 + d % 3, d / 2, w.a >> (32 - d / 2 - d % 3), w.b >> (32 - d / 2)}); int j = int(rng() % 9);
                double a = j % 3 == 0 ? k.a0 : j % 3 == 1 ? k.a1 : (k.a0 + k.a1) / 2, b = j / 3 == 0 ? k.b0 : j / 3 == 1 ? k.b1 : (k.b0 + k.b1) / 2, m = 1 - a * a - b * b; if (m > max(a * a, b * b)) { Site z = AtlasBuilder::lift(w.face, a, b, sqrt(m)); q.push_back({z.x, z.y, z.z}); } }
            return q; };
        auto run = [&](const string& name, auto f, double r) { if (turn++ % parts != part) return; vector<Spot> p; while (p.size() < n) p.push_back(f()); check(name, p, origins(p, r)); };
        run("uniform", any, 1 / sqrt(double(n)));
        for (double r : {1e-2, 1e-4, 1e-6, 1e-8, 1e-11, 1e-15}) { Spot o = any(); run("cluster", [&] { return close(o, r); }, r); run("cluster and background", [&] { return u() < .5 ? close(o, r) : any(); }, r); }
        Spot e = close({sqrt(.5), sqrt(.5), 0}, 1e-4); run("face edge", [&] { return close(e, 1e-4); }, 1e-4);
        vector<Spot> towns; for (int i = 0; i < 12; i++) towns.push_back(any()); run("towns", [&] { return u() < .9 ? close(towns[rng() % 12], 1e-3) : any(); }, 1e-3);
        run("poles", [&] { return close({0, 0, u() < .5 ? 1. : -1.}, 1e-5); }, 1e-5); run("date line", [&] { return ll(1e-3 * g(), M_PI + 1e-3 * g()); }, 1e-4); run("circle about pole", [&] { return ll(1.2, 2 * M_PI * u()); }, 1e-3);
        run("lattice", [&] { return ll(int(u() * 40) * .01, int(u() * 40) * .01); }, 1e-3); run("fine lattice", [&] { return ll(.6 + int(u() * 60) * 1e-6, int(u() * 60) * 1e-6); }, 1e-7);
        Spot o = any(); run("one site", [&] { return o; }, 1e-3); vector<Spot> sites; for (int i = 0; i < 40; i++) sites.push_back(any()); run("few sites", [&] { return sites[rng() % 40]; }, 1e-3); run("half duplicated", [&] { return u() < .5 ? sites[rng() % 40] : any(); }, 1e-3);
        run("roads", [&] { return ll((int(u() * 20) - 10) * .03 + .000003 * g(), 3.1 + .4 * u()); }, 1e-4); run("antipodes", [&] { Spot a = close(sites[0], 1e-4); return u() < .5 ? a : Spot{-a[0], -a[1], -a[2]}; }, 1e-4);
    }
    if (worst >= 1) { puts("FAIL error bound"); return 1; }
    printf("seed %s sizes %zu+: exact on %zu queries. records/compared/tree: any %zu/%zu/%zu, label %zu/%zu/%zu. error used %.0f%%\n", v[1], least, asked, paths[0], paths[1], paths[2], labelPaths[0], labelPaths[1], labelPaths[2], double(100 * worst));
}
