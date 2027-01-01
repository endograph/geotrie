// Regions and windows from share.h against exhaustive scans.
#include "entry.cpp"
#include "share.h"
#include <random>
using namespace std;
int main() {
    mt19937_64 g(5); auto u = [&] { return generate_canonical<double, 53>(g); }; normal_distribution<double> gauss;
    auto any = [&] { double x = gauss(g), y = gauss(g), z = gauss(g), s = 1 / sqrt(x * x + y * y + z * z); return Point{x * s, y * s, z * s, 0}; };
    vector<Point> p; for (uint32_t i = 0; i < 20000; i++) { p.push_back(any()); p.back().id = i * 2654435761u; }
    rows::tuning.keepTree = true; auto* ix = static_cast<rows::Index*>(build(p.data(), p.size()));
    rows::Regions regions; vector<rows::Box> boxes;
    for (uint32_t i = 0; i < 3000; i++) {
        Point c = i % 5 ? any() : Point{double(i % 2), double(i % 3 == 0), 0, 0}; double r = pow(10., -7 * u()); rows::Box b;
        for (int a = 0; a < 3; a++) { double m = (&c.x)[a]; b.lo[a] = m - r * u(); b.hi[a] = m + r * u(); }
        if (i % 7 == 0) for (int a = 0; a < 3; a++) b.lo[a] = b.hi[a] = (&p[i].x)[a]; // a single point
        boxes.push_back(b); regions.add(b, i);
    }
    size_t hits = 0, listed = 0;
    for (int i = 0; i < 20000; i++) { // corners of boxes, indexed points and random places
        Point q = i % 3 == 0 ? p[size_t(i) % 3000] : any(); vector<uint32_t> a, b;
        regions.containing(q, [&](uint32_t id) { a.push_back(id); });
        for (uint32_t k = 0; k < boxes.size(); k++) if (rows::inside(boxes[k], q)) b.push_back(k);
        sort(a.begin(), a.end()); hits += b.size(); if (a != b) { puts("FAIL containing"); return 1; }
    }
    for (auto& box : boxes) {
        vector<uint32_t> a, b; rows::window(*ix, box, [&](uint32_t id) { a.push_back(id); });
        for (auto& x : p) if (rows::inside(box, x)) b.push_back(x.id);
        sort(a.begin(), a.end()); sort(b.begin(), b.end()); listed += b.size(); if (a != b) { puts("FAIL window"); return 1; }
    }
    destroy(ix); printf("share PASS: %zu containments, %zu points in windows\n", hits, listed);
}
