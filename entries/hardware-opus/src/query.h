// Exact ranked search over the mapped file.
#pragma once
#include "format.h"
#include <algorithm>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__ARM_NEON) && !defined(GT_SCALAR)
#include <arm_neon.h>
#define GT_NEON 1
#endif

// Chord slack covering every double rounding in unit vectors and in the
// reference haversine (total below 7e-15, see README). 4e-14 is 0.25 microns.
constexpr double NOISE = 4e-14;

struct Work { u64 groups, leaves, rows, passed, exact; };

struct Index {
  const u8* m = nullptr;
  Header h;
  const Group* groups; const u8 *hot, *masks, *ends, *cold, *refs; const char* words;
  const Cold* coldhdr; const Token* tokens; const u32* hash;

  void open(const char* path) {
    int fd = ::open(path, O_RDONLY);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) die(std::string("cannot open index ") + path);
    if ((u64)st.st_size < sizeof(Header)) die("index is truncated");
    m = (const u8*)mmap(nullptr, st.st_size, PROT_READ, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) die("cannot map index");
    close(fd);
    std::memcpy(&h, m, sizeof h);
    if (std::memcmp(h.magic, MAGIC, 8) || h.version != 1) die("not a hardware-opus index");
    if (h.head_sum != hash_bytes(&h, offsetof(Header, head_sum))) die("index header is corrupt");
    if (h.leaf != LEAF || h.fan != FAN || h.slots != SLOTS) die("index built with other layout constants");
    if (h.file_size != (u64)st.st_size) die("index is truncated");
    groups = (const Group*)(m + h.off[GROUPS]);
    hot = m + h.off[HOT]; masks = m + h.off[MASKS]; ends = m + h.off[ENDS];
    cold = m + h.off[COLD]; refs = m + h.off[REFS]; words = (const char*)m + h.off[WORDS];
    coldhdr = (const Cold*)(m + h.off[COLDHDR]);
    tokens = (const Token*)(m + h.off[TOKENS]); hash = (const u32*)(m + h.off[HASH]);
  }
  bool verify() const {                                // full body checksum
    u64 s = 0;
    for (int i : {COLD, COLDHDR, ENDS, MASKS, REFS, TOKENS, HASH, WORDS, GROUPS, HOT})
      if (h.len[i]) s = hash_bytes(m + h.off[i], h.len[i], s);
    return s == h.body_sum;
  }
  const Token* find(std::string_view w) const {
    for (u64 s = hash_bytes(w.data(), w.size());; s++) {
      u32 t = hash[s & (h.hash_size - 1)];
      if (!t) return nullptr;
      const Token& k = tokens[t - 1];
      if (k.wordlen == w.size() && !std::memcmp(words + k.word, w.data(), w.size())) return &k;
    }
  }
  u32 ref(u64 i) const { return (u32)bits_at(refs, i * h.ref_bits, h.ref_bits); }
  void place(u32 row, double& lat, double& lon) const {
    const Cold& k = coldhdr[row / LEAF];
    u32 a = k.width[0], b = k.width[1];
    u64 bit = k.off * 8 + (u64)(row % LEAF) * (a + b + k.width[2]);
    lat = coord(bits_at(cold, bit, a) + k.base[0], k.mode[0]);
    lon = coord(bits_at(cold, bit + a, b) + k.base[1], k.mode[1]);
  }
  u64 id(u32 row) const {
    const Cold& k = coldhdr[row / LEAF];
    u32 ab = k.width[0] + k.width[1];
    return bits_at(cold, k.off * 8 + (u64)(row % LEAF) * (ab + k.width[2]) + ab, k.width[2]) + k.base[2];
  }
};

// c: chord from the quantised point. The true and reference chords both lie
// within e of it. at: row in tree order.
struct Cand { double c; float e; u32 at; };
struct Hit { double d; u64 id; };

struct Searcher {
  const Index& ix;
  Work work{};
  std::vector<u64> out;        // answer
  explicit Searcher(const Index& i) : ix(i) {}

  void run(double lat, double lon, u64 k, double radius, std::string_view token) {
    out.clear(); cand.clear(); best.clear();
    canonical(lat, lon);
    Metric metric(lat, lon);
    if (!(radius >= 0)) radius = INFINITY;
    const Token* t = nullptr;
    Tree tree = ix.h.primary;
    refs = false; slot = -1; ref0 = 0;
    u64 rows = ix.h.rows;
    if (token != "-") {
      if (!(t = ix.find(token))) return;
      rows = t->tree.rows; ref0 = t->ref0;
      if (t->kind == TINY_LIST) { list(metric, rows, k, radius); return; }
      if (t->kind == SLOT) slot = t->slot; else { refs = true; tree = t->tree; }
    }
    if (!rows) return;
    if (k == 0 || k > rows) k = rows;
    V3 u = unit(lat, lon);
    q[0] = u.x; q[1] = u.y; q[2] = u.z;
    // Reference distance <= radius implies chord <= far; chord <= near implies it.
    double far = INFINITY, near = INFINITY;
    if (radius < EARTH * PI * (1 + 1e-12)) {
      double c = 2 * sin(std::min(radius / (2 * EARTH), PI / 2));
      far = c + NOISE; near = c - NOISE;
    }
    scan(tree, k, k < rows, far);
    finish(metric, k, radius, far, near);
  }

 private:
  std::vector<Cand> cand, spare;
  std::vector<double> best, low;
  std::vector<Hit> hits;
  double q[3];
  bool refs; int slot; u64 ref0;

  u32 row_of(u32 at) const { return refs ? ix.ref(ref0 + at) : at; }

  // One level of the descent: bounds of the children still worth visiting.
  struct Level { float lb[FAN]; u32 alive, group; };

  // Squared lower bounds from the query to FAN boxes.
  static void bounds(const Group& g, const float* qd, const float* qu, float* lb) {
#if GT_NEON
    const float32x4_t zero = vdupq_n_f32(0), shave = vdupq_n_f32(1 - 1e-6f);
    for (u32 c = 0; c < FAN; c += 4) {
      float32x4_t s = zero;
      for (int a = 0; a < 3; a++) {
        float32x4_t x = vsubq_f32(vld1q_f32(g.lo[a] + c), vdupq_n_f32(qu[a]));
        float32x4_t y = vsubq_f32(vdupq_n_f32(qd[a]), vld1q_f32(g.hi[a] + c));
        float32x4_t d = vmaxq_f32(vmaxq_f32(x, y), zero);
        s = vfmaq_f32(s, d, d);
      }
      vst1q_f32(lb + c, vmulq_f32(s, shave));
    }
#else
    for (u32 c = 0; c < FAN; c++) {
      float s = 0;
      for (int a = 0; a < 3; a++) {
        float d = std::max(std::max(g.lo[a][c] - qu[a], qd[a] - g.hi[a][c]), 0.0f);
        s += d * d;
      }
      lb[c] = s * (1 - 1e-6f);
    }
#endif
  }
  static u32 reachable(const float* lb, float limit) {
    u32 hit = 0;
#if GT_NEON
    static const uint32_t bit[4] = {1, 2, 4, 8};
    for (u32 c = 0; c < FAN; c += 4)
      hit |= vaddvq_u32(vandq_u32(vcleq_f32(vld1q_f32(lb + c), vdupq_n_f32(limit)), vld1q_u32(bit))) << c;
#else
    for (u32 c = 0; c < FAN; c++) hit |= (u32)(lb[c] <= limit) << c;
#endif
    return hit;
  }
  // Nearest living child. Visited and dead children hold infinity.
  static u32 nearest(const float* lb, u32 alive) {
    float m = INFINITY;
#if GT_NEON
    for (u32 c = 0; c < FAN; c += 4) m = std::min(m, vminvq_f32(vld1q_f32(lb + c)));
#else
    for (u32 c = 0; c < FAN; c++) m = std::min(m, lb[c]);
#endif
    return __builtin_ctz(reachable(lb, m) & alive);
  }

  // Single precision |t - s*code_i|^2 for a whole leaf.
  static void kernel(const u16* h, u32 stride, const float* t, const float* s, float* d2) {
#if GT_NEON
    const float32x4_t zero = vdupq_n_f32(0);
    for (u32 i = 0; i < stride; i += 8) {
      float32x4_t a = zero, b = zero;
      for (int x = 0; x < 3; x++) {
        uint16x8_t v = vld1q_u16(h + x * stride + i);
        float32x4_t T = vdupq_n_f32(t[x]), S = vdupq_n_f32(s[x]);
        float32x4_t da = vfmsq_f32(T, vcvtq_f32_u32(vmovl_u16(vget_low_u16(v))), S);
        float32x4_t db = vfmsq_f32(T, vcvtq_f32_u32(vmovl_high_u16(v)), S);
        a = vfmaq_f32(a, da, da); b = vfmaq_f32(b, db, db);
      }
      vst1q_f32(d2 + i, a); vst1q_f32(d2 + i + 4, b);
    }
#else
    for (u32 i = 0; i < stride; i++) {
      float d = 0;
      for (int x = 0; x < 3; x++) { float y = t[x] - s[x] * (float)h[x * stride + i]; d += y * y; }
      d2[i] = d;
    }
#endif
  }
  // Bit i set when d2[i] <= limit. Reads all LEAF floats; callers mask.
  static u64 within(const float* d2, float limit) {
    u64 hit = 0;
#if GT_NEON
    const float32x4_t lim = vdupq_n_f32(limit);
    static const u8 bit[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
    const uint8x16_t weight = vld1q_u8(bit);
    for (u32 i = 0; i < LEAF; i += 16) {
      float32x4x4_t v = vld1q_f32_x4(d2 + i);
      uint16x8_t a = vuzp1q_u16(vreinterpretq_u16_u32(vcleq_f32(v.val[0], lim)), vreinterpretq_u16_u32(vcleq_f32(v.val[1], lim)));
      uint16x8_t b = vuzp1q_u16(vreinterpretq_u16_u32(vcleq_f32(v.val[2], lim)), vreinterpretq_u16_u32(vcleq_f32(v.val[3], lim)));
      uint8x16_t m = vandq_u8(vuzp1q_u8(vreinterpretq_u8_u16(a), vreinterpretq_u8_u16(b)), weight);
      hit |= ((u64)vaddv_u8(vget_low_u8(m)) | (u64)vaddv_u8(vget_high_u8(m)) << 8) << i;
    }
#else
    for (u32 i = 0; i < LEAF; i++) hit |= (u64)(d2[i] <= limit) << i;
#endif
    return hit;
  }

  static float square_up(double x) { return (float)(x * x * (1 + 1e-6)); }

  void scan(const Tree& tree, u64 k, bool ranked, double far) {
    const Levels L(tree.rows, tree.group0);
    const u8* hot = ix.hot + tree.hot * 16;
    const u32 want = slot < 0 ? 0 : 1u << slot;
    float qd[3], qu[3];
    for (int a = 0; a < 3; a++) {
      qd[a] = qu[a] = (float)q[a];
      if (qd[a] > q[a]) qd[a] = std::nextafterf(qd[a], -INFINITY);
      if (qu[a] < q[a]) qu[a] = std::nextafterf(qu[a], INFINITY);
    }
    double tau = far;                                  // nothing beyond can be in the answer
    float limit = square_up(tau);
    alignas(64) float d2[LEAF] = {};
    alignas(64) Level stack[10];

    auto enter = [&](u32 level, u32 g) {
      work.groups++;
      Level& v = stack[level];
      const u32 at = L.base[level] + g;
      bounds(ix.groups[at], qd, qu, v.lb);
      v.group = g;
      v.alive = ~0u >> (32 - FAN);
      const u32 kids = level ? L.base[level] - L.base[level - 1] : L.leaves;
      if (kids - g * FAN < FAN) v.alive = (1u << (kids - g * FAN)) - 1;
      if (want) {
        const u8* w = ix.masks + (size_t)at * FAN;
        for (u32 c = 0; c < FAN; c++) v.alive &= ~((u32)!(w[c] & want) << c);
      }
      for (u32 dead = ~v.alive & (~0u >> (32 - FAN)); dead; dead &= dead - 1) v.lb[__builtin_ctz(dead)] = INFINITY;
    };

    // Nearest child first, one register file sized frame per level. Nothing
    // is ever pushed: a frame is simply re-tested against the shrinking limit.
    const u32 top = L.n - 1;
    u32 level = top;
    enter(top, 0);
    for (;;) {
      Level& v = stack[level];
      v.alive &= reachable(v.lb, limit);
      if (!v.alive) { if (level++ == top) break; continue; }
      const u32 c = ranked ? nearest(v.lb, v.alive) : __builtin_ctz(v.alive);
      v.alive &= ~(1u << c); v.lb[c] = INFINITY;
      const u32 node = v.group * FAN + c;
      if (level) { enter(--level, node); continue; }

      work.leaves++;
      u32 cnt = std::min(LEAF, tree.rows - node * LEAF), stride = (cnt + 7) & ~7u, from = 0, to = cnt;
      if (slot >= 0) {
        const u8* x = ix.ends + (size_t)node * SLOTS;
        from = slot ? x[slot - 1] : 0; to = x[slot];
        if (from == to) continue;
      }
      work.rows += to - from;
      const u16* p = (const u16*)(hot + (size_t)node * HOT_BYTES);
      Frame f(ix.groups[L.base[0] + node / FAN], node % FAN);
      double t[3], span = 0; float tf[3], sf[3];
      for (int a = 0; a < 3; a++) {
        t[a] = q[a] - f.lo[a];
        span += std::fabs(t[a]) + 65535 * f.s[a];
        tf[a] = (float)t[a]; sf[a] = (float)f.s[a];
      }
      const double err = f.half + NOISE;               // double precision candidates
      const double errf = err + span * 0x1p-21;        // single precision filter
      const u64 live = (~0ull << from) & (~0ull >> (64 - to));
      kernel(p, stride, tf, sf, d2);
      u64 m = within(d2, square_up(tau + errf)) & live;
      const u32 pass = __builtin_popcountll(m);
      if (ranked && pass > k + 1) {
        // Any cut holding k rows bounds the answer. On a surface the count
        // grows with d2, so interpolation lands near k in a few steps, each a
        // branch-free pass over registers instead of 64 unpredictable pushes.
        float lo = 0, hi = square_up(std::min(tau, span) + errf);
        u32 below = 0, above = pass, goal = (u32)k + 1 + (u32)k / 8;
        for (int step = 0; step < 6 && above > goal; step++) {
          float cut = lo + (hi - lo) * ((float)(goal - below) / (float)(above - below));
          if (!(cut > lo && cut < hi)) break;
          u32 c = __builtin_popcountll(within(d2, cut) & live);
          if (c >= k) hi = cut, above = c; else lo = cut, below = c;
        }
        double cut = sqrt((double)hi) + errf;
        if (cut < tau) {
          tau = cut; limit = square_up(tau);
          m &= within(d2, square_up(tau + errf));
        }
      }
      const float ef = std::nextafterf((float)err, INFINITY);
      work.passed += __builtin_popcountll(m);
      for (; m; m &= m - 1) {
        u32 i = __builtin_ctzll(m);
        double x = t[0] - f.s[0] * p[i], y = t[1] - f.s[1] * p[stride + i], z = t[2] - f.s[2] * p[2 * stride + i];
        double c = sqrt(x * x + y * y + z * z);
        if (c - ef > tau) continue;
        cand.push_back({c, ef, node * LEAF + i});
        double hi = c + ef;
        if (ranked && hi < tau) {                      // see README: an out-of-radius row cannot mislead
          if (best.size() < k) {
            best.push_back(hi);
            if (best.size() == k) std::make_heap(best.begin(), best.end());
          }
          else if (hi < best[0]) {
            std::pop_heap(best.begin(), best.end());
            best.back() = hi;
            std::push_heap(best.begin(), best.end());
          }
          if (best.size() == k) { tau = std::min(tau, best[0]); limit = square_up(tau); }
        }
      }
    }
    if (tau < far) std::erase_if(cand, [&](const Cand& c) { return c.c - c.e > tau; });
  }

  // Order candidates by c, radix first when there are many.
  void order() {
    auto less = [](const Cand& a, const Cand& b) { return a.c < b.c; };
    size_t n = cand.size();
    if (n < 2048) {                                    // 51 bit fixed point | index
      u64 key[2048];
      for (size_t i = 0; i < n; i++) key[i] = (u64)(cand[i].c * 0x1p51) << 11 | i;
      std::sort(key, key + n);
      spare.resize(n);
      for (size_t i = 0; i < n; i++) spare[i] = cand[key[i] & 2047];
      cand.swap(spare);
      return;
    }
    double lo = INFINITY, hi = -INFINITY;
    for (auto& x : cand) { lo = std::min(lo, x.c); hi = std::max(hi, x.c); }
    if (lo == hi) return;
    double scale = 8589934591.0 / (hi - lo);           // 33 bit monotone key
    auto key = [&](const Cand& x) { return (u64)((x.c - lo) * scale); };
    std::vector<u32> at(3 * 2048);
    for (auto& x : cand) { u64 v = key(x); for (int p = 0; p < 3; p++) at[p * 2048 + (v >> (11 * p) & 2047)]++; }
    spare.resize(n);
    for (int p = 0; p < 3; p++) {
      u32* a = &at[p * 2048];
      for (u32 i = 0, s = 0; i < 2048; i++) { u32 c = a[i]; a[i] = s; s += c; }
      for (auto& x : cand) spare[a[key(x) >> (11 * p) & 2047]++] = x;
      cand.swap(spare);
    }
    for (size_t i = 0; i < n;) {                       // rare residue inside equal keys
      size_t j = i + 1;
      u64 v = key(cand[i]);
      while (j < n && key(cand[j]) == v) j++;
      if (j - i > 1) std::sort(cand.begin() + i, cand.begin() + j, less);
      i = j;
    }
  }

  static bool ahead(const Hit& a, const Hit& b) { return a.d != b.d ? a.d < b.d : a.id < b.id; }

  // Emit in reference order. Disjoint error intervals already prove the order;
  // only overlapping runs and rows on the radius evaluate the reference metric.
  void finish(const Metric& metric, u64 k, double radius, double far, double near) {
    order();
    size_t n = cand.size();
    low.resize(n + 1); low[n] = INFINITY;
    for (size_t i = n; i--;) low[i] = std::min(low[i + 1], cand[i].c - cand[i].e);
    for (size_t i = 0; i < n && out.size() < k;) {
      size_t j = i; double hi = -INFINITY;
      do { hi = std::max(hi, cand[j].c + cand[j].e); j++; } while (hi >= low[j]);
      if (j == i + 1 && hi <= near) { out.push_back(ix.id(row_of(cand[i].at))); i = j; continue; }
      hits.clear();
      double a = NAN, b = NAN, d = 0;
      for (; i < j; i++) {
        if (cand[i].c - cand[i].e > far) continue;
        double x, y; u32 row = row_of(cand[i].at);
        ix.place(row, x, y);
        if (x != a || y != b) { a = x; b = y; d = metric(x, y); work.exact++; }
        if (d <= radius) hits.push_back({d, ix.id(row)});
      }
      take(k);
    }
  }
  void take(u64 k) {
    u64 room = std::min<u64>(k - out.size(), hits.size());
    if (room < hits.size()) std::nth_element(hits.begin(), hits.begin() + room, hits.end(), ahead);
    std::sort(hits.begin(), hits.begin() + room, ahead);
    for (u64 i = 0; i < room; i++) out.push_back(hits[i].id);
  }
  void list(const Metric& metric, u64 rows, u64 k, double radius) {
    hits.clear();
    for (u64 i = 0; i < rows; i++) {
      double x, y; u32 row = ix.ref(ref0 + i);
      ix.place(row, x, y);
      double d = metric(x, y); work.exact++;
      if (d <= radius) hits.push_back({d, ix.id(row)});
    }
    take(k ? k : rows);
  }
};
