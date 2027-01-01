// Adversarial exactness test against exhaustive (dist2, id) ranking.
#include "entry.cpp"
#include <random>
#include <string>
#include <utility>
using namespace std;
static mt19937_64 rng;
static double u() { return generate_canonical<double, 53>(rng); }
static double g() { static normal_distribution<double> d; return d(rng); }
static Point ll(double a, double b) { return {cos(a) * cos(b), cos(a) * sin(b), sin(a), 0}; }
static Point any() { return ll(asin(2 * u() - 1), 6.283185307179586 * u()); }
static Point near(Point p, double r) {
    p.x += r * g(); p.y += r * g(); p.z += r * g();
    double s = sqrt(p.x * p.x + p.y * p.y + p.z * p.z); return {p.x / s, p.y / s, p.z / s, 0};
}
static double slowest; static string slowName;
static long double worst; // measured key error as a fraction of the certificate's allowance
static size_t asked, slow, kinds[4], stripFast, stripTree;
static bool check(const string& name, vector<Point> p, vector<Point> q) {
    static uint32_t salt = 0; ++salt;
    for (size_t i = 0; i < p.size(); i++) p[i].id = uint32_t(i * 2654435761u + salt * 977u); // a bijection
    shuffle(p.begin(), p.end(), rng);
    auto* ix = static_cast<atlas::Index*>(build(p.data(), p.size()));
    if (ix->seconds > slowest) slowest = ix->seconds, slowName = name + " n=" + to_string(p.size());
    for (auto& c : q) {
        atlas::Top t; for (auto& x : p) t.add({dist2(x, c), x.id});
        uint32_t out[10]; nearest(ix, c, out);
        auto w = atlas::locate(c);
        Prefix prefix{w.face,64,w.key};
        prefix.ancestors([&](Prefix cell) {
            auto [lo,hi]=cell.range();
            if (cell.depth==64 && (lo!=w.key || hi!=w.key)) throw logic_error("non-singleton leaf");
            if (w.key<lo || w.key>hi) throw logic_error("bad prefix range");
            if (cell.depth<64) {
                auto [left,right]=cell.child((w.key>>(63-cell.depth))&1).range();
                if (left>w.key || right<w.key) throw logic_error("bad child");
            }
        });
        uint32_t e = 0;
        if (ix->bands.active()) {
            uint32_t scratch[10];
            if (ix->bands.query(c,scratch)) ++stripFast;
            else ++stripTree;
        } else { e=ix->find(w); kinds[e>>30]++; }
        ++asked;
        if (e >> 30 == atlas::FAST) { uint32_t o[10];
            const uint8_t* r = ix->arena + size_t(e & atlas::lowbits) * 8; slow += !atlas::Index::fast(r, w.st, o);
            float32x4_t d4[atlas::Rows]; atlas::Index::distances(r, w.st, d4); float d[atlas::maxList]; memcpy(d, d4, sizeof d);
            auto* h = reinterpret_cast<const atlas::Head*>(r); uint32_t m = h->count & atlas::countMask;
            long double s = vgetq_lane_f64(w.st, 0), t = vgetq_lane_f64(w.st, 1), scale = (1 + s * s + t * t) / 4 * h->inverse * h->inverse;
            for (uint32_t i = 0; i < m; i++) {
                uint32_t id; memcpy(&id, r + sizeof *h + 6 * ((m + 3) & ~3u) + 4 * i, 4); auto& x = ix->row(id);
                long double a = (long double)x.x - c.x, b = (long double)x.y - c.y, g = (long double)x.z - c.z, key = (a * a + b * b + g * g) * scale;
                // Root-space error per side. A gap above 4 delta sqrt(e) separates keys.
                long double root = sqrtl(key), allowed = atlas::errLinear / 4 + (atlas::errRel - 0x1p-17f) / 4 * root;
                worst = max(worst, fabsl(sqrtl(d[i]) - root) / allowed);
            } }
        for (int i = 0; i < 10; i++) if (out[i] != t.h[i].id) {
            printf("FAIL %s n=%zu rank %d entry kind %u\n", name.c_str(), p.size(), i, e >> 30); return false; }
    }
    destroy(ix); return true;
}
int main(int argc, char** argv) {
    int shard = argc > 1 ? atoi(argv[1]) : 0, scale = argc > 2 ? atoi(argv[2]) : 1; size_t most = argc > 3 ? atoi(argv[3]) : 1 << 30; rng.seed(shard + 1);
    bool ok = true;
    { // selection kernel against a full sort, including ties in the key bits
        using namespace atlas;
        for (int t = 0; t < 200000 && ok; t++) {
            alignas(16) uint32_t k[4 * Rows], s[12]; V v[Rows], o[3];
            for (int i = 0; i < 4 * Rows; i++) k[i] = (uint32_t(rng() >> (t % 3 ? 32 : 55)) & ~laneMask) | i;
            for (int i = 0; i < Rows; i++) v[i] = vld1q_u32(k + 4 * i);
            smallest(v, o); for (int i = 0; i < 3; i++) vst1q_u32(s + 4 * i, o[i]);
            sort(k, k + 4 * Rows); ok = equal(s, s + 12, k);
        }
        if (!ok) puts("FAIL selection");
    }
    for (int round = 0; round < scale && ok; round++) for (size_t n : {10, 11, 13, 47, 65, 300, 2000, 12000, 30000}) {
        if (n > most) break;
        auto fill = [&](auto f) { vector<Point> v; while (v.size() < n) v.push_back(f()); return v; };
        auto origins = [&](const vector<Point>& p, double r) {
            vector<Point> q = {{0,0,1,0},{0,0,-1,0},{1,0,0,0},{-1,0,0,0},{0,1,0,0},{0,-1,0,0}};
            for (int a = -1; a < 2; a += 2) for (int b = -1; b < 2; b += 2) { double s = sqrt(.5), t = sqrt(1 / 3.);
                q.push_back({a * s, b * s, 0, 0}); q.push_back({0, a * s, b * s, 0}); q.push_back({b * s, 0, a * s, 0});
                q.push_back({a * t, b * t, t, 0}); q.push_back({a * t, b * t, -t, 0}); }
            for (int i = 0; i < 60; i++) { auto& x = p[rng() % p.size()]; q.push_back(x); q.push_back(near(x, r)); q.push_back(near(x, r * 30)); q.push_back(any()); }
            // Corners and edge midpoints of cells at random depths around the data.
            for (int i = 0; i < 60; i++) { auto w = atlas::locate(i % 3 ? p[rng() % p.size()] : any()); int d = 2 + int(rng() % 44);
                auto c = atlas::Builder::rect({w.face, d, w.key & ~(~0ull >> d)}); int j = int(rng() % 9); if (j == 4) j = 0;
                double a = j % 3 == 0 ? c.a0 : j % 3 == 1 ? c.a1 : (c.a0 + c.a1) / 2, b = j / 3 == 0 ? c.b0 : j / 3 == 1 ? c.b1 : (c.b0 + c.b1) / 2;
                double m = 1 - a * a - b * b; if (m > max(a * a, b * b)) q.push_back(atlas::Builder::lift(w.face, a, b, sqrt(m))); }
            return q;
        };
        auto run = [&](const string& name, auto f, double r) { if (ok) { auto p = fill(f); ok = check(name, p, origins(p, r)); } };
        run("uniform", any, 1 / sqrt(double(n)));
        for (double r : {1e-2, 1e-4, 1e-6, 1e-8, 1e-11, 1e-15}) {
            Point c = any(); run("cluster", [&] { return near(c, r); }, r);
            run("cluster+background", [&] { return u() < .5 ? near(c, r) : any(); }, r);
            Point e = near({sqrt(.5), sqrt(.5), 0, 0}, r); run("face edge cluster", [&] { return near(e, r); }, r);
        }
        run("poles", [&] { return near({0, 0, u() < .5 ? 1. : -1., 0}, 1e-5); }, 1e-5);
        run("seam", [&] { return ll(1e-3 * g(), 3.141592653589793 + 1e-3 * g()); }, 1e-4);
        run("circle about pole", [&] { return ll(1.2, 6.283185307179586 * u()); }, 1e-3);
        run("lattice", [&] { return ll(int(u() * 40) * .01, int(u() * 40) * .01); }, 1e-3);
        run("fine lattice", [&] { return ll(.6 + int(u() * 60) * 1e-6, int(u() * 60) * 1e-6); }, 1e-7);
        Point c = any(); run("one site", [&] { return c; }, 1e-3);
        vector<Point> sites; for (int i = 0; i < 40; i++) sites.push_back(any());
        run("few sites", [&] { return sites[rng() % 40]; }, 1e-3);
        run("half duplicated", [&] { return u() < .5 ? sites[rng() % 40] : any(); }, 1e-3);
        run("line", [&] { return ll(.3 + 1e-9 * g(), u()); }, 1e-5);
        run("meridian", [&] { return ll(3 * u() - 1.5, .7); }, 1e-3);
        run("antipodal pair", [&] { Point a = near(sites[0], 1e-4); return u() < .5 ? a : Point{-a.x, -a.y, -a.z, 0}; }, 1e-4);
    }
    for (int axis=0;axis<3;++axis) for (double sign:{-1.,1.}) {
        auto sample=[&](double a,double b){
            double v[3];
            v[axis]=sign*sqrt(1-a*a-b*b);
            v[(axis+1)%3]=a; v[(axis+2)%3]=b;
            return Point{v[0],v[1],v[2],0};
        };
        vector<Point> p,q;
        for (int i=0;i<6000;++i) {
            double y=.003*(i%3-1);
            p.push_back(i%197==1 ? p.back() : sample(.08*u()-.04,y+1e-5*g()));
            if (i<1000) {
                q.push_back(sample(.08*u()-.04,y+1e-5*g()));
                q.push_back(sample(.08*u()-.04,y+.0002));
                q.push_back(any());
                q.push_back(p.back());
            }
        }
        if (!check("slabs",p,q)) return 1;
    }
    printf("slabs certified %zu fallback %zu\n",stripFast,stripTree);
    if (!stripFast || !stripTree) return 1;
    if (worst >= 1) ok = false, puts("FAIL error bound");
    printf("shard %d %s: %zu queries, key error %.0f%% of allowance, fast %zu (%zu refined), exact %zu, tree %zu, slowest build %.2fs %s\n", shard, ok ? "PASS" : "FAILED", asked, double(100 * worst), kinds[1], slow, kinds[2], kinds[3], slowest, slowName.c_str());
    return !ok;
}
