// How often do cell records answer, and what does a miss cost? Single calls for the
// nearest ten, unlabeled, split by path. Usage: paths N SEED [SHAPE [WORK]]   shape 0 to 2, or all
#include "places.h"
#include "../core/shapes.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
using Clock = std::chrono::steady_clock; using earth::Spot;
int main(int c, char** v) {
    size_t n = strtoull(v[1], nullptr, 10); uint32_t seed = uint32_t(atoi(v[2]));
    puts("shape,n,seed,origins,engine,queries,share_pct,p50_ns,p99_ns,p999_ns,index_B_per_place,build_s");
    int only = c > 3 ? atoi(v[3]) : -1; earth::Plan plan; if (c > 4) plan.work = atof(v[4]);
    for (int mode = 0; mode < 3; mode++) { if (only >= 0 && mode != only) continue;
        std::mt19937_64 r(seed); std::vector<Spot> p(n); for (auto& x : p) x = shapes::earth(r, mode);
        auto s = Clock::now(); earth::Places cells(p.data(), n, nullptr, nullptr, plan); double build = std::chrono::duration<double>(Clock::now() - s).count(); core::Tree<3> tree(p.data(), n);
        for (int off = 0; off < (mode == 2 ? 2 : 1); off++) {
            std::vector<Spot> q(60000); for (auto& x : q) { x = shapes::earth(r, mode); if (off) { double a = std::asin(x[2]) + .00025, b = std::atan2(x[1], x[0]); x = {std::cos(a) * std::cos(b), std::cos(a) * std::sin(b), std::sin(a)}; } }
            std::vector<uint8_t> path; for (auto& x : q) path.push_back(uint8_t(cells.path(x)));
            auto time = [&](const auto& e) { std::vector<float> t(q.size()); uint32_t o[10]; for (size_t i = 0; i < q.size(); i++) { auto b = Clock::now(); e.search(q[i], o); t[i] = std::chrono::duration<float, std::nano>(Clock::now() - b).count(); } return t; };
            time(cells); auto tc = time(cells); time(tree); auto tt = time(tree);
            auto show = [&](const char* name, const std::vector<float>& t, int want, double bytes) {
                std::vector<float> x; for (size_t i = 0; i < t.size(); i++) if (want < 0 || path[i] == want) x.push_back(t[i]); if (x.empty()) return; std::sort(x.begin(), x.end());
                printf("%s,%zu,%u,%s,%s,%zu,%.2f,%.0f,%.0f,%.0f,%.1f,%.1f\n", shapes::earthNames[mode], n, seed, off ? "offroad" : "places", name, x.size(), 100. * double(x.size()) / double(t.size()), x[x.size() / 2], x[x.size() * 99 / 100], x[x.size() * 999 / 1000], bytes / double(n), build); };
            show("cells", tc, -1, double(cells.bytes())); show(" record", tc, 0, 0); show(" compared", tc, 1, 0); show(" fell-to-tree", tc, 2, 0); show("tree-alone", tt, -1, double(tree.bytes())); fflush(stdout);
        }
    }
}
