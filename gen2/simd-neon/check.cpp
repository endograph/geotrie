#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "api.h"
#ifdef DIAG_STATS
uint64_t g_nodes = 0, g_leaves = 0, g_cands = 0, g_fallbacks = 0, g_queries = 0;
#endif

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed) {}
    uint64_t next() {
        uint64_t z = (s += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }
    double uniform01() { return (next() >> 11) * (1.0 / 9007199254740992.0); }
    double normal() {
        double u1 = std::max(uniform01(), 1e-15);
        double u2 = uniform01();
        return std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * M_PI * u2);
    }
};

static Point from_latlon(double lat_deg, double lon_deg, uint32_t id) {
    double lat = lat_deg * (M_PI / 180.0);
    double lon = lon_deg * (M_PI / 180.0);
    double clat = std::cos(lat);
    return Point{clat * std::cos(lon), clat * std::sin(lon), std::sin(lat), id};
}

static Point random_sphere_point(Rng& rng, uint32_t id) {
    double z = 2.0 * rng.uniform01() - 1.0;
    double lon = (2.0 * rng.uniform01() - 1.0) * M_PI;
    double r = std::sqrt(std::max(0.0, 1.0 - z * z));
    return Point{r * std::cos(lon), r * std::sin(lon), z, id};
}

static void normalize(Point& p) {
    double inv = 1.0 / std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
    p.x *= inv; p.y *= inv; p.z *= inv;
}

static void oracle_nearest(const std::vector<Point>& pts, const Point& q, uint32_t out[10]) {
    struct H { double d; uint32_t id; };
    std::vector<H> h(pts.size());
    for (size_t i = 0; i < pts.size(); i++) h[i] = {dist2(q, pts[i]), pts[i].id};
    auto cmp = [](const H& a, const H& b) { return a.d != b.d ? a.d < b.d : a.id < b.id; };
    std::nth_element(h.begin(), h.begin() + 10, h.end(), cmp);
    std::sort(h.begin(), h.begin() + 10, cmp);
    for (int i = 0; i < 10; i++) out[i] = h[i].id;
}

static void verify_suite(const char* name, const std::vector<Point>& pts, const std::vector<Point>& qs) {
    void* ix = build(pts.data(), pts.size());
    for (size_t i = 0; i < qs.size(); i++) {
        uint32_t got[10], exp[10];
        nearest(ix, qs[i], got);
        oracle_nearest(pts, qs[i], exp);
        if (std::memcmp(got, exp, sizeof(got)) != 0) {
            std::printf("FAIL [%s] query %zu (q=%.17g, %.17g, %.17g)\n", name, i, qs[i].x, qs[i].y, qs[i].z);
            for (int k = 0; k < 10; k++) {
                std::printf("  [%d] got=%u exp=%u\n", k, got[k], exp[k]);
            }
            destroy(ix);
            std::exit(1);
        }
    }
    destroy(ix);
    std::printf("PASS [%s] (%zu pts, %zu queries)\n", name, pts.size(), qs.size());
}

static void run_correctness_tests() {
    // 1. Minimal n = 10
    {
        Rng rng(1);
        std::vector<Point> pts(10), qs(20);
        for (size_t i = 0; i < 10; i++) pts[i] = random_sphere_point(rng, (uint32_t)(100 - i * 7));
        for (size_t i = 0; i < 20; i++) qs[i] = random_sphere_point(rng, 0);
        verify_suite("tiny-n10", pts, qs);
    }
    // 2. Exact duplicates (> 128 identical points to test overflow + tie breaking)
    {
        Rng rng(2);
        std::vector<Point> pts(500);
        Point dup = from_latlon(37.7749, -122.4194, 0);
        for (size_t i = 0; i < 200; i++) {
            pts[i] = dup;
            pts[i].id = (uint32_t)(1000000 - i * 13);
        }
        for (size_t i = 200; i < 500; i++) pts[i] = random_sphere_point(rng, (uint32_t)(i + 5000));
        std::vector<Point> qs = {dup, from_latlon(-37.7749, 57.5806, 0), from_latlon(37.775, -122.419, 0)};
        verify_suite("duplicates-200", pts, qs);
    }
    // 3. Exact distance ties (symmetric ring around poles & seams)
    {
        std::vector<Point> pts;
        uint32_t id = 1000;
        for (int k = 0; k < 36; k++) {
            pts.push_back(from_latlon(89.99, k * 10.0 - 180.0, id--));
            pts.push_back(from_latlon(-89.99, k * 10.0 - 180.0, id--));
            pts.push_back(from_latlon(0.0, 179.9999 * (k % 2 ? 1 : -1), id--));
        }
        pts.push_back(from_latlon(90.0, 0.0, 42));
        pts.push_back(from_latlon(-90.0, 0.0, 7));
        std::vector<Point> qs = {
            from_latlon(90.0, 0.0, 0),
            from_latlon(-90.0, 0.0, 0),
            from_latlon(0.0, 180.0, 0),
            from_latlon(0.0, -180.0, 0),
            from_latlon(0.0, 0.0, 0),
        };
        verify_suite("poles-seams-ties", pts, qs);
    }
    // 4. Micro-cluster (points differing by a few ULPs)
    {
        Rng rng(4);
        std::vector<Point> pts(200);
        Point base = from_latlon(12.345, 67.89, 0);
        for (size_t i = 0; i < 200; i++) {
            Point p = base;
            p.x += (int(i % 7) - 3) * 1e-15;
            p.y += (int((i / 7) % 7) - 3) * 1e-15;
            p.z += (int((i / 49) % 5) - 2) * 1e-15;
            p.id = (uint32_t)(rng.next());
            pts[i] = p;
        }
        std::vector<Point> qs = {base, pts[0], pts[100], from_latlon(-12.345, -112.11, 0)};
        verify_suite("ulp-cluster", pts, qs);
    }
    // 5. Medium random (n=5000, 200 queries)
    {
        Rng rng(5);
        std::vector<Point> pts(5000), qs(200);
        for (size_t i = 0; i < 5000; i++) pts[i] = random_sphere_point(rng, (uint32_t)(i * 2654435761u));
        for (size_t i = 0; i < 200; i++) qs[i] = random_sphere_point(rng, 0);
        verify_suite("random-5000", pts, qs);
    }
}

int main() { run_correctness_tests(); }
