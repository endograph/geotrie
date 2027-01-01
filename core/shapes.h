#pragma once
// Synthetic points shared by both projects' benchmarks and the gate.
#include <array>
#include <cmath>
#include <cstddef>
#include <random>
#include <string>
#include <vector>
namespace shapes {
// Unit-sphere points as in arena/gen4/driver.cpp: 0 sphere, 1 urban, 2 roads.
constexpr const char* earthNames[] = {"sphere", "urban", "roads"};
inline std::array<double, 3> earth(std::mt19937_64& rng, int mode) {
    auto u = [&] { return std::generate_canonical<double, 53>(rng); }; std::normal_distribution<double> gauss;
    double a = std::asin(2 * u() - 1), b = 2 * M_PI * u();
    if (mode == 1 && u() < .9) { int city = int(u() * 24); a = .9 * std::sin(4.7 * city) + .001 * gauss(rng); b = M_PI + city * 2.4 + .001 * gauss(rng); }
    else if (mode == 2) { a = (int(u() * 20) - 10) * .03 + .000003 * gauss(rng); b = 3.1 + .4 * u(); }
    return {std::cos(a) * std::cos(b), std::cos(a) * std::sin(b), std::sin(a)};
}
// Points in a cube: 0 uniform, 1 clustered, 2 a noisy surface like a 3D scan.
// 3 gaussian: no structure at all, the worst case as dimensions grow.
constexpr const char* spaceNames[] = {"uniform", "clustered", "surface", "gaussian"};
template <int D> struct Space {
    std::mt19937_64& r; int mode; std::uniform_real_distribution<double> u{-1, 1}; std::normal_distribution<double> g; std::vector<std::array<double, D>> hub{24};
    Space(std::mt19937_64& rng, int m) : r(rng), mode(m) { for (auto& h : hub) for (auto& v : h) v = u(r); }
    std::array<double, D> operator()() {
        std::array<double, D> p; for (auto& v : p) v = u(r);
        if (mode == 1 && r() % 10) { auto& h = hub[r() % 24]; for (size_t a = 0; a < D; a++) p[a] = h[a] + .02 * g(r); }
        if (mode == 2) for (size_t a = 2; a < D; a++) p[a] = .4 * std::sin(3 * p[0] + double(a)) * std::cos(2.5 * p[1]) + .0005 * g(r);
        if (mode == 3) for (auto& v : p) v = g(r) / 3;
        return p;
    }
};
// Labeled points, three labels each. Both number them alike: 0 to 2 are common,
// 3 to 258 are local to one tile or longitude band, the next 4096 are rare, and the
// last 32768 are a long tail, about 15 rows each at 1M.
constexpr unsigned localLabels = 3, rareLabels = 259, tailLabels = rareLabels + 4096, labelCount = tailLabels + 32768;
inline unsigned uncommon(std::mt19937_64& r) { return r() % 2 ? rareLabels + unsigned(r() % 4096) : tailLabels + unsigned(r() % 32768); }
// A tissue slide: 40 dense tumor nests in a background. Label 0 is tumor, found only
// in nests. Label 1 is stroma. Label 2 is immune cells, thin but everywhere.
struct Tissue {
    static constexpr int dims = 2; std::mt19937_64& r; std::uniform_real_distribution<double> u{0, 1}; std::normal_distribution<double> g; std::array<double, 2> nest[40];
    Tissue(std::mt19937_64& rng) : r(rng) { for (auto& c : nest) c = {u(r), u(r)}; }
    static unsigned local(const std::array<double, 2>& p) { auto k = [](double v) { return unsigned(std::min(15., std::max(0., v * 16))); }; return localLabels + k(p[0]) * 16 + k(p[1]); }
    std::array<double, 2> operator()(unsigned label[3]) {
        std::array<double, 2> p{u(r), u(r)}; bool in = r() % 10 < 4; if (in) { auto& c = nest[r() % 40]; p = {c[0] + .02 * g(r), c[1] + .02 * g(r)}; }
        unsigned t = unsigned(r() % 10); label[0] = in ? (t < 8 ? 0 : t == 8 ? 1 : 2) : (t < 8 ? 1 : 2); label[1] = local(p); label[2] = uncommon(r); return p;
    }
};
// Places in cities on the unit sphere, as in arena/gen4/driver.cpp. Label 0 is on
// three quarters of them, 1 on the rest, 2 unused.
struct City {
    static constexpr int dims = 3; std::mt19937_64& r; City(std::mt19937_64& rng) : r(rng) {}
    static unsigned local(const std::array<double, 3>& p) { return localLabels + unsigned(std::min(255., std::max(0., (std::atan2(p[1], p[0]) + M_PI) * 256 / (2 * M_PI)))); }
    std::array<double, 3> operator()(unsigned label[3]) { auto p = earth(r, 1); label[0] = r() % 4 ? 0 : 1; label[1] = local(p); label[2] = uncommon(r); return p; }
};
} // namespace shapes
