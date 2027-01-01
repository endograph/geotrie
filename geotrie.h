// GeoTrie: a coarse location filter. Give it an area, get back the ids of every place in it and a few just outside.
//
//   geotrie::GeoTrie t(lat, lon, n);              // ids are 0..n-1, or pass your own
//   t.add(35.68, 139.76, 7);  t.remove(35.68, 139.76, 7);
//   geotrie::Ids out;                             // reuse it: clear() keeps the memory
//   t.find(geotrie::circle(35.68, 139.76, 500), out);   // metres
//   t.find(geotrie::box(35, 139, 36, 140), out);        // south, west, north, east
//
// Contract: every place inside the area is returned, once. Places just outside may be returned too. See README.md.
#pragma once
#include <arm_neon.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace geotrie {
using u8 = uint8_t; using u32 = uint32_t; using u64 = uint64_t;

// ---- Keys: latitude and longitude on a 32-bit grid, interleaved, latitude first. ----
constexpr u64 LAT = 0xaaaaaaaaaaaaaaaaull, LON = ~LAT;
inline u64 spread(u32 v) {
  u64 x = v;
  x = (x | x << 16) & 0x0000ffff0000ffffull; x = (x | x << 8) & 0x00ff00ff00ff00ffull;
  x = (x | x << 4) & 0x0f0f0f0f0f0f0f0full; x = (x | x << 2) & 0x3333333333333333ull;
  return (x | x << 1) & LON;
}
inline u32 squash(u64 x) {
  x &= LON;
  x = (x | x >> 1) & 0x3333333333333333ull; x = (x | x >> 2) & 0x0f0f0f0f0f0f0f0full;
  x = (x | x >> 4) & 0x00ff00ff00ff00ffull; x = (x | x >> 8) & 0x0000ffff0000ffffull;
  return u32(x | x >> 16);
}
inline u64 key(u32 lat, u32 lon) { return spread(lat) << 1 | spread(lon); }
inline bool valid(double lat, double lon) { return std::fabs(lat) <= 90 && std::fabs(lon) <= 180; } // false for NaN
// Both only ever round down, so a <= b survives the grid. Longitude 180 becomes -180, the same meridian.
inline u32 gridLat(double lat) { return u32(std::min(4294967295.0, (lat + 90) * (4294967296.0 / 180))); }
inline u64 gridLon(double lon) { return u64((lon + 180) * (4294967296.0 / 360)); } // 0 to 2^32 inclusive
inline u64 key(double lat, double lon) { return key(gridLat(lat), u32(gridLon(lon))); }
inline double latOf(u64 k) { return (squash(k >> 1) + 0.5) * (180 / 4294967296.0) - 90; } // centre of the grid cell, within
inline double lonOf(u64 k) { return (squash(k) + 0.5) * (360 / 4294967296.0) - 180; }     // 2.1e-8 and 4.2e-8 degrees

// ---- Areas: one rectangle on the grid, or two when it crosses the date line. ----
struct Rect { u32 south, north, west, east; }; // inclusive
struct Area { Rect part[2]; int parts; };

// All latitudes south..north and longitudes from west eastward to east, edges included. west > east crosses the date line.
inline Area box(double south, double west, double north, double east) {
  if (!valid(south, west) || !valid(north, east) || south > north) throw std::invalid_argument("geotrie::box");
  u64 w = gridLon(west), e = gridLon(east) + (west > east ? 1ull << 32 : 0);
  u32 s = gridLat(south), n = gridLat(north);
  if (e - w >= (1ull << 32) - 1) return {{{s, n, 0, ~0u}, {}}, 1};
  if (w >> 32) w -= 1ull << 32, e -= 1ull << 32; // started at 180
  if (e >> 32) return {{{s, n, u32(w), ~0u}, {s, n, 0, u32(e)}}, 2};
  return {{{s, n, u32(w), u32(e)}, {}}, 1};
}

// The smallest box around every point within `metres` by great circle on a sphere of radius 6,371,008.8 m.
inline Area circle(double lat, double lon, double metres) {
  if (!valid(lat, lon) || !(metres >= 0)) throw std::invalid_argument("geotrie::circle");
  constexpr double degree = M_PI / 180, slack = 1e-7; // 1 cm, far above every rounding error here
  double r = std::min(metres / 6371008.8, M_PI), south = lat - r / degree - slack, north = lat + r / degree + slack, wide = 360;
  if (south > -90 && north < 90) wide = std::asin(std::min(1.0, std::sin(r) / std::cos(lat * degree))) / degree + slack; // no pole inside
  south = std::max(south, -90.0); north = std::min(north, 90.0);
  if (wide >= 180) return box(south, -180, north, 180);
  double w = lon - wide, e = lon + wide;
  return box(south, w < -180 ? w + 360 : w, north, e > 180 ? e - 360 : e);
}

// ---- Results: a growing array that does not clear memory it is about to fill. ----
class Ids {
  std::unique_ptr<u32[]> p; size_t n = 0, cap = 0;
public:
  size_t size() const { return n; }
  const u32* begin() const { return p.get(); }
  const u32* end() const { return p.get() + n; }
  u32 operator[](size_t i) const { return p[i]; }
  void clear() { n = 0; }
  void grow(size_t by) { n += by; }
  void cut(size_t to) { n = std::min(n, to); }
  u32* room(size_t more) { // at least this many writable slots at the end
    if (n + more > cap) { cap = std::max(n + more, cap * 2); std::unique_ptr<u32[]> q(new u32[cap]); if (n) memcpy(q.get(), p.get(), n * 4); p = std::move(q); }
    return p.get() + n;
  }
};

struct Work { size_t leaves = 0, jumps = 0, rows = 0; }; // leaves looked at, directory searches, rows read
struct Reach { double metres; size_t found; bool complete; }; // complete: every place within `metres` was returned

// ---- The index ----
// A leaf is one cell of the trie: the longest key prefix its rows share. Leaves are sorted by prefix and no two
// overlap. A row is its id, its full key, and the next 8 bits of each axis after the prefix. Searches read only the
// 8-bit columns and the ids. Rows in a leaf are in no order, so an add appends and a remove swaps in the last row.
// Any number of threads may search at once. Nothing may search during a change.
#ifndef GEOTRIE_LEAF
#define GEOTRIE_LEAF 256 // rows, a multiple of 16
#endif
class GeoTrie {
public:
  static constexpr u32 LEAF = GEOTRIE_LEAF;

  GeoTrie() = default;
  GeoTrie(const double* lat, const double* lon, size_t n, const u32* ids = nullptr) {
    std::vector<Row> v(n);
    for (size_t i = 0; i < n; i++) v[i] = {checked(lat[i], lon[i]), ids ? ids[i] : u32(i)};
    build(v);
  }

  // Ids belong to the caller. The same place and id added twice is held twice, and each remove takes one away.
  void add(double lat, double lon, u32 i) {
    u64 k = checked(lat, lon);
    if (frozen) throw std::logic_error("geotrie: add after freeze");
    rows++;
    size_t x = size_t(std::upper_bound(start.begin(), start.end(), k) - start.begin()); // leaf x - 1 starts at or before k
    if (x && k <= end(x - 1)) return insert(x - 1, k, i, leaf[x - 1].depth);
    // Between two leaves. Stretch the one with the longer shared prefix, unless its new cell would swallow another leaf.
    int before = x ? std::countl_zero(k ^ start[x - 1]) : -1, after = x < start.size() ? std::countl_zero(k ^ start[x]) : -1;
    int depth = std::max(before, after); size_t y = before > after ? x - 1 : x;
    if (depth >= 0) {
      u64 lo = k & ~under(depth), hi = k | under(depth);
      bool swallows = before > after ? x > 1 && start[x - 2] >= lo : x + 1 < start.size() && start[x + 1] <= hi;
      if (!swallows) return insert(y, k, i, depth);
    }
    Leaf l{take(16), 0, 16, 64}; put(l, k, i);
    start.insert(start.begin() + long(x), k); leaf.insert(leaf.begin() + long(x), l);
  }

  // Needs the position it was added at. False if there is no such row.
  bool remove(double lat, double lon, u32 i) {
    if (!valid(lat, lon)) return false;
    u64 k = key(lat, lon); size_t x = seek(k);
    if (x == start.size() || start[x] > k) return false;
    Leaf& l = leaf[x]; u8 a, o; short8(k, l.depth, a, o);
    for (u32 j = 0; j < l.count; j += 16) {
      uint32x4_t w = vdupq_n_u32(i); const u32* v = &id[l.at + j];
      uint32x4_t hit = vorrq_u32(vorrq_u32(vceqq_u32(vld1q_u32(v), w), vceqq_u32(vld1q_u32(v + 4), w)), vorrq_u32(vceqq_u32(vld1q_u32(v + 8), w), vceqq_u32(vld1q_u32(v + 12), w)));
      if (!vmaxvq_u32(hit)) continue;
      for (u32 s = l.at + j; s < l.at + std::min(j + 16, l.count); s++) {
        if (id[s] != i || (frozen ? lat8[s] != a || lon8[s] != o : full[s] != k)) continue;
        u32 last = l.at + --l.count;
        id[s] = id[last]; lat8[s] = lat8[last]; lon8[s] = lon8[last]; if (!frozen) full[s] = full[last];
        if (!l.count) { give(l.at, l.cap); start.erase(start.begin() + long(x)); leaf.erase(leaf.begin() + long(x)); }
        rows--; return true;
      }
    }
    return false;
  }

  // Appends the ids. Order means nothing.
  void find(const Area& area, Ids& out, Work* w = nullptr) const {
    u32 from = 0, to = 0; // whole leaves waiting to be copied: a fresh build lays neighbours end to end
    auto flush = [&] { if (from < to) { memcpy(out.room(to - from), &id[from], (to - from) * size_t(4)); out.grow(to - from); } from = to = 0; };
    walk(area, w, [&](const Leaf& l) { if (l.at != to) { flush(); from = l.at; } to = l.at + l.count; },
      [&](size_t x, int half) {
        const Leaf& l = leaf[x]; const u32* v = &id[l.at]; u32* dst = out.room(l.count + 16); u32* p = dst;
        test(x, area, half, [&](u32 i, uint8x16_t m) {
          static constexpr u8 weight[16] = {1, 2, 4, 8, 1, 2, 4, 8, 1, 2, 4, 8, 1, 2, 4, 8};
          m = vandq_u8(m, vld1q_u8(weight)); m = vpaddq_u8(m, m); m = vpaddq_u8(m, m); // four bits per four rows
          u32 g = vgetq_lane_u32(vreinterpretq_u32_u8(m), 0); if (!g) return;
          for (int j = 0; j < 4; j++, g >>= 8) { // slide the kept ids to the front
            uint8x16_t four = vreinterpretq_u8_u32(vld1q_u32(v + i + j * 4));
            vst1q_u32(p, vreinterpretq_u32_u8(vqtbl1q_u8(four, vld1q_u8(PACK.t[g & 15])))); p += std::popcount(g & 15);
          }
        });
        out.grow(size_t(p - dst));
      });
    flush();
  }

  // How many ids find() would append.
  size_t count(const Area& area, Work* w = nullptr) const {
    size_t n = 0;
    walk(area, w, [&](const Leaf& l) { n += l.count; },
      [&](size_t x, int half) { test(x, area, half, [&](u32, uint8x16_t m) { n += vaddvq_u8(vshrq_n_u8(m, 7)); }); });
    return n;
  }

  // Calls f(id, lat, lon) for each place in the area, tested on full keys: the exact rectangle to the last grid step.
  // Coordinates are within 2.1e-8 and 4.2e-8 degrees of what was added, so seven decimals round back unchanged.
  template <class F> void each(const Area& area, F f) const {
    if (frozen) throw std::logic_error("geotrie: each after freeze");
    auto all = [&](const Leaf& l) { for (u32 s = l.at; s < l.at + l.count; s++) f(id[s], latOf(full[s]), lonOf(full[s])); };
    walk(area, nullptr, all, [&](size_t x, int half) {
      const Leaf& l = leaf[x]; const Rect& r = area.part[half]; u64 a = key(r.south, r.west), b = key(r.north, r.east);
      for (u32 s = l.at; s < l.at + l.count; s++) if (within(full[s], full[s], a, b)) f(id[s], latOf(full[s]), lonOf(full[s]));
    });
  }

  // The original's search: start small and keep doubling until there are `enough` places or the circle is `to` metres.
  // Returns no more than `most`. Nearest first is not promised, and a cut-off answer is an arbitrary part of the area.
  Reach widen(double lat, double lon, size_t enough, Ids& out, double from = 100, double to = 2.1e7, size_t most = SIZE_MAX) const {
    if (!(from > 0) || !(to >= from)) throw std::invalid_argument("geotrie::widen");
    double m = from; while (m < to && count(circle(lat, lon, m)) < enough) m = std::min(m * 2, to);
    size_t old = out.size(); find(circle(lat, lon, m), out);
    size_t n = out.size() - old; if (n > most) out.cut(old + most);
    return {m, std::min(n, most), n <= most};
  }

  // Repacks every leaf, as if built again. Worth it after most places have been replaced.
  void compact() {
    if (frozen) throw std::logic_error("geotrie: compact after freeze");
    std::vector<Row> v; v.reserve(rows);
    for (const Leaf& l : leaf) for (u32 s = l.at; s < l.at + l.count; s++) v.push_back({full[s], id[s]});
    *this = GeoTrie(); build(v);
  }
  // Repacks and drops the full keys, 8 of about 15 bytes per place. Searches are unchanged and remove() still works,
  // matching the position to the leaf's 8-bit step. add(), each() and compact() throw.
  void freeze() { if (!frozen) { compact(); std::vector<u64>().swap(full); frozen = true; } }

  size_t size() const { return rows; }
  size_t leaves() const { return leaf.size(); }
  size_t bytes() const { // held from the allocator, spare capacity included
    size_t b = sizeof *this + start.capacity() * 8 + leaf.capacity() * sizeof(Leaf) + lat8.capacity() + lon8.capacity() + id.capacity() * 4 + full.capacity() * 8 + spare.capacity() * sizeof(spare[0]);
    for (auto& s : spare) b += s.capacity() * 4;
    return b;
  }

private:
  struct Row { u64 k; u32 id; };
  struct Leaf { u32 at, count, cap; u8 depth; }; // first slot, rows, slots, prefix bits
  std::vector<u64> start;                        // the lowest key in each leaf's cell, ascending
  std::vector<Leaf> leaf;
  std::vector<u8> lat8, lon8; std::vector<u32> id; std::vector<u64> full; // by slot
  std::vector<std::vector<u32>> spare;           // freed blocks of 16, 32, 48... slots
  size_t rows = 0; bool frozen = false;

  struct Pack { alignas(16) u8 t[16][16]; };
  static constexpr Pack PACK = [] { Pack p{}; for (int m = 0; m < 16; m++) { int n = 0; for (int j = 0; j < 4; j++) if (m >> j & 1) { for (int b = 0; b < 4; b++) p.t[m][n * 4 + b] = u8(j * 4 + b); n++; } } return p; }();

  static u64 checked(double lat, double lon) { if (!valid(lat, lon)) throw std::invalid_argument("geotrie: coordinate out of range"); return key(lat, lon); }
  static u64 under(int depth) { return depth > 63 ? 0 : ~0ull >> depth; } // the key bits below a prefix
  static u32 blocks(size_t n) { return u32((n + 15) / 16 * 16); }
  u64 end(size_t x) const { return start[x] | under(leaf[x].depth); }

  // ---- Searching ----
  // Comparing the bits of one axis at a time orders keys by that axis without taking them apart.
  static bool meets(u64 lo, u64 hi, u64 a, u64 b) { // does cell lo..hi meet the rectangle with corners a and b
    return ((lo & LAT) <= (b & LAT)) & ((lo & LON) <= (b & LON)) & ((hi & LAT) >= (a & LAT)) & ((hi & LON) >= (a & LON));
  }
  static bool within(u64 lo, u64 hi, u64 a, u64 b) {
    return ((lo & LAT) >= (a & LAT)) & ((lo & LON) >= (a & LON)) & ((hi & LAT) <= (b & LAT)) & ((hi & LON) <= (b & LON));
  }
  size_t seek(u64 k) const { // the first leaf that ends at or after k
    const u64* b = start.data(); size_t n = start.size(); if (!n) return 0;
    while (n > 1) { size_t h = n / 2; b += (b[h] <= k) * h; n -= h; }
    size_t x = size_t(b - start.data()); return x + (end(x) < k);
  }
  // The smallest key above k inside the rectangle, for k outside it with a < k < b. Tropf and Herzog, 1981.
  static u64 next(u64 k, u64 a, u64 b) {
    u64 best = b;
    for (int i = 63 - std::countl_zero((k ^ a) | (k ^ b)); i >= 0; i--) {
      u64 bit = 1ull << i, rest = (i & 1 ? LAT : LON) & (bit - 1); // the lower bits of the same axis
      switch ((k >> i & 1) << 2 | (a >> i & 1) << 1 | (b >> i & 1)) {
        case 1: best = (a & ~rest) | bit; b = (b | rest) & ~bit; break;
        case 3: return a;
        case 4: return best;
        case 5: a = (a & ~rest) | bit; break;
      }
    }
    return best;
  }
  // Every leaf that meets the area, in curve order: whole(leaf) if it lies inside, part(leaf number, 0 or 1 for which rectangle) if not.
  // Steps past up to 16 leaves outside the area, then works out where the curve comes back in and jumps there.
  template <class Whole, class Part> void walk(const Area& area, Work* w, Whole whole, Part part) const {
    for (int p = 0; p < area.parts; p++) {
      const Rect& r = area.part[p]; u64 a = key(r.south, r.west), b = key(r.north, r.east);
      size_t x = seek(a), n = start.size(); if (w) w->jumps++;
      for (int missed = 0; x < n && start[x] <= b;) {
        u64 hi = end(x); if (w) w->leaves++;
        if (meets(start[x], hi, a, b)) {
          if (w) w->rows += leaf[x].count;
          if (within(start[x], hi, a, b)) whole(leaf[x]); else part(x, p);
          x++; missed = 0;
        } else if (++missed <= 16 || hi >= b) x++;
        else {
          u64 k = hi + 1; missed = 0;
          x = seek(within(k, k, a, b) ? k : next(k, a, b)); if (w) w->jumps++;
        }
      }
    }
  }
  // The rectangle's span on one axis in a cell's 8-bit steps, rounded outward. Steps below the grid are zeros.
  static std::pair<u8, u8> steps(u32 cell, int bits, u32 from, u32 to) {
    u32 last = bits > 31 ? 0 : ~0u >> bits;
    u32 a = from > cell ? from - cell : 0, b = std::min(to - cell, last); int s = 24 - bits;
    return s >= 0 ? std::pair<u8, u8>{a >> s, b >> s} : std::pair<u8, u8>{a << -s, b << -s};
  }
  template <class F> void test(size_t x, const Area& area, int half, F f) const { // f(first row, mask of 16 rows)
    const Leaf& l = leaf[x]; const Rect& r = area.part[half];
    auto [s, n] = steps(squash(start[x] >> 1), (l.depth + 1) / 2, r.south, r.north);
    auto [w, e] = steps(squash(start[x]), l.depth / 2, r.west, r.east);
    if (half && squash(end(x)) >= area.part[0].west) { // this leaf meets both halves: leave out the
      u8 taken = steps(squash(start[x]), l.depth / 2, area.part[0].west, ~0u).first; // steps the first one returned
      if (taken <= w) return;
      e = std::min(e, u8(taken - 1));
    }
    uint8x16_t a = vdupq_n_u8(s), c = vdupq_n_u8(u8(n - s)), o = vdupq_n_u8(w), d = vdupq_n_u8(u8(e - w));
    const u8* la = &lat8[l.at]; const u8* lo = &lon8[l.at];
    static constexpr u8 tail[32] = {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255};
    for (u32 i = 0; i < l.count; i += 16) {
      uint8x16_t m = vandq_u8(vcleq_u8(vsubq_u8(vld1q_u8(la + i), a), c), vcleq_u8(vsubq_u8(vld1q_u8(lo + i), o), d));
      if (l.count - i < 16) m = vandq_u8(m, vld1q_u8(tail + 16 - (l.count - i)));
      f(i, m);
    }
  }

  // ---- Changing ----
  static void short8(u64 k, int depth, u8& a, u8& o) { // the 8 bits of each axis that follow the prefix
    u32 x = depth > 63 ? 0 : u32(k << depth >> 48); u8 first = u8(squash(x >> 1)), second = u8(squash(x));
    a = depth & 1 ? second : first; o = depth & 1 ? first : second;
  }
  u32 take(u32 cap) { // a block of slots. Vectors may read up to 15 past any row, so the last 16 are never used
    size_t c = cap / 16; if (cap % 16 == 0 && c < spare.size() && !spare[c].empty()) { u32 at = spare[c].back(); spare[c].pop_back(); return at; }
    size_t at = id.size() - (id.empty() ? 0 : 16), n = at + cap + 16; if (n > UINT32_MAX) throw std::length_error("geotrie: too many places");
    if (n > id.capacity()) { size_t to = n + n / 8; lat8.reserve(to); lon8.reserve(to); id.reserve(to); full.reserve(to); }
    lat8.resize(n); lon8.resize(n); id.resize(n); full.resize(n); return u32(at);
  }
  void give(u32 at, u32 cap) { // blocks from a build have odd sizes: what is left over sixteens is lost until compact()
    cap = cap / 16 * 16; if (!cap) return;
    if (spare.empty()) spare.resize(LEAF / 16 + 1);
    for (; cap > LEAF; at += LEAF, cap -= LEAF) spare[LEAF / 16].push_back(at);
    spare[cap / 16].push_back(at);
  }
  void put(Leaf& l, u64 k, u32 i) { u32 s = l.at + l.count++; short8(k, l.depth, lat8[s], lon8[s]); id[s] = i; full[s] = k; }

  void insert(size_t x, u64 k, u32 i, int depth) { // into leaf x, whose cell becomes the one of `depth` bits around k
    Leaf& l = leaf[x];
    if (l.count >= LEAF && depth < 64) { // 64: a pile on one grid point. It cannot split, so it just grows
      u64 differ = 0; for (u32 s = l.at; s < l.at + l.count; s++) differ |= full[s] ^ k;
      if (differ) return split(x, k, i, std::countl_zero(differ));
      depth = 64;
    }
    if (l.count == l.cap) {
      u32 cap = blocks(l.cap + (l.cap > LEAF ? l.cap / 4 : 1)), at = take(cap);
      std::copy_n(&lat8[l.at], l.count, &lat8[at]); std::copy_n(&lon8[l.at], l.count, &lon8[at]);
      std::copy_n(&id[l.at], l.count, &id[at]); std::copy_n(&full[l.at], l.count, &full[at]);
      give(l.at, l.cap); l.at = at; l.cap = cap;
    }
    if (depth != l.depth) { l.depth = u8(depth); start[x] = k & ~under(depth); for (u32 s = l.at; s < l.at + l.count; s++) short8(full[s], depth, lat8[s], lon8[s]); }
    put(l, k, i);
  }
  void split(size_t x, u64 k, u32 i, int depth) { // on the first bit that differs, then shrink both halves to fit
    Leaf old = leaf[x]; std::vector<Row> side[2]; u64 bit = 1ull << (63 - depth);
    for (u32 s = old.at; s < old.at + old.count; s++) side[(full[s] & bit) != 0].push_back({full[s], id[s]});
    side[(k & bit) != 0].push_back({k, i}); give(old.at, old.cap);
    Leaf made[2]; u64 from[2];
    for (int h = 0; h < 2; h++) {
      u64 differ = 0; for (Row& r : side[h]) differ |= r.k ^ side[h][0].k;
      int d = differ ? std::countl_zero(differ) : 64; u32 cap = blocks(side[h].size());
      made[h] = {take(cap), 0, cap, u8(d)}; from[h] = side[h][0].k & ~under(d);
      for (Row& r : side[h]) put(made[h], r.k, r.id);
    }
    start[x] = from[0]; leaf[x] = made[0];
    start.insert(start.begin() + long(x) + 1, from[1]); leaf.insert(leaf.begin() + long(x) + 1, made[1]);
  }
  void build(std::vector<Row>& v) {
    std::sort(v.begin(), v.end(), [](const Row& a, const Row& b) { return a.k != b.k ? a.k < b.k : a.id < b.id; });
    rows = v.size();
    std::vector<std::pair<size_t, size_t>> todo, cells; if (rows) todo.push_back({0, rows});
    while (!todo.empty()) { // halve cells until each holds a leaf's worth
      auto [i, j] = todo.back(); todo.pop_back(); u64 differ = v[i].k ^ v[j - 1].k;
      if (j - i <= LEAF || !differ) { cells.push_back({i, j}); continue; }
      u64 mid = v[j - 1].k & ~under(std::countl_zero(differ) + 1);
      size_t m = size_t(std::lower_bound(v.begin() + long(i), v.begin() + long(j), mid, [](const Row& a, u64 k) { return a.k < k; }) - v.begin());
      todo.push_back({m, j}); todo.push_back({i, m});
    }
    size_t slots = rows + 16; if (slots > UINT32_MAX) throw std::length_error("geotrie: too many places");
    start.reserve(cells.size()); leaf.reserve(cells.size()); lat8.reserve(slots); lon8.reserve(slots); id.reserve(slots); full.reserve(slots);
    for (auto [i, j] : cells) {
      u64 differ = v[i].k ^ v[j - 1].k; int depth = differ ? std::countl_zero(differ) : 64; u32 cap = u32(j - i);
      Leaf l{take(cap), 0, cap, u8(depth)}; for (size_t s = i; s < j; s++) put(l, v[s].k, v[s].id);
      start.push_back(v[i].k & ~under(depth)); leaf.push_back(l);
    }
  }
};
} // namespace geotrie
