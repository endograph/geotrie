// Development bench. Repeats the public driver's sequence (state as after build,
// 2000 warmups, 10000 timed queries, one clock pair each) for several tunings,
// the gen2 atlas and nanoflann, rotating so that host noise hits all of them.
// Every pass has fresh origins. Builds run concurrently, timing never does.
// Usage: bench N SEED PASSES [TUNING...]   env ORIGINS=uniform|near, SHAPES=012, ATLAS_SWEEPS=k
#include <atomic>
#include <functional>
#include <numeric>
#include <thread>
#define main driver_main
#include "driver.cpp"
#undef main
#include "entry.cpp"
#include "tune.h"
extern "C" void* build_b(const Point*, size_t); extern "C" void nearest_b(void*, const Point&, uint32_t*); extern "C" void warm_b(void*);
struct Engine { string name; void* s = nullptr; void (*f)(void*, const Point&, uint32_t*); function<void()> warm; vector<double> p50, p99, mean, over; };
int main(int argc, char** argv) {
    size_t n = stoull(argv[1]), seed = stoull(argv[2]); int passes = atoi(argv[3]); vector<const char*> tunings;
    for (int i = 4; i < argc; i++) tunings.push_back(argv[i]); if (tunings.empty()) tunings.push_back("0");
    string origins = getenv("ORIGINS") ? getenv("ORIGINS") : "", shapes = getenv("SHAPES") ? getenv("SHAPES") : "012";
    vector<Point> p[3], q[3]; vector<Answer> truth[3]; vector<Engine> e[3]; vector<function<void()>> jobs; atomic<size_t> next{0};
    for (char ch : shapes) { int m = ch - '0'; mt19937_64 rng(seed + size_t(m));
        for (size_t i = 0; i < n; i++) p[m].push_back(sample(rng, m, uint32_t(i * 2654435761u)));
        for (int i = 0; i < 12000 * passes; i++) {
            Point x = sample(rng, origins == "uniform" ? 0 : m, 0);
            if (origins == "near") { // off the data by 1e-6 to 1e-1
                double r = pow(10., -6 + 5 * generate_canonical<double, 53>(rng)); normal_distribution<double> g;
                x.x += r * g(rng); x.y += r * g(rng); x.z += r * g(rng); double s = sqrt(x.x * x.x + x.y * x.y + x.z * x.z); x.x /= s; x.y /= s; x.z /= s;
            }
            q[m].push_back(x);
        }
        truth[m].resize(q[m].size()); e[m].resize(tunings.size() + 2);
        for (size_t v = 0; v < tunings.size(); v++) jobs.push_back([&, m, v] { rows::tuning = parse(tunings[v]); auto& x = e[m][v]; x.name = tunings[v]; x.f = nearest; x.s = build(p[m].data(), n); auto* ix = static_cast<rows::Index*>(x.s); x.warm = [ix] { ix->warm(); }; });
        jobs.push_back([&, m] { auto& x = e[m][tunings.size()]; x.name = "atlas"; x.f = nearest_b; x.s = build_b(p[m].data(), n); void* s = x.s; x.warm = [s] { static int k = getenv("ATLAS_SWEEPS") ? atoi(getenv("ATLAS_SWEEPS")) : 1; for (int i = 0; i < k; i++) warm_b(s); }; });
        jobs.push_back([&, m] { auto& x = e[m].back(); x.name = "nano16"; x.f = lookup; x.s = control(p[m].data(), n, 16); x.warm = [] {}; for (size_t i = 0; i < q[m].size(); i++) lookup(x.s, q[m][i], truth[m][i].data()); });
    }
    vector<thread> pool;
    for (int t = 0; t < 6; t++) pool.emplace_back([&] { for (size_t j; (j = next++) < jobs.size();) jobs[j](); });
    for (auto& t : pool) t.join();
    for (char ch : shapes) { int m = ch - '0'; size_t k = e[m].size();
        for (int r = 0; r < passes; r++) for (size_t j = 0; j < k; j++) {
            auto& x = e[m][(j + size_t(r)) % k]; size_t at = size_t(r) * 12000; vector<long long> t; t.reserve(10000); vector<Answer> out(12000);
            x.warm();
            for (size_t i = 0; i < 12000; i++) { Answer a{}; auto b = Clock::now(); x.f(x.s, q[m][at + i], a.data()); auto d = chrono::duration_cast<chrono::nanoseconds>(Clock::now() - b).count(); out[i] = a; if (i >= 2000) t.push_back(d); }
            for (size_t i = 0; i < 12000; i++) if (out[i] != truth[m][at + i] && out[i] != scan(p[m], q[m][at + i])) { printf("WRONG %s\n", x.name.c_str()); return 1; }
            x.mean.push_back(accumulate(t.begin(), t.end(), 0.) / 1e4); sort(t.begin(), t.end()); x.p50.push_back(double(t[4999])); x.p99.push_back(double(t[9899]));
            x.over.push_back(double(t.end() - upper_bound(t.begin(), t.end(), 125)) / 100.);
        }
        auto mid = [](vector<double> v) { sort(v.begin(), v.end()); return v[v.size() / 2]; };
        for (auto& x : e[m]) { auto& ref = e[m].back();
            printf("%-7s %-12s mean %6.1f  >125ns %5.1f%%  median p50 %4.0f (%4.1fx) p99 %4.0f (%4.1fx)  p50", array{"sphere", "urban", "roads"}[m], x.name.c_str(), mid(x.mean), mid(x.over), mid(x.p50), mid(ref.p50) / mid(x.p50), mid(x.p99), mid(ref.p99) / mid(x.p99));
            for (double v : x.p50) printf(" %.0f", v); printf("  p99"); for (double v : x.p99) printf(" %.0f", v); puts("");
        }
        fflush(stdout);
    }
}
