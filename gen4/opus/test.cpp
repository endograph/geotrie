// Adversarial exactness against exhaustive (dist2, id) ranking, for every kind of
// query, plus a white-box audit of the single-precision error bounds.
// Usage: test SHARD [LEAST [MOST]]   sizes of the point sets to cover
#include "engine.h"
#include <array>
#include <random>
#include <set>
#include <string>
using namespace std; using namespace g4;
static mt19937_64 rng;
static double u() { return generate_canonical<double, 53>(rng); }
static double g() { static normal_distribution<double> d; return d(rng); }
static Point ll(double a, double b) { return {cos(a) * cos(b), cos(a) * sin(b), sin(a), 0}; }
static Point any() { return ll(asin(2 * u() - 1), 6.283185307179586 * u()); }
static Point near(Point p, double r) { p.x += r * g(); p.y += r * g(); p.z += r * g(); double s = sqrt(p.x * p.x + p.y * p.y + p.z * p.z); return {p.x / s, p.y / s, p.z / s, 0}; }
static size_t asked, fromRecord, fromTree, refined, sets[4]; static long double worstKey, worstTree; static double slowest;

// How much of the allowed error do the approximate keys use?
static void auditAtlas(const near4::Engine& e, const near4::Atlas& a, const Point& q) {
    auto w = near4::locate(q); uint32_t l = a.find(w); if (l == near4::none) { fromTree++; return; } fromRecord++;
    uint32_t o[10]; refined += a.fast(l, w, INFINITY, o) < 0;
    const uint8_t* r = a.lines + size_t(l) * near4::lineBytes; near4::Head h = near4::Atlas::head(r); float32x4_t d4[near4::Rs]; float d[near4::maxList];
    float scale = near4::Atlas::distances(r, h, w.st, d4); memcpy(d, d4, sizeof d); set<uint32_t> seen;
    for (uint32_t i = 0; i < near4::Atlas::linesOf(h) * near4::perLine; i++) {
        uint32_t id; memcpy(&id, r + near4::Atlas::idAt(near4::tables.slot[i]), 4); if (!seen.insert(id).second) { puts("FAIL repeated candidate"); exit(1); }
        const Point& p = e.rows.find(id); long double x = (long double)p.x - q.x, y = (long double)p.y - q.y, z = (long double)p.z - q.z;
        // Ordering is safe while each root key errs by less than a quarter of errLinear,
        // beyond the part of errRel not spent on slot bits.
        long double root = sqrtl((x * x + y * y + z * z) * (long double)scale), allowed = near4::errLinear / 4 + 0x1p-20L * root;
        worstKey = max(worstKey, fabsl(sqrtl((long double)d[i]) - root) / allowed);
    }
}
static void auditLeaf(const near4::Engine& e, const Point& q) {
    if (e.n < 65) return; // strips may end in a short leaf
    const near4::Leaf& l = e.everything.leaves[rng() % max<size_t>(1, e.n / 16)]; float32x4_t d4[4], e4[4]; near4::Tree::measure(l, q, d4, e4); float d[16], b[16]; memcpy(d, d4, 64); memcpy(b, e4, 64);
    for (int i = 0; i < l.count; i++) { const Point& p = e.rows.find(l.id[i]); long double x = (long double)p.x - q.x, y = (long double)p.y - q.y, z = (long double)p.z - q.z; worstTree = max(worstTree, fabsl(d[i] - (x * x + y * y + z * z)) / (long double)b[i]); }
}
static bool check(const string& name, vector<Point> p, const vector<Point>& centers) {
    static uint32_t salt = 0; ++salt; size_t n = p.size();
    for (size_t i = 0; i < n; i++) p[i].id = uint32_t(i * 2654435761u + salt * 977u); // a bijection
    p[0].id = p[0].id ? p[0].id : 0; shuffle(p.begin(), p.end(), rng);
    // Tokens: everywhere, half, an eighth or so, sets of chosen sizes around the
    // storage limits, a local one, unique ones, long ones that differ in the middle.
    vector<string> pool; auto name2 = [&](string s) { pool.push_back(s); return pool.size() - 1; };
    size_t all = name2("a"), half = name2("half"), eighth = name2("eighth"), local = name2("localterm"), sixteen = name2("exactlysixteen16"), seventeen = name2("exactlysixteen167");
    string longA = "averylongtokenwithx" + string(40, 'q') + "tail", longB = longA; longB[30] = 'r'; size_t la = name2(longA), lb = name2(longB);
    vector<pair<size_t, size_t>> sized; for (size_t c : {1, 2, 3, 12, 13, 16, 17, 24, 25, 32, 33, 48, 64, 65, 80, 256, 257, 300}) if (c < n) sized.push_back({c, name2("size" + to_string(c))});
    vector<array<size_t, 3>> tag(n); Point home = p[rng() % n]; double reach = dist2(home, p[rng() % n]); size_t uniques = pool.size(); for (size_t i = 0; i < min<size_t>(n, 500); i++) name2("u" + to_string(i * 7919));
    vector<vector<size_t>> has(3); int style = int(rng() % 3);
    for (size_t i = 0; i < n; i++) {
        size_t c = i < 500 ? uniques + i : rng() % 2 ? sixteen : seventeen; if (style == 1 && i >= 500) c = all;
        tag[i] = {all, rng() % 2 ? half : rng() % 4 ? c : eighth, dist2(home, p[i]) <= reach ? local : rng() % 2 ? la : lb}; if (style == 2 && rng() % 3 == 0) tag[i][0] = tag[i][1];
    }
    for (auto [c, t] : sized) { size_t at = rng() % n; bool packed = rng() % 2; for (size_t k = 0; k < c; k++) tag[packed ? (at + k) % n : (at + k * (n / c)) % n][1] = t; }
    vector<string> storage = pool; vector<Tags> tags(n); for (size_t i = 0; i < n; i++) for (int j = 0; j < 3; j++) tags[i].words[j] = storage[tag[i][size_t(j)]];
    auto& tune = near4::tuning; tune = {}; tune.bytesPerPoint = rng() % 3 ? 126 : 600; tune.masks = rng() % 4; tune.atlas = rng() % 8; if (tune.bytesPerPoint == 600 && rng() % 2) tune.masks = true;
    void* s = create(p.data(), tags.data(), n); auto& e = *static_cast<near4::Engine*>(s); slowest = max(slowest, e.seconds); sets[e.all.dir ? min<size_t>(3, e.atlases.size()) : 0]++;
    vector<pair<double, size_t>> order(n); vector<size_t> terms; for (size_t t = 0; t < uniques; t++) terms.push_back(t);
    for (auto& c : centers) {
        for (size_t i = 0; i < n; i++) order[i] = {dist2(c, p[i]), i};
        sort(order.begin(), order.end(), [&](auto& x, auto& y) { return x.first < y.first || (x.first == y.first && p[x.second].id < p[y.second].id); });
        if (e.all.dir) { auditAtlas(e, e.atlases[rng() % e.atlases.size()], c); } auditLeaf(e, c);
        for (int k = 0; k < 14; k++) {
            string term = k < 4 ? "" : k < 12 ? pool[terms[rng() % terms.size()]] : k == 12 ? pool[rng() % pool.size()] : array<string, 5>{"missing", "size", "averylongtokenwithx", "exactlysixteen1", "b"}[rng() % 5];
            double d = order[min<size_t>(n - 1, rng() % (rng() % 2 ? 12 : n))].first, r = INFINITY;
            switch (k ? rng() % 9 : 9) { case 0: r = 0; break; case 1: case 2: r = d; break; case 3: r = nextafter(d, 0.); break; case 4: r = nextafter(d, 9.); break; case 5: r = pow(10., -14 * u()); break; case 6: r = rng() % 2 ? 4 : 5e-324; break; case 7: r = rng() % 2 ? 1e300 : DBL_MAX; break; }
            if (rng() % 400 == 0) r = rng() % 2 ? -1. : NAN;
            uint32_t want[10], out[11]; size_t m = 0; out[10] = 0xabcdef01u;
            for (auto& [v, i] : order) { if (m == 10 || !(v <= r)) break; if (term.empty() || any_of(tags[i].words, tags[i].words + 3, [&](Token w) { return w == term; })) want[m++] = p[i].id; }
            string transient = term; size_t got = search(s, {{c.x, c.y, c.z, uint32_t(rng())}, r, transient}, out); asked++;
            if (got != m || !equal(out, out + got, want) || out[10] != 0xabcdef01u) { printf("FAIL %s n=%zu term '%s' r2=%.17g got %zu want %zu\n", name.c_str(), n, term.c_str(), r, got, m);
                if (getenv("SHOW")) for (size_t z = 0; z < m; z++) printf("  want %u %.17g got %u %.17g\n", want[z], dist2(e.rows.find(want[z]), c), out[z], dist2(e.rows.find(out[z]), c));
                return false; }
        }
    }
    release(s); return true;
}
template <int R> static bool network() { // every 0-1 input, 128 at a time
    using namespace near4; for (u32 x = 0; x < 1u << R; x += 1) { V k[R]; for (int i = 0; i < R; i++) k[i] = vdupq_n_u32(x >> i & 1); columns<R>(k); for (int i = 1; i < R; i++) if (vgetq_lane_u32(k[i - 1], 0) > vgetq_lane_u32(k[i], 0)) return false; }
    return true;
}
static bool selection() {
    using namespace near4; for (int t = 0; t < 30000; t++) { alignas(16) u32 k[maxList], s[12]; V v[Rs], o[3]; for (int i = 0; i < maxList; i++) k[i] = (u32(rng() >> (t % 3 ? 32 : 55)) & ~laneMask) | u32(i); for (int i = 0; i < Rs; i++) v[i] = vld1q_u32(k + 4 * i); smallest(v, o); for (int i = 0; i < 3; i++) vst1q_u32(s + 4 * i, o[i]); sort(k, k + maxList); if (!equal(s, s + 12, k)) return false; }
    return true;
}
int main(int argc, char** argv) {
    int shard = argc > 1 ? atoi(argv[1]) : 0; size_t least = argc > 2 ? size_t(atoi(argv[2])) : 0, most = argc > 3 ? size_t(atoi(argv[3])) : 1 << 30; rng.seed(uint64_t(shard) + 1);
    bool ok = network<6>() && network<12>() && network<15>() && selection(); if (!ok) puts("FAIL network");
    for (size_t n : {10, 11, 13, 17, 65, 129, 256, 300, 1000, 4000, 20000}) { if (n < least || n > most) continue;
        auto origins = [&](const vector<Point>& p, double r) {
            vector<Point> q = {{0,0,1,0},{0,0,-1,0},{1,0,0,0},{-1,0,0,0},{0,1,0,0},{0,-1,0,0}}; double s = sqrt(.5), t = sqrt(1 / 3.);
            for (int a = -1; a < 2; a += 2) for (int b = -1; b < 2; b += 2) { q.push_back({a * s, b * s, 0, 0}); q.push_back({0, a * s, b * s, 0}); q.push_back({a * t, b * t, t, 0}); q.push_back({a * t, b * t, -t, 0}); }
            for (int i = 0; i < 16; i++) { auto& x = p[rng() % p.size()]; q.push_back(x); q.push_back(near(x, r)); q.push_back(near(x, r * 30)); q.push_back(any()); }
            for (int i = 0; i < 24; i++) { auto w = near4::locate(i % 3 ? p[rng() % p.size()] : any()); int d = 2 + int(rng() % 44); // corners and edges of cells
                auto c = near4::AtlasBuilder::rect({w.face, d / 2 + d % 3, d / 2, w.a >> (32 - d / 2 - d % 3), w.b >> (32 - d / 2)}); int j = int(rng() % 9);
                double a = j % 3 == 0 ? c.a0 : j % 3 == 1 ? c.a1 : (c.a0 + c.a1) / 2, b = j / 3 == 0 ? c.b0 : j / 3 == 1 ? c.b1 : (c.b0 + c.b1) / 2, m = 1 - a * a - b * b; if (m > max(a * a, b * b)) q.push_back(near4::AtlasBuilder::lift(w.face, a, b, sqrt(m))); }
            return q; };
        auto run = [&](const string& name, auto f, double r) { if (!ok) return; vector<Point> p; while (p.size() < n) p.push_back(f()); ok = check(name, p, origins(p, r)); };
        run("uniform", any, 1 / sqrt(double(n)));
        for (double r : {1e-2, 1e-4, 1e-6, 1e-8, 1e-11, 1e-15}) { Point c = any(); run("cluster", [&] { return near(c, r); }, r); run("cluster and background", [&] { return u() < .5 ? near(c, r) : any(); }, r); }
        Point e = near({sqrt(.5), sqrt(.5), 0, 0}, 1e-4); run("face edge", [&] { return near(e, 1e-4); }, 1e-4);
        vector<Point> towns; for (int i = 0; i < 12; i++) towns.push_back(any()); run("towns", [&] { return u() < .9 ? near(towns[rng() % 12], 1e-3) : any(); }, 1e-3);
        run("poles", [&] { return near({0, 0, u() < .5 ? 1. : -1., 0}, 1e-5); }, 1e-5);
        run("date line", [&] { return ll(1e-3 * g(), 3.141592653589793 + 1e-3 * g()); }, 1e-4);
        run("circle about pole", [&] { return ll(1.2, 6.283185307179586 * u()); }, 1e-3);
        run("lattice", [&] { return ll(int(u() * 40) * .01, int(u() * 40) * .01); }, 1e-3);
        run("fine lattice", [&] { return ll(.6 + int(u() * 60) * 1e-6, int(u() * 60) * 1e-6); }, 1e-7);
        Point c = any(); run("one site", [&] { return c; }, 1e-3);
        vector<Point> sites; for (int i = 0; i < 40; i++) sites.push_back(any()); run("few sites", [&] { return sites[rng() % 40]; }, 1e-3); run("half duplicated", [&] { return u() < .5 ? sites[rng() % 40] : any(); }, 1e-3);
        run("roads", [&] { return ll((int(u() * 20) - 10) * .03 + .000003 * g(), 3.1 + .4 * u()); }, 1e-4);
        run("antipodes", [&] { Point a = near(sites[0], 1e-4); return u() < .5 ? a : Point{-a.x, -a.y, -a.z, 0}; }, 1e-4);
    }
    if (worstKey >= 1 || worstTree >= 1) ok = false, puts("FAIL error bound");
    printf("shard %d sizes %zu-%zu %s: %zu queries; audited %zu records, %.2f%% refined, %zu open; error used: records %.0f%%, leaves %.0f%%; indexes with 0/1/2/3+ atlases %zu/%zu/%zu/%zu; slowest build %.2fs\n", shard, least, most, ok ? "PASS" : "FAILED", asked, fromRecord, 100. * double(refined) / double(max<size_t>(1, fromRecord)), fromTree, double(100 * worstKey), double(100 * worstTree), sets[0], sets[1], sets[2], sets[3], slowest);
    return !ok;
}
