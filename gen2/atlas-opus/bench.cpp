// Development bench. Same generator, clock and checks as the public driver,
// entry only. Shapes build concurrently, then are timed one at a time.
#include <thread>
#include <numeric>
#define main driver_main
#include "driver.cpp"
#undef main
#include "entry.cpp"
struct Work { vector<Point> p, q; vector<Answer> truth; void* s; };
int main(int argc, char** argv) {
    size_t n = stoull(argv[1]), seed = stoull(argv[2]); int rounds = argc > 3 ? atoi(argv[3]) : 5;
    mt19937_64 rng(seed);
    Work w[3]; vector<thread> pool;
    for (int m = 0; m < 3; m++) {
        for (size_t i = 0; i < n; i++) w[m].p.push_back(sample(rng, m, uint32_t(i * 2654435761u)));
        for (int i = 0; i < 2000 + 10000 * rounds; i++) w[m].q.push_back(sample(rng, m, 0));
    }
    for (auto& x : w) pool.emplace_back([&x, n] {
        void* c = control(x.p.data(), n, 16); x.truth.resize(x.q.size());
        for (size_t i = 0; i < x.q.size(); i++) lookup(c, x.q[i], x.truth[i].data());
        release(c); x.s = build(x.p.data(), n);
    });
    for (auto& t : pool) t.join();
    puts("shape    B/pt    build_s | fast% slow% exact% tree% |  p50  p90  p99 (median round, ns) timed mean");
    for (int m = 0; m < 3; m++) {
        auto& x = w[m]; auto& ix = *static_cast<atlas::Index*>(x.s);
        // Every round times origins this process has not timed before.
        vector<long long> stat[3]; vector<double> means;
        for (int r = 0; r < rounds; r++) {
            vector<long long> t; Answer out;
            for (int i = 0; i < 10000; i++) {
                auto& q = x.q[2000 + r * 10000 + i];
                auto b = Clock::now(); nearest(x.s, q, out.data());
                t.push_back(chrono::duration_cast<chrono::nanoseconds>(Clock::now() - b).count());
            }
            means.push_back(accumulate(t.begin(), t.end(), 0.) / 1e4);
            sort(t.begin(), t.end());
            stat[0].push_back(t[4999]); stat[1].push_back(t[8999]); stat[2].push_back(t[9899]);
        }
        for (auto& v : stat) sort(v.begin(), v.end());
        sort(means.begin(), means.end());
        long long best[3] = {stat[0][rounds / 2], stat[1][rounds / 2], stat[2][rounds / 2]}; double mean = means[rounds / 2];
        int kind[4] = {}, slow = 0; size_t wrong = 0;
        for (size_t i = 0; i < x.q.size(); i++) {
            Answer a{}; nearest(x.s, x.q[i], a.data());
            if (a != x.truth[i] && a != scan(x.p, x.q[i])) wrong++;
            auto l = atlas::locate(x.q[i]); uint32_t e = ix.find(l); kind[e >> 30]++;
            if (e >> 30 == 1) slow += !atlas::Index::fast(ix.arena + size_t(e & atlas::lowbits) * 8, l.st, a.data());
        }
        double c = x.q.size() / 100.;
        printf("%-7s %6.1f %7.2f    | %5.1f %5.2f %5.2f %5.2f  | %4lld %4lld %4lld %18.1f%s\n", array{"sphere", "urban", "roads"}[m],
               double(ix.bytes()) / n, ix.seconds, kind[1] / c, slow / c, kind[2] / c, kind[3] / c, best[0], best[1], best[2], mean, wrong ? " WRONG" : "");
        destroy(x.s);
        if (wrong) return 1;
    }
}
