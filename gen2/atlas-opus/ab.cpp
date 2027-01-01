// Interleaved A/B/nanoflann latency. Blocks of 500 fresh origins rotate between
// engines so that host noise hits all of them alike. Linked against two builds
// of entry.cpp whose symbols end in _a and _b (see ab.sh).
#include <numeric>
#include <thread>
#define main driver_main
#include "driver.cpp"
#undef main
#define ENGINE(x) extern "C" void* build_##x(const Point*, size_t); extern "C" void nearest_##x(void*, const Point&, uint32_t*); extern "C" void destroy_##x(void*);
ENGINE(a) ENGINE(b)
extern "C" void nearest(void*, const Point&, uint32_t*) {} // driver_main is unused
extern "C" void* build(const Point*, size_t) { return nullptr; }
extern "C" void destroy(void*) {}
int main(int argc, char** argv) {
    size_t n = stoull(argv[1]), seed = stoull(argv[2]); int blocks = argc > 3 ? atoi(argv[3]) : 60; const int size = 500;
    mt19937_64 rng(seed); vector<Point> p[3], q[3]; void* s[3][4]; vector<thread> pool;
    for (int m = 0; m < 3; m++) {
        for (size_t i = 0; i < n; i++) p[m].push_back(sample(rng, m, uint32_t(i * 2654435761u)));
        for (int i = 0; i < 4 * blocks * size; i++) q[m].push_back(sample(rng, m, 0));
        pool.emplace_back([&, m] { s[m][0] = build_a(p[m].data(), n); s[m][1] = build_b(p[m].data(), n); s[m][2] = control(p[m].data(), n, 16); s[m][3] = control(p[m].data(), n, 32); });
    }
    for (auto& t : pool) t.join();
    const char* name[] = {"A", "B", "nano16", "nano32"}; void (*f[])(void*, const Point&, uint32_t*) = {nearest_a, nearest_b, lookup, lookup};
    puts("shape   engine    p10  p50  p90  p99    mean   share<=42 <=84 <=125ns");
    for (int m = 0; m < 3; m++) {
        vector<long long> t[4]; size_t at = 0; long long differ = 0;
        for (int b = 0; b < blocks; b++) for (int k = 0; k < 4; k++) { int e = (k + b) % 4;
            for (int i = 0; i < size; i++) { Answer x{}; auto& c = q[m][at++]; auto z = Clock::now(); f[e](s[m][e], c, x.data());
                auto d = chrono::duration_cast<chrono::nanoseconds>(Clock::now() - z).count();
                if (i >= 20) t[e].push_back(d); // first calls pay for switching engines
            } }
        for (int i = 0; i < 4000; i++) { Answer x{}, y{}, z{}; nearest_a(s[m][0], q[m][i], x.data()); nearest_b(s[m][1], q[m][i], y.data()); lookup(s[m][2], q[m][i], z.data());
            if (x != y || (x != z && x != scan(p[m], q[m][i]))) differ++; }
        for (int e = 0; e < 4; e++) { auto& v = t[e]; sort(v.begin(), v.end()); auto pc = [&](double x) { return v[size_t((v.size() - 1) * x)]; };
            auto below = [&](long long x) { return 100. * (upper_bound(v.begin(), v.end(), x) - v.begin()) / v.size(); };
            printf("%-7s %-7s %5lld %4lld %4lld %5lld %7.1f   %5.1f %5.1f %5.1f\n", array{"sphere", "urban", "roads"}[m], name[e], pc(.1), pc(.5), pc(.9), pc(.99), accumulate(v.begin(), v.end(), 0.) / v.size(), below(42), below(84), below(125)); }
        if (differ) { printf("MISMATCH %lld\n", differ); return 1; }
    }
}
