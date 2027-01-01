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
} // namespace shapes
