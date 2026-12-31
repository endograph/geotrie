#include "entry.cpp"
#include <cassert>
#include <cstdio>
#include <random>
#include <utility>
int main() {
    std::mt19937_64 rng(98712);
    for (int i = 0; i < 100000; ++i) {
        U a[32], b[12];
        V v[8];
        for (auto &x : a)
            x = rng();
        for (int j = 0; j < 8; j++)
            v[j] = vld1q_u32(a + 4 * j);
        select12(v, b);
        std::sort(a, a + 32);
        assert(std::equal(b, b + 12, a));
    }
    int tests = 0;
    for (U size : {10, 11, 21, 31, 32, 33, 40, 41, 47,  48,   49,
                   56, 57, 64, 65, 71, 72, 73, 74, 256, 1025, 10007}) {
        for (int mode = 0; mode < 5; mode++) {
            auto sample = [&](U id) {
                auto u = [&]() { return std::generate_canonical<double, 53>(rng) * 2 - 1; };
                double a = asin(u()), b = u() * 3.141592653589793;
                if (mode == 1) {
                    a *= 1e-13;
                    b *= 1e-13;
                }
                if (mode == 2) {
                    a = 1.5707963267948966 + u() * 1e-8;
                }
                if (mode == 3) {
                    a *= 1e-4;
                    b = 3.141592653589793 + u() * 1e-4;
                }
                if (mode == 4) {
                    a = 0;
                    b = (rng() % 12) * .05;
                }
                return Point{cos(a) * cos(b), cos(a) * sin(b), sin(a), id};
            };
            std::vector<Point> pts;
            for (U i = 0; i < size; i++)
                pts.push_back(sample(~(i * 2654435761u)));
            pts.back().id = 0;
            Index index(pts.data(), size);
            for (int i = 0; i < 300; i++) {
                Point q = i % 7 ? sample(0) : pts[rng() % size];
                U got[10];
                index.query(q, got);
                std::vector<std::pair<double, U>> hits;
                for (auto &t : pts)
                    hits.emplace_back(dist2(q, t), t.id);
                std::partial_sort(hits.begin(), hits.begin() + 10, hits.end());
                for (int k = 0; k < 10; k++)
                    assert(got[k] == hits[k].second);
                ++tests;
            }
        }
    }
    printf("%d exact checks passed\n", tests);
}
