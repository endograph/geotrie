// Every answer is checked against a full scan. test [seed]
#include "geotrie.h"
#include "data.h"
using namespace geotrie;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s (seed %llu)\n", __FILE__, __LINE__, #x, (unsigned long long)seed); exit(1); } } while (0)
static uint64_t seed = 1; static std::mt19937_64 rng;
static double U() { return double(rng() >> 11) * 0x1p-53; }
template <class T> static T pick(std::initializer_list<T> l) { return l.begin()[rng() % l.size()]; }

// Places that like trouble: cell corners and the values either side of them, poles, the date line, piles on one spot.
static Place awkward() {
  double a = 180 * U() - 90, o = 360 * U() - 180; int bits = int(rng() % 33); double w = std::ldexp(180, -bits), x = std::ldexp(360, -bits);
  switch (rng() % 10) {
    case 0: a = std::floor(a / w) * w; o = std::floor(o / x) * x; break;
    case 1: a = std::nextafter(std::floor(a / w) * w, pick({-91., 91.})); o = std::nextafter(std::floor(o / x) * x, pick({-181., 181.})); break;
    case 2: a = pick({90., -90., 89.9999999, -89.9999999}); break;
    case 3: o = pick({180., -180., 179.9999999, -179.9999999, std::nextafter(180., 0.)}); break;
    case 4: a = 90 - 1e-3 * U(); break;
    case 5: o = 180 - 1e-3 * U(); if (rng() & 1) o = -o; break;
    case 6: a = 35.68; o = 139.76; break;
    case 7: case 8: a = 35.68 + 1e-2 * U(); o = 139.76 + 1e-2 * U(); break;
  }
  return {std::clamp(a, -90., 90.), std::clamp(o, -180., 180.)};
}
struct Model { std::vector<Place> p; std::vector<u32> id; };

// What must come back: for a box, literal coordinates with 180 and -180 as one meridian. For a circle, distance.
static bool inBox(Place p, double s, double w, double n, double e) {
  if (p.lat < s || p.lat > n) return false;
  auto in = [&](double o) { return w <= e ? o >= w && o <= e : o >= w || o <= e; };
  return in(p.lon) || (std::fabs(p.lon) == 180 && in(-p.lon));
}
static void verify(const GeoTrie& t, const Model& m, const Area& area, const std::vector<char>& must, bool frozen) {
  Ids out; Work w; t.find(area, out, &w);
  CHECK(t.count(area) == out.size()); CHECK(w.rows >= out.size());
  // Ids in the model are unique, so a returned id finds its row, and a repeat shows.
  static std::vector<u32> where, seen; static u32 round = 0; round++;
  size_t top = 0; for (u32 i : m.id) top = std::max<size_t>(top, i + 1); if (where.size() < top) where.resize(top), seen.resize(top);
  for (size_t i = 0; i < m.id.size(); i++) where[m.id[i]] = u32(i);
  for (u32 i : out) { CHECK(i < top && where[i] < m.id.size() && m.id[where[i]] == i); CHECK(seen[i] != round); seen[i] = round; }
  for (size_t i = 0; i < must.size(); i++) if (must[i]) CHECK(seen[m.id[i]] == round); // nothing missing
  if (frozen) return;
  // each() is the exact rectangle on the grid, and gives the coordinates back.
  size_t n = 0, want = 0;
  auto inside = [&](u32 a, u32 o) { for (int p = 0; p < area.parts; p++) { const Rect& r = area.part[p]; if (a >= r.south && a <= r.north && o >= r.west && o <= r.east) return true; } return false; };
  for (Place p : m.p) want += inside(gridLat(p.lat), u32(gridLon(p.lon)));
  t.each(area, [&](u32 i, double a, double o) { n++; Place p = m.p[where[i]]; CHECK(m.id[where[i]] == i && seen[i] == round); CHECK(std::fabs(a - p.lat) < 2.2e-8 && std::fabs(std::remainder(o - p.lon, 360)) < 4.3e-8); });
  CHECK(n == want);
}
static void queries(const GeoTrie& t, const Model& m, int n, bool frozen = false) {
  std::vector<char> must(m.p.size());
  for (int q = 0; q < n; q++) {
    Place c = awkward(); if (m.p.size() && rng() % 3) c = m.p[rng() % m.p.size()];
    double r = pick({0., 1e-3, 1., 100., 5000., 3e5, 5e6, 1.5e7, 2.1e7, 1e9}) * (rng() & 1 ? 1 : U());
    if (rng() % 4 == 0 && m.p.size()) { Place o = m.p[rng() % m.p.size()]; r = metres(c.lat, c.lon, o.lat, o.lon); } // exactly on the rim
    for (size_t i = 0; i < must.size(); i++) must[i] = metres(c.lat, c.lon, m.p[i].lat, m.p[i].lon) <= r;
    verify(t, m, circle(c.lat, c.lon, r), must, frozen);
    Place d = awkward(); if (m.p.size() && rng() % 2) d = m.p[rng() % m.p.size()]; // edges pass exactly through places
    if (rng() % 8 == 0) d.lon = c.lon; if (rng() % 8 == 0) d.lat = c.lat;
    double s = std::min(c.lat, d.lat), top = std::max(c.lat, d.lat); // west may exceed east, which crosses the date line
    for (size_t i = 0; i < must.size(); i++) must[i] = inBox(m.p[i], s, c.lon, top, d.lon);
    verify(t, m, box(s, c.lon, top, d.lon), must, frozen);
  }
}
static GeoTrie make(const Model& m) {
  std::vector<double> a, o; for (Place p : m.p) a.push_back(p.lat), o.push_back(p.lon);
  return GeoTrie(a.data(), o.data(), a.size(), m.id.data());
}
template <class F> static bool throws(F f) { try { f(); } catch (const std::exception&) { return true; } return false; }

int main(int c, char** v) {
  if (c > 1) seed = strtoull(v[1], nullptr, 10);
  rng.seed(seed);
  { // edges
    GeoTrie t; Ids out; t.find(box(-90, -180, 90, 180), out); CHECK(out.size() == 0 && !t.remove(0, 0, 0)); CHECK(t.widen(0, 0, 1, out).metres == 2.1e7);
    t.add(90, 180, 1); t.add(90, -180, 2); t.add(0, 180, 3); t.add(0, -180, 4); t.add(-90, 0, 5);
    auto ids = [&](Area a) { Ids o; t.find(a, o); std::vector<u32> s(o.begin(), o.end()); std::sort(s.begin(), s.end()); return s; };
    using S = std::vector<u32>;
    CHECK(ids(box(0, 170, 0, 180)) == (S{3, 4})); CHECK(ids(box(0, -180, 0, -170)) == (S{3, 4})); CHECK(ids(box(0, 179, 0, -179)) == (S{3, 4}));
    CHECK(ids(box(0, 180, 0, -180)) == (S{3, 4})); CHECK(ids(box(-90, -180, 90, 180)).size() == 5);
    CHECK(ids(circle(89.99999, 7, 100)) == (S{1, 2})); CHECK(ids(circle(-90, 99, 0)) == (S{5})); CHECK(ids(circle(0, 179.9999, 50)) == (S{3, 4}));
    double nan = std::nan("");
    for (Place p : {Place{90.1, 0}, Place{0, 180.1}, Place{nan, 0}, Place{0, nan}, Place{-INFINITY, 0}}) {
      CHECK(throws([&] { t.add(p.lat, p.lon, 9); })); CHECK(!t.remove(p.lat, p.lon, 9)); CHECK(throws([&] { circle(p.lat, p.lon, 1); })); CHECK(throws([&] { GeoTrie(&p.lat, &p.lon, 1); }));
    }
    CHECK(throws([] { box(1, 0, 0, 1); })); CHECK(throws([] { circle(0, 0, -1); })); CHECK(throws([&] { circle(0, 0, nan); })); CHECK(t.size() == 5);
  }
  { // a pile on one spot stays cheap to add to, next to a leaf that lost everything else
    GeoTrie t; for (u32 i = 0; i < 300; i++) t.add(1 + i % 2, 1, i); for (u32 i = 1; i < 300; i += 2) CHECK(t.remove(2, 1, i));
    for (u32 i = 300; i < 200000; i++) t.add(1, 1, i); t.add(1.5, 1, 7);
    CHECK(t.count(circle(1, 1, 1)) == 150 + 200000 - 300 && t.size() == 150 + 200000 - 300 + 1 && t.remove(1, 1, 250) && !t.remove(1, 1, 250));
  }
  for (int shape = 0; shape < 12; shape++) { // built, then changed, then emptied
    Model m; size_t n = size_t(pick({0, 1, 16, 17, 256, 257, 1000, 3000})); u32 name = 0;
    auto fresh = [&] { return shape % 3 == 0 ? Place{180 * U() - 90, 360 * U() - 180} : awkward(); };
    for (size_t i = 0; i < n; i++) m.p.push_back(fresh()), m.id.push_back(name++);
    GeoTrie t = make(m); queries(t, m, 60);
    for (int round = 0; round < 6; round++) {
      bool shrink = round > 3;
      for (int i = 0; i < 1500; i++) {
        if (m.p.size() && rng() % 10 < (shrink ? 8 : 3)) {
          size_t j = rng() % m.p.size(); Place p = m.p[j]; CHECK(!t.remove(p.lat, p.lon, name + 5)); CHECK(t.remove(p.lat, p.lon, m.id[j]));
          m.p[j] = m.p.back(); m.id[j] = m.id.back(); m.p.pop_back(); m.id.pop_back();
        } else { Place p = fresh(); t.add(p.lat, p.lon, name); m.p.push_back(p); m.id.push_back(name++); }
      }
      CHECK(t.size() == m.p.size()); queries(t, m, 25);
    }
    if (m.p.size()) { Place p = m.p[0]; Ids out; Reach r = t.widen(p.lat, p.lon, 20, out); CHECK(r.complete && r.found == out.size() && (out.size() >= 20 || r.metres == 2.1e7)); out.clear(); r = t.widen(p.lat, p.lon, 20, out, 1, 2.1e7, 3); CHECK(out.size() <= 3 && r.complete == (t.count(circle(p.lat, p.lon, r.metres)) <= 3)); }
    size_t before = t.bytes(); t.compact(); CHECK(t.size() == m.p.size() && t.bytes() <= before + 64); queries(t, m, 25);
    GeoTrie cold = t; cold.freeze(); cold.freeze(); CHECK(m.p.size() < 1000 || double(cold.bytes()) < 0.6 * double(t.bytes())); queries(cold, m, 40, true); CHECK(throws([&] { cold.add(0, 0, 1); }));
    for (size_t i = 0; i < m.p.size(); i++) { if (i % 2) CHECK(cold.remove(m.p[i].lat, m.p[i].lon, m.id[i])); CHECK(t.remove(m.p[i].lat, m.p[i].lon, m.id[i])); }
    CHECK(t.size() == 0 && t.leaves() == 0 && cold.size() == (m.p.size() + 1) / 2);
  }
  puts("ok");
}
