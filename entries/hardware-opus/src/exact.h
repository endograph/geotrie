// The reference metric, bit for bit, plus number parsing.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t; using u64 = uint64_t;
using i64 = int64_t; using u128 = unsigned __int128;

[[noreturn]] inline void die(const std::string& m) {
  std::fflush(stdout);
  std::fprintf(stderr, "geotrie/hardware-opus: %s\n", m.c_str());
  std::exit(2);
}

constexpr double EARTH = 6371000.0;
constexpr double PI = 3.14159265358979323846;
constexpr double RAD = PI / 180.0;
inline double radians(double x) { return x * RAD; }

// One representation per place: date line is -180, poles have longitude 0,
// and there is no negative zero.
inline void canonical(double& lat, double& lon) {
  if (lon == 180.0) lon = -180.0;
  if (std::fabs(lat) == 90.0) lon = 0.0;
  lat += 0.0; lon += 0.0;
}

// Square through libm pow. pow(x,2) != x*x for about one x in 750 here, and
// that last bit decides ties. The build disables builtin pow rewriting.
inline double sq(double x) { return pow(x, 2.0); }

struct Metric {
  double lat, lon, p, cp;
  Metric(double a, double b) : lat(a), lon(b), p(radians(a)), cp(cos(radians(a))) {}
  // Both sides canonical. Returns metres.
  double operator()(double x, double y) const {
    if (lat == x && lon == y) return 0.0;
    if (std::fabs(lat) == 90.0 || std::fabs(x) == 90.0) return EARTH * radians(std::fabs(lat - x));
    double w = y - lon + 180.0;             // (-180, 540): exact fmod is one step
    if (w >= 360.0) w -= 360.0;
    else if (w < 0.0) w += 360.0;
    double d = radians(w - 180.0), q = radians(x);
    double h = sq(sin((p - q) / 2)) + cp * cos(q) * sq(sin(d / 2));
    return 12742000.0 * asin(sqrt(h < 1.0 ? h : 1.0));
  }
};

struct V3 { double x, y, z; };
inline V3 unit(double lat, double lon) {
  if (std::fabs(lat) == 90.0) return {0, 0, lat > 0 ? 1.0 : -1.0};
  double a = radians(lat), b = radians(lon), c = cos(a);
  return {c * cos(b), c * sin(b), sin(a)};
}

constexpr u64 TEN[20] = {1ull,10ull,100ull,1000ull,10000ull,100000ull,1000000ull,10000000ull,
  100000000ull,1000000000ull,10000000000ull,100000000000ull,1000000000000ull,10000000000000ull,
  100000000000000ull,1000000000000000ull,10000000000000000ull,100000000000000000ull,
  1000000000000000000ull,10000000000000000000ull};

// Correctly rounded decimal parse of a complete field. Up to 19 digits are one
// 128/64 integer division with a sticky remainder; everything else is strtod.
inline bool parse_double(const char* s, const char* e, double& out) {
  const char* p = s;
  bool neg = false;
  if (p < e && (*p == '-' || *p == '+')) neg = *p++ == '-';
  u64 m = 0; int digits = 0, frac = 0; bool dot = false;
  const char* q = p;
  for (; q < e; ++q) {
    unsigned c = (unsigned char)*q - '0';
    if (c < 10) { m = m * 10 + c; digits++; frac += dot; }
    else if (*q == '.' && !dot) dot = true;
    else break;
  }
  if (q == e && digits > 0 && digits <= 19) {
    double v;
    if (m == 0) v = 0;
    else if (frac == 0) v = (double)m;
    else {
      u64 d = TEN[frac];
      int shift = 56 + (64 - __builtin_clzll(d)) - (64 - __builtin_clzll(m));
      if (shift < 0) shift = 0;                       // quotient has at least 56 bits
      u128 n = (u128)m << shift;
      u128 quo = n / d;
      u64 sticky = (n - quo * d) != 0;
      int bits = (quo >> 64) ? 128 - __builtin_clzll((u64)(quo >> 64)) : 64 - __builtin_clzll((u64)quo);
      int drop = bits - 54;                           // keep 53 bits and a round bit
      if (drop > 0) { sticky |= (quo & (((u128)1 << drop) - 1)) != 0; quo >>= drop; }
      else drop = 0;
      u64 r = (u64)quo;
      u64 f = r >> 1;
      if ((r & 1) && (sticky || (f & 1))) f++;
      v = std::ldexp((double)f, drop + 1 - shift);
    }
    out = neg ? -v : v;
    return true;
  }
  if (s == e || *s == ' ' || e - s > 400) return false;
  char buf[404];
  std::memcpy(buf, s, e - s); buf[e - s] = 0;
  char* end;
  out = std::strtod(buf, &end);
  return end == buf + (e - s) && out == out;
}

inline bool parse_u64(const char* s, const char* e, u64& out) {
  if (s == e || e - s > 20) return false;
  u128 v = 0;
  for (; s < e; ++s) {
    unsigned c = (unsigned char)*s - '0';
    if (c > 9) return false;
    v = v * 10 + c;
  }
  out = (u64)v;
  return v <= ~(u64)0;
}

inline bool parse_place(std::string_view a, std::string_view b, double& lat, double& lon) {
  return parse_double(a.data(), a.data() + a.size(), lat) &&
         parse_double(b.data(), b.data() + b.size(), lon) &&
         lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180;
}

// Split a line on tabs. Returns the number of fields, or max+1 if too many.
inline int split(const char* s, const char* e, std::string_view* f, int max) {
  int n = 0;
  for (;;) {
    const char* t = (const char*)std::memchr(s, '\t', e - s);
    if (n == max) return max + 1;
    f[n++] = {s, (size_t)((t ? t : e) - s)};
    if (!t) return n;
    s = t + 1;
  }
}

inline char* put_u64(char* p, u64 v) {
  char t[20]; int n = 0;
  do { t[n++] = '0' + v % 10; v /= 10; } while (v);
  while (n) *p++ = t[--n];
  return p;
}
