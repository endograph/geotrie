// Self-contained addresses. A code is one integer in bijective base 94, so
// shorter strings are smaller integers. Integers are dealt to 10 km cells,
// then 100 m, then 3 m; inside a precision, latitude blocks are dealt outward
// from 25 N. Length therefore selects precision, and the short strings land
// where most people live, with no table and no metadata symbols.
//
// Cells are a staggered (near hexagonal) cover: a block of M latitude rings
// shares one longitude count, alternate rings shift half a step.
//
// Geometry uses only IEEE + - * / sqrt, never libm, so every conforming
// machine derives the same blocks.
#pragma once
#include "exact.h"
#include <vector>

namespace det {
inline double sin_small(double x) {
  double z = x * x, s = 0;
  for (int i = 21; i >= 3; i -= 2) s = (s + 1.0) * -z / (double)(i * (i - 1));
  return x * (1.0 + s);
}
inline double cos_small(double x) {
  double z = x * x, s = 0;
  for (int i = 20; i >= 2; i -= 2) s = (s + 1.0) * -z / (double)(i * (i - 1));
  return 1.0 + s;
}
inline double sine(double x) {                         // |x| <= pi/2
  if (x < 0) return -sine(-x);
  return x > PI / 4 ? cos_small(PI / 2 - x) : sin_small(x);
}
inline double cosine(double x) {
  x = x < 0 ? -x : x;
  return x > PI / 4 ? sin_small(PI / 2 - x) : cos_small(x);
}
inline double arcsine(double x) {                      // 0 <= x <= 1
  if (x > 0.7) return PI / 2 - 2 * arcsine(sqrt((1 - x) / 2));
  double y = x;
  for (int i = 0; i < 6; i++) y += (x - sine(y)) / cosine(y);
  return y;
}
}

struct Block { double lat, step; u32 rings, n; u64 first; double lo, hi; };  // radians

struct Grid {
  double rho;
  u64 cells = 0;
  std::vector<Block> blocks;                           // in rank order
  std::vector<u32> side[2];                            // south, north: indices moving poleward

  explicit Grid(double metres) {
    using namespace det;
    // Leave 1.5 mm for decimal output and arithmetic.
    rho = (metres - 0.0015) / EARTH;
    const double start = 25 * RAD, centre = sine(start), hav = sq1(sine(rho / 2));
    double edge[2] = {start, start};
    bool open[2] = {true, true};
    while (open[0] || open[1]) {
      double ds = centre - sine(edge[0]), dn = sine(edge[1]) - centre;
      int s = !open[0] || (open[1] && dn <= ds) ? 1 : 0;
      double dir = s ? 1 : -1, e = edge[s], left = PI / 2 - dir * e;
      Block b{};
      if (left <= rho) {                               // one cell caps the pole
        b = {dir * PI / 2, 0, 1, 1, 0, 0, 0};
        open[s] = false; edge[s] = dir * PI / 2;
      } else {
        double t = e < 0 ? -e : e;
        double tan = sine(t) / cosine(t);
        double want = (2.0 / 3) / sqrt(rho * (tan + sqrt(rho)));
        u32 rings = want < 1e6 ? (u32)want : 1000000;
        double spanmax = left - 2 * rho;
        if (rings * 1.5 * rho > spanmax) rings = spanmax > 0 ? (u32)(spanmax / (1.5 * rho)) : 0;
        if (rings >= 3) {
          double r = rho, far = 0, c = 0, step = 0;
          for (int i = 0; i < 2; i++) {                // shrink for curvature at the polar end
            step = 1.5 * r;
            far = e + dir * (rings + 1) * step;
            double x = far < 0 ? -far : far;
            if (x < t) x = t;
            r = rho * (1 - 0.75 * rho * sine(x) / cosine(x) - rho * rho);
          }
          step = 1.5 * r;
          bool cross = e * far <= 0;
          double y = far < 0 ? -far : far;
          c = cross ? 1.0 : cosine(y < t ? y : t);     // widest circle in the block
          b.rings = rings; b.step = dir * step;
          b.n = count(PI / arcsine(sine(sqrt(3.0) * r / 2) / c));
          double w = c * sine(PI / (2.0 * b.n)), h = 2 * arcsine(sqrt(hav - w * w)) * (1 - 1e-9);
          b.lat = e + dir * h;
          edge[s] = b.lat + (rings - 1) * b.step + dir * h;
        } else {                                       // independent square-ish ring
          double h = rho * sqrt(0.5);
          b.rings = 1; b.step = 0; b.lat = e + dir * h;
          double c1 = cosine(b.lat), c2 = cosine(e), c3 = cosine(b.lat + dir * h);
          double x = (hav - sq1(sine(h / 2))) / (c1 * (c2 > c3 ? c2 : c3));
          b.n = x >= 1 ? 1 : count(PI / (2 * arcsine(sqrt(x))));
          edge[s] = b.lat + dir * h;
        }
      }
      b.lo = s ? e : edge[s]; b.hi = s ? edge[s] : e;
      b.first = cells;
      cells += (u64)b.rings * b.n;
      side[s].push_back((u32)blocks.size());
      blocks.push_back(b);
    }
  }
  static double sq1(double x) { return x * x; }
  static u32 count(double x) { u32 n = (u32)x; return n < x ? n + 1 : n; }

  // Centre in degrees at nine decimals, exactly the value that is printed.
  static void centre(const Block& b, u32 ring, u32 i, double& lat, double& lon) {
    double y = (b.lat + ring * b.step) / RAD;
    double x = ((double)i + (ring & 1 ? 0.5 : 0.0)) * 360.0 / b.n - 180.0;
    lat = std::nearbyint(y * 1e9) / 1e9; lon = std::nearbyint(x * 1e9) / 1e9;
    if (lat > 90) lat = 90;
    if (lat < -90) lat = -90;
  }
  void locate(u64 cell, double& lat, double& lon) const {
    size_t a = 0, b = blocks.size();
    while (b - a > 1) { size_t m = (a + b) / 2; if (blocks[m].first <= cell) a = m; else b = m; }
    cell -= blocks[a].first;
    centre(blocks[a], (u32)(cell / blocks[a].n), (u32)(cell % blocks[a].n), lat, lon);
  }
  // Smallest cell whose printed centre is within error of the place.
  bool cover(const Metric& m, double error, u64& out) const {
    bool found = false;
    double phi = m.lat * RAD;
    auto test = [&](const Block& b) {
      double r = b.step != 0 ? (phi - b.lat) / b.step : 0;
      int c = (int)std::lround(std::min(std::max(r, 0.0), b.rings - 1.0));
      for (int j = std::max(0, c - 1); j <= std::min((int)b.rings - 1, c + 1); j++) {
        double x = (m.lon + 180) / 360 * b.n - (j & 1 ? 0.5 : 0);
        i64 f = (i64)std::floor(x);
        for (i64 i = f; i <= f + 1; i++) {
          u32 w = (u32)((i % (i64)b.n + b.n) % b.n);
          double la, lo; centre(b, j, w, la, lo);
          canonical(la, lo);
          u64 id = b.first + (u64)j * b.n + w;
          if (m(la, lo) <= error && (!found || id < out)) { out = id; found = true; }
        }
      }
    };
    for (int s = 0; s < 2; s++) {
      const auto& v = side[s];
      size_t a = 0, b = v.size();
      while (b - a > 1) {
        size_t k = (a + b) / 2;
        const Block& x = blocks[v[k]];
        if (s ? x.lo <= phi : x.hi >= phi) a = k; else b = k;
      }
      for (size_t i = a ? a - 1 : 0; i < std::min(v.size(), a + 2); i++) test(blocks[v[i]]);
    }
    return found;
  }
};

struct Codec {
  static constexpr double METRES[3] = {10000, 100, 3};
  Grid grid[3] = {Grid(10000), Grid(100), Grid(3)};

  bool encode(double lat, double lon, double error, char* out) const {
    canonical(lat, lon);
    Metric m(lat, lon);
    u64 base = 0, cell;
    // A coarser cell that happens to be close enough is shorter, so try first.
    for (int g = 0; g < 3; base += grid[g++].cells)
      if (grid[g].cover(m, error, cell)) { put(base + cell, out); return true; }
    return false;
  }
  static void put(u64 v, char* out) {
    char t[12]; int n = 0;
    for (v++; v; v = (v - 1) / 94) t[n++] = (char)(33 + (v - 1) % 94);
    while (n) *out++ = t[--n];
    *out = 0;
  }
  bool decode(const char* s, const char* e, double& lat, double& lon) const {
    if (s == e || e - s > 8) return false;
    u64 v = 0;
    for (; s < e; ++s) {
      if (*s < 33 || *s > 126) return false;
      v = v * 94 + (u64)(*s - 33) + 1;
    }
    v--;
    for (auto& g : grid) {
      if (v < g.cells) { g.locate(v, lat, lon); return true; }
      v -= g.cells;
    }
    return false;
  }
};
