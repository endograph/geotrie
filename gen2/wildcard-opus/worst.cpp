// Worst-case probes: build time, bytes, query time, and correctness vs brute force.  worst N CASE
#define STATS
#include "entry.cpp"
#include <chrono>
#include <random>
int main(int, char** v) {
    size_t n = atol(v[1]); int c = atoi(v[2]); std::mt19937_64 rng(5);
    auto U = [&](double a, double b) { return std::uniform_real_distribution<double>(a, b)(rng); };
    std::vector<Point> p;
    for (size_t i = 0; i < n; i++) {
        double x = 1, y = 0, z = 0;
        if (c == 0) { y = U(-1e-10,1e-10); z = U(-1e-10,1e-10); }                       // one millimetre
        if (c == 1) { double t = U(0, 2*M_PI); x = cos(t); y = sin(t); z = .5; }        // one parallel
        if (c == 2) { x = U(-1,1); y = U(-1,1); z = U(-1,1); int k = i % 50; if (k) { auto& b = p[i-k]; x = b.x + U(-1e-11,1e-11); y = b.y + U(-1e-11,1e-11); z = b.z + U(-1e-11,1e-11); } }  // 50 near-copies per site
        double r = std::sqrt(x*x+y*y+z*z); p.push_back({x/r, y/r, z/r, uint32_t(i*2654435761u)});
    }
    auto now = [] { return std::chrono::steady_clock::now(); };
    auto t = now(); void* s = build(p.data(), n);
    double ms = std::chrono::duration<double,std::milli>(now() - t).count(), local = 0, pole = 0; int bad = 0;
    for (int i = 0; i < 400; i++) {
        Point q = i % 2 ? Point{0, 0, 1, 0} : p[rng() % n]; uint32_t o[10];
        if (i % 2 && i > 1) { double x = U(-1,1), y = U(-1,1), z = U(-1,1), r = std::sqrt(x*x+y*y+z*z); q = {x/r,y/r,z/r,0}; if (i % 4 == 1) q = {U(-1e-9,1e-9),0,1,0}; }
        t = now(); nearest(s, q, o); double e = std::chrono::duration<double,std::nano>(now() - t).count(); (i % 2 ? pole : local) += e / 200;
        if (i < 60) { Top b; for (auto& x : p) b.add(dist2(q, x), x.id); for (int j = 0; j < 10; j++) if (b.h[j].id != o[j]) { bad++; break; } }
    }
    printf("case %d n %zu build %.0f ms, mean query: at data %.0f ns, elsewhere %.0f ns, wrong %d/60\n", c, n, ms, local, pole, bad);
    destroy(s);
}
