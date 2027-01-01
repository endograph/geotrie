// The measurements that picked the design, on one flat sorted array of 64-bit interleaved keys.
// lab places.tsv|world > csv     One section per question. Single thread, one thing timed at a time.
#include "data.h"
#include <arm_neon.h>
#include <numeric>
using namespace std;
using u64 = uint64_t; using u32 = uint32_t; using u16 = uint16_t; using u8 = uint8_t;

static u64 spread(u32 v) { u64 x = v; x = (x | x << 16) & 0xffff0000ffffull; x = (x | x << 8) & 0xff00ff00ff00ffull; x = (x | x << 4) & 0x0f0f0f0f0f0f0f0full; x = (x | x << 2) & 0x3333333333333333ull; return (x | x << 1) & 0x5555555555555555ull; }
static u32 squash(u64 x) { x &= 0x5555555555555555ull; x = (x | x >> 1) & 0x3333333333333333ull; x = (x | x >> 2) & 0x0f0f0f0f0f0f0f0full; x = (x | x >> 4) & 0x00ff00ff00ff00ffull; x = (x | x >> 8) & 0xffff0000ffffull; return u32(x | x >> 16); }
static u64 key(u32 a, u32 o) { return spread(a) << 1 | spread(o); }
static u32 qa(double a) { return u32(min(4294967295.0, floor((a + 90) / 180 * 4294967296.0))); }
static u32 qo(double o) { return u32(u64(floor((o + 180) / 360 * 4294967296.0))); }

static vector<u64> K;
static volatile u64 sink;

static size_t branchless(const u64* k, size_t n, u64 x) { // first index with k[i] >= x
  const u64* b = k; while (n > 1) { size_t h = n / 2; b += (b[h - 1] < x) * h; n -= h; } return size_t(b - k) + (n && *b < x);
}
struct Eytzinger { vector<u64> e; vector<u32> r; size_t n;
  size_t fill(const vector<u64>& s, size_t i, size_t k) { if (k <= n) { i = fill(s, i, 2 * k); e[k] = s[i]; r[k] = u32(i++); i = fill(s, i, 2 * k + 1); } return i; }
  Eytzinger(const vector<u64>& s) : e(s.size() + 1), r(s.size() + 1), n(s.size()) { r[0] = u32(n); fill(s, 0, 1); }
  size_t find(u64 x) const { size_t k = 1; while (k <= n) { __builtin_prefetch(&e[min(k * 16, n)]); k = 2 * k + (e[k] < x); } k >>= __builtin_ffsll(~k); return r[k]; } };
struct Radix { u64 lo; int shift; vector<u32> t; const vector<u64>& s; // top bits below the common prefix
  Radix(const vector<u64>& s, size_t slots) : lo(s[0]), s(s) { u64 span = s.back() - lo; shift = 0; while (span >> shift >= slots) shift++; t.assign((span >> shift) + 2, 0); for (u64 x : s) t[((x - lo) >> shift) + 1]++; for (size_t i = 1; i < t.size(); i++) t[i] += t[i - 1]; }
  size_t find(u64 x) const { if (x <= lo) return 0; u64 i = (x - lo) >> shift; if (i + 1 >= t.size()) return s.size(); return t[i] + branchless(&s[0] + t[i], t[i + 1] - t[i], x); } };
struct Learned { // greedy piecewise lines with error at most E, then a search of 2E + 2 keys
  static constexpr int E = 32; struct Seg { u64 x; double slope; u32 at; }; vector<Seg> g; vector<u64> gx; const vector<u64>& s;
  Learned(const vector<u64>& s) : s(s) { size_t i = 0, n = s.size(); while (i < n) { double lo = 0, hi = 1e300; size_t j = i + 1; for (; j < n; j++) { double dx = double(s[j] - s[i]), dy = double(j - i); if (dx == 0) { if (dy > E) break; continue; } double a = max(lo, (dy - E) / dx), b = min(hi, (dy + E) / dx); if (a > b) break; lo = a; hi = b; } g.push_back({s[i], hi > 1e299 ? lo : (lo + hi) / 2, u32(i)}); gx.push_back(s[i]); i = j; } }
  size_t find(u64 x) const { if (x <= s[0]) return 0; size_t i = branchless(gx.data(), gx.size(), x + 1) - 1; if (g[i].x == x) while (i && g[i - 1].x == x) i--; if (g[i].x == x) { size_t p = g[i].at; while (p && s[p - 1] == x) p--; return p; }
    size_t end = i + 1 < g.size() ? g[i + 1].at : s.size(); double p = g[i].at + g[i].slope * double(x - g[i].x); size_t a = size_t(max(double(g[i].at), p - E - 1)), b = min(end, size_t(min(double(end), p + E + 2))); a = min(a, b); return a + branchless(&s[a], b - a, x); } };
struct Sparse { vector<u64> head; const vector<u64>& s; static constexpr size_t B = 128;
  Sparse(const vector<u64>& s) : s(s) { for (size_t i = 0; i < s.size(); i += B) head.push_back(s[i]); }
  size_t find(u64 x) const { size_t i = branchless(head.data(), head.size(), x); if (!i) return 0; size_t a = (i - 1) * B; return a + branchless(&s[a], min(B, s.size() - a), x); } };

template <class F> void lookup(const char* set, const char* name, double bytes, const vector<u64>& q, F f) {
  for (u64 x : q) if (f(x) != size_t(lower_bound(K.begin(), K.end(), x) - K.begin())) { fprintf(stderr, "%s is wrong\n", name); exit(1); }
  double best = 1e18, chain = 1e18;
  for (int t = 0; t < 7; t++) { u64 h = 0; auto s = now(); for (u64 x : q) h += f(x); best = min(best, since(s)); sink = h;
    h = 0; s = now(); for (u64 x : q) h = f(x + (h >> 40)); chain = min(chain, since(s)); sink = h; } // waits for the last answer
  printf("directory,%s,%s,%.1f,%.1f,%.3f\n", set, name, best * 1e9 / double(q.size()), chain * 1e9 / double(q.size()), bytes / double(K.size()));
}

// Ranges against extra rows: cover the circle's bounding box with cells of one level, merging cells that touch on the curve.
static void covers(const char* set, const vector<Place>& p, mt19937_64& r) {
  vector<Place> by = p; sort(by.begin(), by.end(), [](auto& x, auto& y) { return x.lat < y.lat; });
  for (double m : {100., 500., 2000., 10000.}) for (int finer = -1; finer <= 5; finer++) {
    double ranges = 0, read = 0, want = 0; vector<pair<u64, u64>> c; const int N = 500; mt19937_64 rr(r());
    for (int i = 0; i < N; i++) { Place s = p[rr() % p.size()]; while (fabs(s.lat) > 80 || fabs(s.lon) > 179) s = p[rr() % p.size()]; // this cover does not wrap
      double d = m / 6371008.8 * 180 / M_PI, e = d / cos(s.lat * M_PI / 180);
      u32 a0 = qa(s.lat - d), a1 = qa(s.lat + d), o0 = qo(s.lon - e), o1 = qo(s.lon + e);
      int shift = max(0, 32 - __builtin_clz(max(a1 - a0, o1 - o0)) - finer); // finer = 0: cells at least as wide as the circle, so at most four
      c.clear(); for (u64 a = a0 >> shift; a <= a1 >> shift; a++) for (u64 o = o0 >> shift; o <= o1 >> shift; o++) { u64 k = key(u32(a << shift), u32(o << shift)); c.push_back({k, k + ((1ull << 2 * shift) - 1)}); }
      sort(c.begin(), c.end()); size_t n = 1; for (size_t j = 1; j < c.size(); j++) if (c[n - 1].second + 1 == c[j].first) c[n - 1].second = c[j].second; else c[n++] = c[j];
      ranges += double(n); for (size_t j = 0; j < n; j++) read += double(upper_bound(K.begin(), K.end(), c[j].second) - lower_bound(K.begin(), K.end(), c[j].first));
      auto j = lower_bound(by.begin(), by.end(), s.lat - d, [](auto& x, double y) { return x.lat < y; }); for (; j != by.end() && j->lat <= s.lat + d; j++) if (fabs(j->lon - s.lon) <= e) want += metres(s.lat, s.lon, j->lat, j->lon) <= m; }
    printf("cover,%s,%.0f m,%d,%.1f,%.0f,%.2f\n", set, m, finer, ranges / N, want / N, read / want);
  }
}

// Row test rates: the same box test on the same rows, held in columns of different widths.
static void filters(const char* set) {
  size_t n = min<size_t>(K.size(), 1 << 14) / 16 * 16; vector<u64> k(K.begin(), K.begin() + long(n)); // fits the first-level cache
  vector<u32> a32(n), o32(n); vector<u16> a16(n), o16(n); vector<u8> a8(n), o8(n);
  for (size_t i = 0; i < n; i++) { a32[i] = squash(k[i] >> 1); o32[i] = squash(k[i]); a16[i] = u16(a32[i] >> 3); o16[i] = u16(o32[i] >> 3); a8[i] = u8(a32[i] >> 5); o8[i] = u8(o32[i] >> 5); }
  auto run = [&](const char* name, double bytes, auto f) { double best = 1e18; for (int t = 0; t < 9; t++) { auto s = now(); u64 h = 0; for (int i = 0; i < 200; i++) { h += f(); asm volatile("" ::: "memory"); } best = min(best, since(s)); sink = h; } printf("filter,%s,%s,%.2f,%.1f,\n", set, name, double(n) * 200 / best / 1e9, bytes); };
  const u64 L = 0xaaaaaaaaaaaaaaaaull, O = ~L; u64 lo = k[n / 4], hi = k[n * 3 / 4] | 0xffffff;
  run("64-bit key scalar", 8, [&] { u64 c = 0; for (size_t i = 0; i < n; i++) { u64 a = k[i] & L, o = k[i] & O; c += (a >= (lo & L)) & (a <= (hi & L)) & (o >= (lo & O)) & (o <= (hi & O)); asm volatile("" : "+r"(c)); } return c; });
  run("64-bit key NEON", 8, [&] { uint64x2_t m = vdupq_n_u64(L), al = vdupq_n_u64(lo & L), ah = vdupq_n_u64(hi & L), ol = vdupq_n_u64(lo & O), oh = vdupq_n_u64(hi & O), c = vdupq_n_u64(0); for (size_t i = 0; i < n; i += 2) { uint64x2_t x = vld1q_u64(&k[i]), a = vandq_u64(x, m), o = vbicq_u64(x, m); c = vsubq_u64(c, vandq_u64(vandq_u64(vcgeq_u64(a, al), vcleq_u64(a, ah)), vandq_u64(vcgeq_u64(o, ol), vcleq_u64(o, oh)))); } return vaddvq_u64(c); });
  run("2 x 32-bit NEON", 8, [&] { uint32x4_t al = vdupq_n_u32(a32[n / 4]), aw = vdupq_n_u32(1 << 20), ol = vdupq_n_u32(o32[n / 4]), c = vdupq_n_u32(0); for (size_t i = 0; i < n; i += 4) c = vsubq_u32(c, vandq_u32(vcleq_u32(vsubq_u32(vld1q_u32(&a32[i]), al), aw), vcleq_u32(vsubq_u32(vld1q_u32(&o32[i]), ol), aw))); return u64(vaddvq_u32(c)); });
  run("2 x 16-bit NEON", 4, [&] { uint16x8_t al = vdupq_n_u16(a16[n / 4]), aw = vdupq_n_u16(1 << 14), ol = vdupq_n_u16(o16[n / 4]), c = vdupq_n_u16(0); for (size_t i = 0; i < n; i += 8) c = vsubq_u16(c, vandq_u16(vcleq_u16(vsubq_u16(vld1q_u16(&a16[i]), al), aw), vcleq_u16(vsubq_u16(vld1q_u16(&o16[i]), ol), aw))); return u64(vaddvq_u16(c)); });
  run("2 x 8-bit NEON", 2, [&] { uint8x16_t al = vdupq_n_u8(a8[n / 4]), aw = vdupq_n_u8(100), ol = vdupq_n_u8(o8[n / 4]); u64 c = 0; for (size_t i = 0; i < n;) { uint8x16_t s = vdupq_n_u8(0); for (int j = 0; j < 128 && i < n; j++, i += 16) s = vsubq_u8(s, vandq_u8(vcleq_u8(vsubq_u8(vld1q_u8(&a8[i]), al), aw), vcleq_u8(vsubq_u8(vld1q_u8(&o8[i]), ol), aw))); c += vaddlvq_u8(s); } return c; });
}

int main(int c, char** v) {
  if (c < 2) return 2; quiet();
  puts("# section,set,...   directory: name, ns each, ns when each waits for the last, extra bytes per place | cover: radius, levels finer, ranges, rows wanted, rows read per wanted | filter: columns, rows/ns, bytes");
  const char* set = v[1]; vector<Place> p = load(set); K.clear(); for (auto& x : p) K.push_back(key(qa(x.lat), qo(x.lon))); sort(K.begin(), K.end());
  printf("# %s %zu rows, load %s\n", set, p.size(), load_average().c_str()); set = strrchr(set, '/') ? strrchr(set, '/') + 1 : set;
  mt19937_64 r(81073); vector<u64> q; for (int i = 0; i < 1 << 17; i++) { u64 x = K[r() % K.size()]; int s = int(r() % 20) * 2 + 10; q.push_back(x >> s << s); } // cell corners
  double w = 8; lookup(set, "std::lower_bound", 0, q, [](u64 x) { return size_t(lower_bound(K.begin(), K.end(), x) - K.begin()); });
  lookup(set, "branchless binary", 0, q, [](u64 x) { return branchless(K.data(), K.size(), x); });
  { Eytzinger e(K); lookup(set, "Eytzinger copy", 12 * double(K.size()), q, [&](u64 x) { return e.find(x); }); }
  for (size_t d : {16, 1}) { Radix e(K, K.size() / d); lookup(set, d == 1 ? "radix n slots" : "radix n/16 slots", double(e.t.size()) * 4, q, [&](u64 x) { return e.find(x); }); }
  { Learned e(K); lookup(set, "learned lines", double(e.g.size()) * 32, q, [&](u64 x) { return e.find(x); }); }
  { Sparse e(K); lookup(set, "every 128th key", double(e.head.size()) * w, q, [&](u64 x) { return e.find(x); }); }
  filters(set); if (p.size() < 2000000) covers(set, p, r);
}
