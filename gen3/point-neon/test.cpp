// Adversarial exactness test for point-neon against exhaustive (dist2, id) ranking.
#include "entry.cpp"
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace std;

static mt19937_64 rng;
static double urand() { return generate_canonical<double, 53>(rng); }
static double grand() { static normal_distribution<double> d; return d(rng); }
static Point ll(double a, double b) { return {cos(a) * cos(b), cos(a) * sin(b), sin(a), 0}; }
static Point anyPt() { return ll(asin(2 * urand() - 1), 6.283185307179586 * urand()); }
static Point nearPt(Point p, double r) {
    p.x += r * grand(); p.y += r * grand(); p.z += r * grand();
    double s = sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
    return {p.x / s, p.y / s, p.z / s, 0};
}

static size_t totalAsked = 0, totalRefined = 0, kindCounts[4] = {};

template <int R>
static bool testNetwork() {
    using namespace pneon;
    constexpr u32 mask = (R > 8) ? 63u : 31u;
    for (int t = 0; t < 100000; t++) {
        alignas(16) u32 k[4 * R], s[12];
        V v[R], o[3];
        for (int i = 0; i < 4 * R; i++) {
            k[i] = (u32(rng() >> (t % 3 ? 32 : 55)) & ~mask) | u32(i);
        }
        for (int i = 0; i < R; i++) v[i] = vld1q_u32(k + 4 * i);
        smallest12<R>(v, o);
        for (int i = 0; i < 3; i++) vst1q_u32(s + 4 * i, o[i]);
        sort(k, k + 4 * R);
        if (!equal(s, s + 12, k)) {
            printf("FAIL network R=%d at iter %d\n", R, t);
            return false;
        }
    }
    return true;
}

static bool checkCase(const string& name, vector<Point> p, const vector<Point>& q) {
    static uint32_t salt = 0;
    ++salt;
    for (size_t i = 0; i < p.size(); i++) {
        p[i].id = uint32_t(i * 2654435761u + salt * 977u);
    }
    if (salt % 5 == 0 && p.size() >= 2) {
        p[0].id = 0;
        p[1].id = 0xffffffffu;
    }
    shuffle(p.begin(), p.end(), rng);

    auto* ix = static_cast<pneon::Index*>(build(p.data(), p.size()));
    for (auto& c : q) {
        pneon::Top top;
        for (auto& x : p) top.add({dist2(x, c), x.id});
        uint32_t out[10];
        nearest(ix, c, out);

        auto lk = pneon::locateKey(c);
        auto stxy = pneon::locateST(lk);
        uint32_t e = ix->find(lk.face, lk.key);
        uint32_t kind = (e >> 28) & 7u;
        kindCounts[kind]++;
        totalAsked++;

        if (kind <= pneon::LEAF_FAST64) {
            const uint8_t* r = ix->arena + size_t(e & pneon::kOffMask) * 16;
            uint32_t o[10];
            bool okFast = (kind == pneon::LEAF_FAST32)
                ? pneon::Index::fastTier<8>(r, stxy, o)
                : pneon::Index::fastTier<16>(r, stxy, o);
            totalRefined += !okFast;
        }

        for (int i = 0; i < 10; i++) {
            if (out[i] != top.h[i].id) {
                printf("FAIL %s n=%zu rank %d kind %u got=%u want=%u\n",
                       name.c_str(), p.size(), i, kind, out[i], top.h[i].id);
                destroy(ix);
                return false;
            }
        }
    }
    destroy(ix);
    return true;
}

int main(int argc, char** argv) {
    int seed = argc > 1 ? atoi(argv[1]) : 1;
    size_t maxN = argc > 2 ? size_t(atoi(argv[2])) : 12000;
    rng.seed(seed);

    bool ok = testNetwork<4>() && testNetwork<8>() && testNetwork<12>() && testNetwork<16>();
    if (!ok) return 1;

    for (size_t n : {10, 11, 16, 17, 32, 33, 48, 49, 65, 300, 2000, 12000}) {
        if (n > maxN || !ok) break;
        auto fill = [&](auto f) {
            vector<Point> v;
            v.reserve(n);
            while (v.size() < n) v.push_back(f());
            return v;
        };
        auto origins = [&](const vector<Point>& p, double r) {
            vector<Point> q = {{0,0,1,0},{0,0,-1,0},{1,0,0,0},{-1,0,0,0},{0,1,0,0},{0,-1,0,0}};
            for (int a = -1; a < 2; a += 2) for (int b = -1; b < 2; b += 2) {
                double s = sqrt(0.5), t = sqrt(1.0 / 3.0);
                q.push_back({a * s, b * s, 0, 0});
                q.push_back({0, a * s, b * s, 0});
                q.push_back({b * s, 0, a * s, 0});
                q.push_back({a * t, b * t, t, 0});
                q.push_back({a * t, b * t, -t, 0});
            }
            for (int i = 0; i < 40; i++) {
                auto& x = p[rng() % p.size()];
                q.push_back(x);
                q.push_back(nearPt(x, r));
                q.push_back(nearPt(x, r * 30));
                q.push_back(anyPt());
            }
            for (int i = 0; i < 40; i++) {
                auto lk = pneon::locateKey(i % 3 ? p[rng() % p.size()] : anyPt());
                int d = 2 + int(rng() % 44);
                auto c = pneon::cellRect({lk.face, d, lk.key & ~(~0ull >> d)});
                int j = int(rng() % 9);
                if (j == 4) j = 0;
                double a = j % 3 == 0 ? c.a0 : j % 3 == 1 ? c.a1 : (c.a0 + c.a1) / 2;
                double b = j / 3 == 0 ? c.b0 : j / 3 == 1 ? c.b1 : (c.b0 + c.b1) / 2;
                double m = 1 - a * a - b * b;
                if (m > max(a * a, b * b)) q.push_back(pneon::liftFace(lk.face, a, b, sqrt(m)));
            }
            return q;
        };
        auto run = [&](const string& name, auto f, double r) {
            if (ok) { auto p = fill(f); ok = checkCase(name, p, origins(p, r)); }
        };

        run("uniform", anyPt, 1.0 / sqrt(double(n)));
        for (double r : {1e-2, 1e-5, 1e-8, 1e-11, 1e-15}) {
            Point c = anyPt();
            run("cluster", [&] { return nearPt(c, r); }, r);
            run("cluster+bg", [&] { return urand() < 0.5 ? nearPt(c, r) : anyPt(); }, r);
            Point e = nearPt({sqrt(0.5), sqrt(0.5), 0, 0}, r);
            run("face-edge", [&] { return nearPt(e, r); }, r);
        }
        run("poles", [&] { return nearPt({0, 0, urand() < 0.5 ? 1.0 : -1.0, 0}, 1e-5); }, 1e-5);
        run("seam", [&] { return ll(1e-3 * grand(), 3.141592653589793 + 1e-3 * grand()); }, 1e-4);
        run("circle", [&] { return ll(1.2, 6.283185307179586 * urand()); }, 1e-3);
        run("lattice", [&] { return ll(int(urand() * 40) * 0.01, int(urand() * 40) * 0.01); }, 1e-3);
        run("fine-lattice", [&] { return ll(0.6 + int(urand() * 60) * 1e-6, int(urand() * 60) * 1e-6); }, 1e-7);
        Point c = anyPt();
        run("one-site", [&] { return c; }, 1e-3);
        vector<Point> sites;
        for (int i = 0; i < 40; i++) sites.push_back(anyPt());
        run("few-sites", [&] { return sites[rng() % 40]; }, 1e-3);
        run("half-dup", [&] { return urand() < 0.5 ? sites[rng() % 40] : anyPt(); }, 1e-3);
        run("line", [&] { return ll(0.3 + 1e-9 * grand(), urand()); }, 1e-5);
        run("antipodal", [&] {
            Point a = nearPt(sites[0], 1e-4);
            return urand() < 0.5 ? a : Point{-a.x, -a.y, -a.z, 0};
        }, 1e-4);
    }

    printf("PASS=%d queries=%zu fast=[32:%zu 64:%zu] refined=%zu exact=%zu tree=%zu\n",
           ok, totalAsked, kindCounts[0], kindCounts[1], totalRefined, kindCounts[2], kindCounts[3]);
    return !ok;
}
