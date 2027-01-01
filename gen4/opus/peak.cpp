// Peak memory of a build: process high-water mark before and after. Usage: peak N
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>
#include <sys/resource.h>
#include "api.h"
static double mb() { rusage u; getrusage(RUSAGE_SELF, &u); return double(u.ru_maxrss) / 1e6; }
int main(int, char** v) {
    size_t n = std::stoull(v[1]); std::mt19937_64 r(1); std::normal_distribution<> g;
    std::vector<Point> p(n); std::vector<g4::Tags> t(n); std::vector<std::string> w; for (int i = 0; i < 4096; i++) w.push_back("w" + std::to_string(i));
    for (size_t i = 0; i < n; i++) { double x = g(r), y = g(r), z = g(r), l = std::sqrt(x * x + y * y + z * z); p[i] = {x / l, y / l, z / l, uint32_t(i)}; t[i] = {{w[r() % 4096], i % 4 ? "shop" : "cafe", "x"}}; }
    double before = mb(); void* s = g4::create(p.data(), t.data(), n);
    printf("n %zu: caller's inputs %.0f MB, high-water mark of the build %.0f MB, retained index %.0f MB\n", n, before, mb(), double(g4::bytes(s)) / 1e6); g4::release(s);
}
