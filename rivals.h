// The other ways to do the same job. Each takes an Area and returns the ids of a superset of its places.
#pragma once
#include "geotrie.h"
#include "data.h"
#include <absl/container/btree_set.h>
#include <absl/container/flat_hash_map.h>
#include <leveldb/cache.h>
#include <leveldb/db.h>
#include <leveldb/write_batch.h>
#include <sqlite3.h>
#include <filesystem>
#include <numeric>
namespace rivals {
using namespace geotrie;

struct Columns { std::vector<u32> lat, lon, id; }; // 12 bytes per place, in whatever order the index wants
inline Columns columns(const std::vector<Place>& p) { Columns c; for (size_t i = 0; i < p.size(); i++) c.lat.push_back(gridLat(p[i].lat)), c.lon.push_back(u32(gridLon(p[i].lon))), c.id.push_back(u32(i)); return c; }
template <class K> Columns sorted(const Columns& c, const std::vector<K>& by) {
  std::vector<std::pair<K, u32>> o(by.size()); for (size_t i = 0; i < o.size(); i++) o[i] = {by[i], u32(i)};
  std::sort(o.begin(), o.end()); Columns s; for (auto& x : o) s.lat.push_back(c.lat[x.second]), s.lon.push_back(c.lon[x.second]), s.id.push_back(c.id[x.second]); return s;
}
inline void copy(const u32* id, size_t n, Ids& out) { memcpy(out.room(n), id, n * 4); out.grow(n); }
struct Pack { alignas(16) u8 t[16][16]; Pack() : t{} { for (int m = 0; m < 16; m++) { int n = 0; for (int j = 0; j < 4; j++) if (m >> j & 1) { for (int b = 0; b < 4; b++) t[m][n * 4 + b] = u8(j * 4 + b); n++; } } } };
inline const Pack PACK;
// The box test on 32-bit columns, 16 rows at a time. ids == nullptr means the id is the row number.
inline void filter(const u32* lat, const u32* lon, const u32* ids, size_t from, size_t to, const Rect& r, Ids& out) {
  u32* dst = out.room(to - from + 16); u32* p = dst; size_t i = from;
  uint32x4_t a = vdupq_n_u32(r.south), b = vdupq_n_u32(r.north - r.south), c = vdupq_n_u32(r.west), d = vdupq_n_u32(r.east - r.west); const uint32x4_t w = {1, 2, 4, 8}, first = {0, 1, 2, 3};
  auto four = [&](size_t j) { return vandq_u32(vcleq_u32(vsubq_u32(vld1q_u32(lat + j), a), b), vcleq_u32(vsubq_u32(vld1q_u32(lon + j), c), d)); };
  for (; i + 16 <= to; i += 16) {
    uint32x4_t m[4] = {four(i), four(i + 4), four(i + 8), four(i + 12)}; if (!vmaxvq_u32(vorrq_u32(vorrq_u32(m[0], m[1]), vorrq_u32(m[2], m[3])))) continue;
    for (int j = 0; j < 4; j++) { u32 g = vaddvq_u32(vandq_u32(m[j], w)); uint32x4_t v = ids ? vld1q_u32(ids + i + j * 4) : vaddq_u32(vdupq_n_u32(u32(i + j * 4)), first); vst1q_u32(p, vreinterpretq_u32_u8(vqtbl1q_u8(vreinterpretq_u8_u32(v), vld1q_u8(PACK.t[g])))); p += std::popcount(g); }
  }
  for (; i < to; i++) { *p = ids ? ids[i] : u32(i); p += (lat[i] - r.south <= r.north - r.south) & (lon[i] - r.west <= r.east - r.west); }
  out.grow(size_t(p - dst));
}

struct Scan { Columns c; Scan(const std::vector<Place>& p) : c(columns(p)) { c.id = {}; }
  void find(const Area& a, Ids& out, Work* w) const { for (int p = 0; p < a.parts; p++) { filter(c.lat.data(), c.lon.data(), nullptr, 0, c.lat.size(), a.part[p], out); if (w) w->rows += c.lat.size(); } }
  double bytes() const { return double(c.lat.size()) * 8; } };

// A dense uniform grid over the data's own bounding box, row by row, so each grid row is one run of memory.
struct Grid {
  u32 s, w, high, wide; size_t nlat, nlon; std::vector<u32> at; Columns c;
  Grid(const std::vector<Place>& p, double perCell) : c(columns(p)) {
    s = *std::min_element(c.lat.begin(), c.lat.end()); w = *std::min_element(c.lon.begin(), c.lon.end());
    double h = double(*std::max_element(c.lat.begin(), c.lat.end()) - s) + 1, l = double(*std::max_element(c.lon.begin(), c.lon.end()) - w) + 1, mid = (s + h / 2) / 4294967296.0 * M_PI - M_PI / 2;
    double shape = h / (2 * l * std::max(0.2, std::cos(mid))), cells = std::max(1.0, double(p.size()) / perCell); // square on the ground
    nlat = size_t(std::clamp(std::sqrt(cells * shape), 1.0, cells)); nlon = size_t(std::max(1.0, cells / double(nlat))); high = u32(h / double(nlat)) + 1; wide = u32(l / double(nlon)) + 1;
    std::vector<u32> cell(p.size()); at.assign(nlat * nlon + 1, 0); for (size_t i = 0; i < p.size(); i++) at[(cell[i] = u32(size_t((c.lat[i] - s) / high) * nlon + (c.lon[i] - w) / wide)) + 1]++;
    for (size_t i = 1; i < at.size(); i++) at[i] += at[i - 1];
    c = sorted(c, cell);
  }
  void find(const Area& area, Ids& out, Work* k) const {
    for (int p = 0; p < area.parts; p++) { const Rect& r = area.part[p]; if (r.north < s || r.east < w) continue;
      size_t a0 = r.south < s ? 0 : (r.south - s) / high, a1 = std::min<size_t>((r.north - s) / high, nlat - 1), o0 = r.west < w ? 0 : (r.west - w) / wide, o1 = std::min<size_t>((r.east - w) / wide, nlon - 1); if (o0 > o1) continue;
      for (size_t a = a0; a <= a1; a++) { const u32* row = &at[a * nlon]; size_t i = row[o0], j = row[o1 + 1]; if (k) k->jumps++, k->rows += j - i;
        if (a > a0 && a < a1 && o1 > o0 + 1) { size_t x = row[o0 + 1], y = row[o1]; test(i, x, r, out); copy(&c.id[x], y - x, out); test(y, j, r, out); } else test(i, j, r, out); } }
  }
  void test(size_t i, size_t j, const Rect& r, Ids& out) const { if (i < j) filter(c.lat.data(), c.lon.data(), c.id.data(), i, j, r, out); }
  double bytes() const { return double(at.size()) * 4 + double(c.id.size()) * 12; }
};

// Only occupied cells, found by hash. One cell size, so a wide area over many cells walks every occupied cell instead.
struct HashGrid {
  int bits; absl::flat_hash_map<u64, std::pair<u32, u32>> cells; std::vector<u64> keys; Columns c; // lon cells have `bits`, lat cells one fewer: square at the equator
  u64 cell(u32 a, u32 o) const { return u64(a >> (33 - bits)) << 32 | o >> (32 - bits); }
  HashGrid(const std::vector<Place>& p, int bits) : bits(bits), c(columns(p)) {
    std::vector<u64> by; for (size_t i = 0; i < p.size(); i++) by.push_back(cell(c.lat[i], c.lon[i])); c = sorted(c, by); std::sort(by.begin(), by.end());
    for (size_t i = 0, j; i < by.size(); i = j) { for (j = i; j < by.size() && by[j] == by[i]; j++) {} cells[by[i]] = {u32(i), u32(j)}; }
  }
  void find(const Area& area, Ids& out, Work* k) const {
    for (int p = 0; p < area.parts; p++) { const Rect& r = area.part[p]; u64 a = cell(r.south, r.west), b = cell(r.north, r.east); u32 a0 = u32(a >> 32), a1 = u32(b >> 32), o0 = u32(a), o1 = u32(b);
      auto visit = [&](u32 x, u32 y, std::pair<u32, u32> v) { if (k) k->rows += v.second - v.first; if (x > a0 && x < a1 && y > o0 && y < o1) copy(&c.id[v.first], v.second - v.first, out); else filter(c.lat.data(), c.lon.data(), c.id.data(), v.first, v.second, r, out); };
      if ((double(a1 - a0) + 1) * (double(o1 - o0) + 1) > double(cells.size())) { for (auto& [x, v] : cells) if (u32 f = u32(x >> 32), g = u32(x); f >= a0 && f <= a1 && g >= o0 && g <= o1) visit(f, g, v); }
      else for (u64 x = a0; x <= a1; x++) for (u64 y = o0; y <= o1; y++) { if (k) k->jumps++; if (auto f = cells.find(x << 32 | y); f != cells.end()) visit(u32(x), u32(y), f->second); } }
  }
  double bytes() const { return double(cells.capacity()) * 17 + double(c.id.size()) * 12; }
};

// A packed R-tree: places in Hilbert order, sixteen to a node, boxes in columns so one node is four vector tests.
struct RTree {
  Columns c; struct Node { u32 s[16], n[16], w[16], e[16]; }; std::vector<std::vector<Node>> up; // up[0] holds the boxes of runs of 16 places
  static u64 hilbert(u32 x, u32 y) { u64 d = 0; for (u32 s = 1u << 31; s; s >>= 1) { u32 rx = (x & s) != 0, ry = (y & s) != 0; d = d << 2 | ((3 * rx) ^ ry); if (!ry) { if (rx) x = ~x, y = ~y; std::swap(x, y); } } return d; }
  RTree(const std::vector<Place>& p) : c(columns(p)) {
    std::vector<u64> by; for (size_t i = 0; i < p.size(); i++) by.push_back(hilbert(c.lon[i], c.lat[i])); c = sorted(c, by);
    size_t n = (p.size() + 15) / 16;
    for (int level = 0;; level++) { std::vector<Node> v((n + 15) / 16); for (auto& x : v) { std::fill_n(x.s, 16, ~0u); std::fill_n(x.n, 16, 0); std::fill_n(x.w, 16, ~0u); std::fill_n(x.e, 16, 0); }
      for (size_t i = 0; i < n; i++) { Node& x = v[i / 16]; size_t j = i % 16; auto grow = [&](u32 s, u32 t, u32 w, u32 e) { x.s[j] = std::min(x.s[j], s); x.n[j] = std::max(x.n[j], t); x.w[j] = std::min(x.w[j], w); x.e[j] = std::max(x.e[j], e); };
        if (!level) for (size_t k = i * 16; k < std::min((i + 1) * 16, p.size()); k++) grow(c.lat[k], c.lat[k], c.lon[k], c.lon[k]); else { const Node& y = up.back()[i]; for (int k = 0; k < 16; k++) if (y.s[k] <= y.n[k]) grow(y.s[k], y.n[k], y.w[k], y.e[k]); } }
      up.push_back(std::move(v)); n = (n + 15) / 16; if (n <= 1) break; }
  }
  void find(const Area& area, Ids& out, Work* k) const { for (int p = 0; p < area.parts; p++) down(int(up.size()) - 1, 0, area.part[p], out, k); }
  void down(int level, size_t at, const Rect& r, Ids& out, Work* k) const {
    const Node& x = up[size_t(level)][at]; if (k) k->leaves++; u32 meet = 0, in = 0; const uint32x4_t bit = {1, 2, 4, 8}; uint32x4_t s = vdupq_n_u32(r.south), n = vdupq_n_u32(r.north), w = vdupq_n_u32(r.west), e = vdupq_n_u32(r.east);
    for (int j = 0; j < 16; j += 4) { uint32x4_t a = vld1q_u32(x.s + j), b = vld1q_u32(x.n + j), c = vld1q_u32(x.w + j), d = vld1q_u32(x.e + j);
      meet |= vaddvq_u32(vandq_u32(vandq_u32(vandq_u32(vcleq_u32(a, n), vcgeq_u32(b, s)), vandq_u32(vcleq_u32(c, e), vcgeq_u32(d, w))), bit)) << j; in |= vaddvq_u32(vandq_u32(vandq_u32(vandq_u32(vcgeq_u32(a, s), vcleq_u32(b, n)), vandq_u32(vcgeq_u32(c, w), vcleq_u32(d, e))), bit)) << j; }
    for (; meet; meet &= meet - 1) { size_t j = size_t(std::countr_zero(meet)), child = at * 16 + j; size_t f = child << (4 * level + 4), t = std::min((child + 1) << (4 * level + 4), c.id.size());
      if (in >> j & 1) { copy(&c.id[f], t - f, out); if (k) k->rows += t - f; } else if (level) down(level - 1, child, r, out, k); else { filter(c.lat.data(), c.lon.data(), c.id.data(), f, t, r, out); if (k) k->rows += t - f; } }
  }
  double bytes() const { double b = double(c.id.size()) * 12; for (auto& v : up) b += double(v.size() * sizeof(Node)); return b; }
};

// Cells of one level that cover a rectangle, merged where they touch on the curve. finer = 0 gives at most four.
inline void cover(const Rect& r, int finer, std::vector<std::pair<u64, u64>>& c) {
  int s = std::max(0, 32 - std::countl_zero(std::max(r.north - r.south, r.east - r.west)) - finer); c.clear();
  if (s > 31) { c.push_back({0, ~0ull}); return; }
  for (u64 a = r.south >> s; a <= r.north >> s; a++) for (u64 o = r.west >> s; o <= r.east >> s; o++) { u64 k = key(u32(a << s), u32(o << s)); c.push_back({k, k | ((1ull << 2 * s) - 1)}); }
  std::sort(c.begin(), c.end()); size_t n = 1; for (size_t j = 1; j < c.size(); j++) if (c[n - 1].second + 1 == c[j].first) c[n - 1].second = c[j].second; else c[n++] = c[j]; c.resize(n);
}
inline void once(std::vector<std::pair<u64, u64>>& c) { std::sort(c.begin(), c.end()); size_t n = 1; for (size_t j = 1; j < c.size(); j++) if (c[j].first <= c[n - 1].second) c[n - 1].second = std::max(c[n - 1].second, c[j].second); else c[n++] = c[j]; c.resize(n); } // both halves of an area at the date line may want one cell
inline bool inside(u64 k, u64 a, u64 b) { return ((k & LAT) >= (a & LAT)) & ((k & LAT) <= (b & LAT)) & ((k & LON) >= (a & LON)) & ((k & LON) <= (b & LON)); }

// The smallest modern form of the original: one sorted array of 64-bit keys and one of ids.
struct Flat {
  std::vector<u64> k; std::vector<u32> id; int finer; bool test; mutable std::vector<std::pair<u64, u64>> c;
  Flat(const std::vector<Place>& p, int finer, bool test = true) : finer(finer), test(test) { std::vector<std::pair<u64, u32>> v; for (size_t i = 0; i < p.size(); i++) v.push_back({key(p[i].lat, p[i].lon), u32(i)}); std::sort(v.begin(), v.end()); for (auto& x : v) k.push_back(x.first), id.push_back(x.second); }
  size_t lower(u64 x) const { const u64* b = k.data(); size_t n = k.size(); while (n > 1) { size_t h = n / 2; b += (b[h - 1] < x) * h; n -= h; } return size_t(b - k.data()) + (*b < x); }
  void find(const Area& area, Ids& out, Work* w) const {
    for (int p = 0; p < area.parts; p++) { const Rect& r = area.part[p]; u64 a = key(r.south, r.west), b = key(r.north, r.east); cover(r, finer, c);
      if (!test && area.parts == 2) { if (p) continue; std::vector<std::pair<u64, u64>> d; cover(area.part[1], finer, d); for (auto x : d) { bool met = false; for (auto& y : c) if (x.first <= y.second && y.first <= x.second) y = {std::min(x.first, y.first), std::max(x.second, y.second)}, met = true; if (!met) c.push_back(x); } once(c); }
      for (auto [lo, hi] : c) { size_t i = lower(lo), j = i; for (size_t step = 32; j < k.size() && k[j] <= hi; step *= 2) { size_t t = std::min(j + step, k.size()); if (t == k.size() || k[t] > hi) { j = size_t(std::upper_bound(k.begin() + long(j), k.begin() + long(t), hi) - k.begin()); break; } j = t; }
        if (w) w->jumps++, w->rows += j - i; if (!test) { if (i < j) copy(&id[i], j - i, out); continue; }
        u32* to = out.room(j - i + 2); u32* q = to; uint64x2_t m = vdupq_n_u64(LAT), al = vdupq_n_u64(a & LAT), ah = vdupq_n_u64(b & LAT), ol = vdupq_n_u64(a & LON), oh = vdupq_n_u64(b & LON);
        for (; i + 2 <= j; i += 2) { uint64x2_t x = vld1q_u64(&k[i]), y = vandq_u64(x, m), z = vbicq_u64(x, m), in = vandq_u64(vandq_u64(vcgeq_u64(y, al), vcleq_u64(y, ah)), vandq_u64(vcgeq_u64(z, ol), vcleq_u64(z, oh))); *q = id[i]; q += vgetq_lane_u64(in, 0) & 1; *q = id[i + 1]; q += vgetq_lane_u64(in, 1) & 1; }
        if (i < j) { *q = id[i]; q += inside(k[i], a, b); } out.grow(size_t(q - to)); } }
  }
  double bytes() const { return double(k.size()) * 12; }
};

// The same keys in an ordered in-memory set, for the update comparison.
struct BTree {
  absl::btree_set<std::pair<u64, u32>> s; mutable std::vector<std::pair<u64, u64>> c;
  BTree(const std::vector<Place>& p) { for (size_t i = 0; i < p.size(); i++) s.insert({key(p[i].lat, p[i].lon), u32(i)}); }
  void add(double a, double o, u32 i) { s.insert({key(a, o), i}); }
  void remove(double a, double o, u32 i) { s.erase({key(a, o), i}); }
  void find(const Area& area, Ids& out, Work*) const { for (int p = 0; p < area.parts; p++) { const Rect& r = area.part[p]; u64 a = key(r.south, r.west), b = key(r.north, r.east); cover(r, 2, c); for (auto [lo, hi] : c) for (auto i = s.lower_bound({lo, 0}); i != s.end() && i->first <= hi; ++i) { *out.room(1) = i->second; out.grow(inside(i->first, a, b)); } } }
};
// A hash grid whose cells are growing arrays, for the same comparison.
struct LiveGrid {
  struct Row { u32 lat, lon, id; }; int bits; absl::flat_hash_map<u64, std::vector<Row>> m;
  u64 cell(u32 a, u32 o) const { return u64(a >> (33 - bits)) << 32 | o >> (32 - bits); }
  LiveGrid(const std::vector<Place>& p, int bits) : bits(bits) { for (size_t i = 0; i < p.size(); i++) add(p[i].lat, p[i].lon, u32(i)); }
  void add(double a, double o, u32 i) { Row r{gridLat(a), u32(gridLon(o)), i}; m[cell(r.lat, r.lon)].push_back(r); }
  void remove(double a, double o, u32 i) { auto f = m.find(cell(gridLat(a), u32(gridLon(o)))); auto& v = f->second; for (auto& r : v) if (r.id == i) { r = v.back(); v.pop_back(); break; } if (v.empty()) m.erase(f); }
  void find(const Area& area, Ids& out, Work*) const { for (int p = 0; p < area.parts; p++) { const Rect& r = area.part[p]; u64 a = cell(r.south, r.west), b = cell(r.north, r.east); for (u64 x = a >> 32; x <= b >> 32; x++) for (u64 y = u32(a); y <= u32(b); y++) if (auto f = m.find(x << 32 | y); f != m.end()) { u32* to = out.room(f->second.size()); u32* q = to; for (auto& v : f->second) { *q = v.id; q += (v.lat - r.south <= r.north - r.south) & (v.lon - r.west <= r.east - r.west); } out.grow(size_t(q - to)); } } }
};

struct Sqlite { // the stock R-tree extension, 32-bit integer coordinates, in memory, filled in curve order
  sqlite3* db = nullptr; sqlite3_stmt *q = nullptr, *in = nullptr, *del = nullptr; static int s(u32 x) { return int(x ^ 0x80000000u); }
  static void ok(int e) { if (e != SQLITE_OK && e != SQLITE_DONE) { fprintf(stderr, "sqlite %d\n", e); exit(1); } }
  Sqlite(const std::vector<Place>& p) { ok(sqlite3_open(":memory:", &db)); ok(sqlite3_exec(db, "create virtual table t using rtree_i32(id,s,n,w,e)", 0, 0, 0)); ok(sqlite3_prepare_v2(db, "insert into t values(?,?,?,?,?)", -1, &in, 0)); ok(sqlite3_prepare_v2(db, "delete from t where id=?", -1, &del, 0)); ok(sqlite3_prepare_v2(db, "select id from t where s<=? and n>=? and w<=? and e>=?", -1, &q, 0));
    std::vector<std::pair<u64, u32>> v; for (size_t i = 0; i < p.size(); i++) v.push_back({key(p[i].lat, p[i].lon), u32(i)}); std::sort(v.begin(), v.end()); begin(); for (auto& x : v) add(p[x.second].lat, p[x.second].lon, x.second); commit(); }
  ~Sqlite() { sqlite3_finalize(q); sqlite3_finalize(in); sqlite3_finalize(del); sqlite3_close(db); }
  void begin() { ok(sqlite3_exec(db, "begin", 0, 0, 0)); } void commit() { ok(sqlite3_exec(db, "commit", 0, 0, 0)); }
  void add(double a, double o, u32 i) { int x = s(gridLat(a)), y = s(u32(gridLon(o))); sqlite3_bind_int64(in, 1, i); sqlite3_bind_int(in, 2, x); sqlite3_bind_int(in, 3, x); sqlite3_bind_int(in, 4, y); sqlite3_bind_int(in, 5, y); ok(sqlite3_step(in)); sqlite3_reset(in); }
  void remove(double, double, u32 i) { sqlite3_bind_int64(del, 1, i); ok(sqlite3_step(del)); sqlite3_reset(del); }
  void find(const Area& area, Ids& out, Work*) const { for (int p = 0; p < area.parts; p++) { const Rect& r = area.part[p]; sqlite3_bind_int(q, 1, s(r.north)); sqlite3_bind_int(q, 2, s(r.south)); sqlite3_bind_int(q, 3, s(r.east)); sqlite3_bind_int(q, 4, s(r.west)); while (sqlite3_step(q) == SQLITE_ROW) { *out.room(1) = u32(sqlite3_column_int64(q, 0)); out.grow(1); } sqlite3_reset(q); } }
  double bytes() const { sqlite3_stmt* t; ok(sqlite3_prepare_v2(db, "select page_count*page_size from pragma_page_count,pragma_page_size", -1, &t, 0)); sqlite3_step(t); double b = sqlite3_column_double(t, 0); sqlite3_finalize(t); return b; }
};

// The original on LevelDB, doing what it meant to: twelve base-16 characters, "~", the reference, and the query's own
// cell plus up to three neighbours at the finest resolution where they cover the area. It hands back whole cells.
// `tuned` stores a 12-byte binary key instead, covers with smaller cells, and tests each key against the rectangle.
struct Level {
  leveldb::DB* db = nullptr; leveldb::Options o; std::string dir; bool tuned; mutable std::vector<std::pair<u64, u64>> c;
  static std::string big(u64 k, int n) { std::string s; for (int i = 0; i < n; i++) s += char(k >> (56 - 8 * i)); return s; }
  static std::string hex(u64 k, int n) { std::string s; for (int i = 0; i < n; i++) s += "0123456789abcdef"[k >> (60 - 4 * i) & 15]; return s; }
  std::string name(double a, double b, u32 i) const { u64 k = key(a, b); return tuned ? big(k, 8) + big(u64(i) << 32, 4) : hex(k, 12) + "~" + std::to_string(i); }
  Level(const std::vector<Place>& p, bool tuned) : tuned(tuned) {
    dir = (std::filesystem::temp_directory_path() / ("geotrie-level-" + std::to_string(getpid()) + (tuned ? "b" : "a"))).string(); leveldb::DestroyDB(dir, {}); o.create_if_missing = true; o.block_cache = leveldb::NewLRUCache(512 << 20); o.write_buffer_size = 64 << 20; if (!leveldb::DB::Open(o, dir, &db).ok()) { fprintf(stderr, "leveldb\n"); exit(1); }
    leveldb::WriteBatch b; for (size_t i = 0; i < p.size(); i++) { b.Put(name(p[i].lat, p[i].lon, u32(i)), ""); if (i % 1000 == 999 || i + 1 == p.size()) { db->Write({}, &b); b.Clear(); } } db->CompactRange(nullptr, nullptr); }
  ~Level() { delete db; delete o.block_cache; leveldb::DestroyDB(dir, {}); }
  void add(double a, double b, u32 i) { db->Put({}, name(a, b, i), ""); } void remove(double a, double b, u32 i) { db->Delete({}, name(a, b, i)); }
  void find(const Area& area, Ids& out, Work* w) const {
    std::unique_ptr<leveldb::Iterator> it(db->NewIterator({}));
    for (int p = 0; p < area.parts; p++) { const Rect& r = area.part[p]; u64 a = key(r.south, r.west), b = key(r.north, r.east);
      if (tuned) { cover(r, 2, c); for (auto [lo, hi] : c) { if (w) w->jumps++; for (it->Seek(big(lo, 8)); it->Valid(); it->Next()) { u64 k; memcpy(&k, it->key().data(), 8); k = __builtin_bswap64(k); if (k > hi) break; if (w) w->rows++; u32 i; memcpy(&i, it->key().data() + 8, 4); *out.room(1) = __builtin_bswap32(i); out.grow(inside(k, a, b)); } } continue; }
      if (!p) c.clear();
      int s = std::max(8, (33 - std::countl_zero(std::max(r.north - r.south, r.east - r.west))) / 2 * 2); // whole characters only
      if (s > 31) c.push_back({0, ~0ull}); else for (u64 x = r.south >> s; x <= r.north >> s; x++) for (u64 y = r.west >> s; y <= r.east >> s; y++) { u64 k = key(u32(x << s), u32(y << s)); c.push_back({k, k | ((1ull << 2 * s) - 1)}); }
      if (p + 1 < area.parts) continue;
      once(c); for (auto [x, y] : c) { std::string lo = hex(x, 12), hi = hex(y, 12) + "~~"; /* past every reference */ if (w) w->jumps++; for (it->Seek(lo); it->Valid() && it->key().compare(hi) <= 0; it->Next()) { if (w) w->rows++; *out.room(1) = u32(strtoul(it->key().data() + 13, nullptr, 10)); out.grow(1); } } }
  }
  double bytes() const { double b = 0; for (auto& f : std::filesystem::directory_iterator(dir)) if (f.path().extension() == ".ldb") b += double(f.file_size()); return b; }
};
} // namespace rivals
