// Compiler from TSV to the mapped index. Output is deterministic for a given
// input regardless of thread count.
#pragma once
#include "format.h"
#include <algorithm>
#include <atomic>
#include <fcntl.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>

struct Rows {
  std::vector<double> lat, lon;
  std::vector<u64> id;
  std::vector<u32> tok;
  std::vector<std::string> words;
  size_t size() const { return id.size(); }
};

template <class F> void parallel(size_t n, size_t grain, F f) {   // f(begin, end)
  size_t t = std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), 16);
  size_t step = std::max<size_t>(grain, n / (t * 8) + 1);
  if (n <= step) { if (n) f((size_t)0, n); return; }
  std::atomic<size_t> next{0};
  auto work = [&] {
    for (size_t b; (b = next.fetch_add(step)) < n;) f(b, std::min(n, b + step));
  };
  std::vector<std::thread> pool;
  for (size_t i = 1; i < t; i++) pool.emplace_back(work);
  work();
  for (auto& x : pool) x.join();
}

inline void read_rows(const char* path, Rows& r) {
  int fd = open(path, O_RDONLY);
  if (fd < 0) die(std::string("cannot open points file ") + path);
  struct Hash { using is_transparent = void;
    size_t operator()(std::string_view s) const { return hash_bytes(s.data(), s.size()); } };
  struct Eq { using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const { return a == b; } };
  std::unordered_map<std::string, u32, Hash, Eq> dict;
  std::vector<char> buf(1 << 20);
  size_t have = 0, line = 0;
  auto row = [&](const char* s, const char* e) {
    line++;
    if (e > s && e[-1] == '\r') --e;
    std::string_view f[4];
    double a, b; u64 id;
    if (split(s, e, f, 4) != 4 || !parse_u64(f[0].data(), f[0].data() + f[0].size(), id) || !id ||
        !parse_place(f[1], f[2], a, b) || f[3].empty() || f[3] == "-" ||
        f[3].find(' ') != f[3].npos)
      die("bad points row at line " + std::to_string(line));
    canonical(a, b);
    auto it = dict.find(f[3]);
    if (it == dict.end()) {
      it = dict.emplace(std::string(f[3]), (u32)r.words.size()).first;
      r.words.emplace_back(f[3]);
    }
    r.lat.push_back(a); r.lon.push_back(b); r.id.push_back(id); r.tok.push_back(it->second);
  };
  for (;;) {
    if (have == buf.size()) buf.resize(buf.size() * 2);
    ssize_t got = read(fd, buf.data() + have, buf.size() - have);
    if (got < 0) { if (errno == EINTR) continue; die("read failed on points file"); }
    if (!got) break;
    have += got;
    const char *s = buf.data(), *e = s + have, *nl;
    while ((nl = (const char*)std::memchr(s, '\n', e - s))) { row(s, nl); s = nl + 1; }
    have = e - s;
    std::memmove(buf.data(), s, have);
  }
  if (have) row(buf.data(), buf.data() + have);
  close(fd);
  if (r.size() >= 0xFFFFFFFFull - LEAF) die("more than 2^32 rows");
}

struct Item { float x[3]; u32 row; };

// Median splits on the widest axis, cut so every leaf is full and every
// 2^j-leaf subtree is contiguous. Position then encodes the whole topology.
inline void arrange(Item* v, size_t n, int fork) {
  while (n > LEAF) {
    float lo[3] = {9, 9, 9}, hi[3] = {-9, -9, -9};
    for (size_t i = 0; i < n; i++)
      for (int a = 0; a < 3; a++) {
        lo[a] = v[i].x[a] < lo[a] ? v[i].x[a] : lo[a];
        hi[a] = v[i].x[a] > hi[a] ? v[i].x[a] : hi[a];
      }
    int a = 0;
    for (int i = 1; i < 3; i++) if (hi[i] - lo[i] > hi[a] - lo[a]) a = i;
    size_t leaves = (n + LEAF - 1) / LEAF, half = 1;
    while (half * 2 < leaves) half *= 2;
    size_t mid = half * LEAF;
    std::nth_element(v, v + mid, v + n, [a](const Item& p, const Item& q) {
      return p.x[a] < q.x[a] || (p.x[a] == q.x[a] && p.row < q.row);
    });
    if (fork > 0 && n > 20000) {
      std::thread t(arrange, v, mid, fork - 1);
      arrange(v + mid, n - mid, fork - 1);
      t.join();
      return;
    }
    arrange(v, mid, 0);
    v += mid; n -= mid;
  }
}

inline float down(double x) { float f = (float)x; return f > x ? std::nextafterf(f, -INFINITY) : f; }
inline float up(double x) { float f = (float)x; return f < x ? std::nextafterf(f, INFINITY) : f; }

struct Builder {
  Rows r;
  std::vector<Group> groups;
  std::vector<u16> hot;

  std::vector<Item> items(const std::vector<u32>* pick) {
    std::vector<Item> v(pick ? pick->size() : r.size());
    parallel(v.size(), 4096, [&](size_t b, size_t e) {
      for (size_t i = b; i < e; i++) {
        u32 row = pick ? (*pick)[i] : (u32)i;
        V3 p = unit(r.lat[row], r.lon[row]);
        v[i] = {{(float)p.x, (float)p.y, (float)p.z}, row};
      }
    });
    return v;
  }

  // Boxes and quantised columns for already arranged rows.
  Tree emit(const std::vector<Item>& v) {
    u32 n = (u32)v.size();
    Tree t{n, (u32)groups.size(), hot.size() / 8};
    Levels L(n, t.group0);
    Group none;
    for (int a = 0; a < 3; a++) for (u32 c = 0; c < FAN; c++) none.lo[a][c] = INFINITY, none.hi[a][c] = -INFINITY;
    groups.resize(L.end(), none);
    hot.resize(hot.size() + hot_units(n) * 8);
    u16* H = hot.data() + t.hot * 8;
    parallel(L.leaves, 64, [&](size_t b, size_t e) {
      for (size_t l = b; l < e; l++) {
        u32 cnt = std::min<u32>(LEAF, n - (u32)l * LEAF), stride = (cnt + 7) / 8 * 8;
        double p[3][LEAF], lo[3], hi[3];
        for (u32 i = 0; i < cnt; i++) {
          u32 row = v[l * LEAF + i].row;
          V3 u = unit(r.lat[row], r.lon[row]);
          p[0][i] = u.x; p[1][i] = u.y; p[2][i] = u.z;
        }
        Group& g = groups[L.base[0] + l / FAN];
        u32 c = l % FAN;
        for (int a = 0; a < 3; a++) {
          lo[a] = *std::min_element(p[a], p[a] + cnt);
          hi[a] = *std::max_element(p[a], p[a] + cnt);
          g.lo[a][c] = down(lo[a]); g.hi[a][c] = up(hi[a]);
        }
        Frame f(g, c);
        u16* h = H + l * (HOT_BYTES / 2);
        for (int a = 0; a < 3; a++)
          for (u32 i = 0; i < stride; i++) {
            double q = i < cnt && f.s[a] > 0 ? std::nearbyint((p[a][i] - f.lo[a]) / f.s[a]) : 0;
            h[a * stride + i] = (u16)std::clamp(q, 0.0, 65535.0);
          }
      }
    });
    for (u32 l = 1; l < L.n; l++)
      for (u32 g = L.base[l - 1]; g < L.base[l]; g++) {
        Group& up = groups[L.base[l] + (g - L.base[l - 1]) / FAN];
        u32 c = (g - L.base[l - 1]) % FAN;
        for (int a = 0; a < 3; a++) {
          up.lo[a][c] = *std::min_element(groups[g].lo[a], groups[g].lo[a] + FAN);
          up.hi[a][c] = *std::max_element(groups[g].hi[a], groups[g].hi[a] + FAN);
        }
      }
    return t;
  }

  // Smallest frame of reference for one coordinate column of one leaf.
  static void column(const double* x, u32 n, u8& hint, u64& base, u8& width, u8& mode) {
    u64 lo = ~0ull, hi = 0;
    for (u32 i = 0; i < n; i++) { u64 v = ordered(x[i]); lo = std::min(lo, v); hi = std::max(hi, v); }
    base = lo; width = bit_width(hi - lo); mode = 255;
    for (u32 pass = 0, d = hint; pass < 2; pass++, d = 0)
      for (; d < 16; d++) {
        u64 l = ~0ull, h = 0; u32 i = 0;
        for (; i < n; i++) {
          double s = std::nearbyint(x[i] * DEC[d]);
          if (!(std::fabs(s) < 9e15) || s / DEC[d] != x[i]) break;
          u64 v = (u64)(i64)s + DEC_BIAS;
          l = std::min(l, v); h = std::max(h, v);
        }
        if (i < n) continue;
        if (bit_width(h - l) < width) { base = l; width = bit_width(h - l); mode = d; }
        hint = d;
        return;
      }
  }
  static u64 code(double x, u8 mode) {
    return mode == 255 ? ordered(x) : (u64)(i64)std::nearbyint(x * DEC[mode]) + DEC_BIAS;
  }

  void write(const char* path) {
    const u32 n = (u32)r.size();
    Header h{};
    std::memcpy(h.magic, MAGIC, 8);
    h.version = 1; h.leaf = LEAF; h.fan = FAN; h.slots = SLOTS;
    h.rows = n; h.tokens = r.words.size();
    h.ref_bits = std::max(1u, bit_width(n ? n - 1 : 0));

    std::string tmp = std::string(path) + ".tmp." + std::to_string(getpid());
    int fd = open(tmp.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0644);
    if (fd < 0) die("cannot create " + tmp);
    auto fail = [&](const char* m) { unlink(tmp.c_str()); die(m); };
    u64 at = (sizeof(Header) + 127) & ~127ull;
    auto section = [&](int s, const void* d, u64 len) {
      h.off[s] = at; h.len[s] = len;
      if (len) h.body_sum = hash_bytes(d, len, h.body_sum);
      const char* p = (const char*)d;
      for (u64 done = 0; done < len;) {
        ssize_t w = pwrite(fd, p + done, std::min<u64>(len - done, 1 << 30), at + done);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) fail("write failed");
        done += w;
      }
      at = (at + len + 127) & ~127ull;
    };

    // Token classes.
    std::vector<u32> count(r.words.size()), order(r.words.size());
    for (u32 t : r.tok) count[t]++;
    for (u32 i = 0; i < order.size(); i++) order[i] = i;
    std::sort(order.begin(), order.end(), [&](u32 a, u32 b) {
      return count[a] != count[b] ? count[a] > count[b] : r.words[a] < r.words[b];
    });
    std::vector<u8> slot(r.words.size(), SLOTS);
    for (u32 i = 0; i < SLOTS && i < order.size(); i++)
      if (count[order[i]] > TINY && (u64)count[order[i]] * GT_SLOT_SHARE >= n) slot[order[i]] = i;

    // Primary order: spatial leaves, rows inside a leaf grouped by slot.
    std::vector<u32> place(n);                         // input row -> index row
    if (n) {
      std::vector<Item> v = items(nullptr);
      arrange(v.data(), n, 4);
      u32 leaves = (n + LEAF - 1) / LEAF;
      std::vector<u8> ends((size_t)leaves * SLOTS);
      std::vector<Cold> cold(leaves);
      parallel(leaves, 64, [&](size_t b, size_t e) {
        u8 ha = 0, ho = 0;
        for (size_t l = b; l < e; l++) {
          Item* p = &v[l * LEAF];
          u32 c = std::min<u32>(LEAF, n - (u32)l * LEAF), j = 0;
          std::sort(p, p + c, [&](const Item& a, const Item& b) {
            u8 x = slot[r.tok[a.row]], y = slot[r.tok[b.row]];
            return x != y ? x < y : r.id[a.row] != r.id[b.row] ? r.id[a.row] < r.id[b.row] : a.row < b.row;
          });
          for (u32 s = 0; s < SLOTS; s++) {
            while (j < c && slot[r.tok[p[j].row]] <= s) j++;
            ends[l * SLOTS + s] = j;
          }
          double la[LEAF], lo[LEAF]; u64 mn = ~0ull, mx = 0;
          for (u32 i = 0; i < c; i++) {
            la[i] = r.lat[p[i].row]; lo[i] = r.lon[p[i].row];
            mn = std::min(mn, r.id[p[i].row]); mx = std::max(mx, r.id[p[i].row]);
            place[p[i].row] = (u32)(l * LEAF + i);
          }
          Cold& k = cold[l]; k = Cold{};
          column(la, c, ha, k.base[0], k.width[0], k.mode[0]);
          column(lo, c, ho, k.base[1], k.width[1], k.mode[1]);
          k.base[2] = mn; k.width[2] = bit_width(mx - mn);
        }
      });
      u64 bytes = 0;
      for (u32 l = 0; l < leaves; l++) {
        Cold& k = cold[l]; k.off = bytes;
        u32 c = std::min(LEAF, n - l * LEAF);
        bytes += ((u64)c * (k.width[0] + k.width[1] + k.width[2]) + 7) / 8;
      }
      {
        std::vector<u8> pack(bytes + 16);
        parallel(leaves, 64, [&](size_t b, size_t e) {
          for (size_t l = b; l < e; l++) {
            const Cold& k = cold[l];
            u64 bit = k.off * 8;
            for (size_t i = l * LEAF; i < std::min<size_t>(n, (l + 1) * LEAF); i++) {
              u32 row = v[i].row;
              u64 f[3] = {code(r.lat[row], k.mode[0]), code(r.lon[row], k.mode[1]), r.id[row]};
              for (int c = 0; c < 3; c++) {
                put_bits(pack.data(), bit, k.width[c], f[c] - k.base[c]);
                u64 back = bits_at(pack.data(), bit, k.width[c]) + k.base[c];
                if (c == 2 ? back != r.id[row]
                           : coord(back, k.mode[c]) != (c ? r.lon[row] : r.lat[row]))
                  die("internal error: cold record does not round trip");
                bit += k.width[c];
              }
            }
          }
        });
        section(COLD, pack.data(), pack.size());
      }
      std::vector<u64>().swap(r.id);
      section(COLDHDR, cold.data(), cold.size() * sizeof(Cold));
      section(ENDS, ends.data(), ends.size());
      h.primary = emit(v);

      // Which slots occur below each child of each group.
      std::vector<u8> masks(groups.size() * FAN);
      Levels L(n, 0);
      for (u32 l = 0; l < leaves; l++)
        for (u32 s = 0, a = 0; s < SLOTS; a = ends[l * SLOTS + s++])
          if (ends[l * SLOTS + s] > a) masks[l] |= 1 << s;
      for (u32 l = 1; l < L.n; l++)
        for (u32 g = L.base[l - 1]; g < L.base[l]; g++)
          for (u32 c = 0; c < FAN; c++)
            masks[(size_t)L.base[l] * FAN + (g - L.base[l - 1])] |= masks[(size_t)g * FAN + c];
      section(MASKS, masks.data(), masks.size());
    }

    // Tokens without a slot: their own tree of row references, or a bare list.
    std::vector<u32> start(r.words.size() + 1);
    for (size_t t = 0; t < r.words.size(); t++) start[t + 1] = start[t] + (slot[t] == SLOTS ? count[t] : 0);
    std::vector<u32> post(start.back());
    {
      std::vector<u32> cur(start.begin(), start.end() - 1);
      for (u32 i = 0; i < n; i++) if (slot[r.tok[i]] == SLOTS) post[cur[r.tok[i]]++] = i;
    }
    std::vector<u32>().swap(r.tok);
    std::vector<Token> tokens(r.words.size());
    std::vector<u8> refs(((u64)post.size() * h.ref_bits + 7) / 8 + 16);
    std::string words;
    u64 ref = 0;
    for (size_t i = 0; i < order.size(); i++) {
      u32 t = order[i];
      Token& k = tokens[i]; k = Token{};
      k.word = words.size(); k.wordlen = r.words[t].size(); words += r.words[t];
      k.ref0 = ref; k.tree.rows = count[t];
      if (slot[t] < SLOTS) { k.kind = SLOT; k.slot = slot[t]; continue; }
      std::vector<u32> pick(post.begin() + start[t], post.begin() + start[t + 1]);
      if (pick.size() <= TINY) {
        for (u32& x : pick) x = place[x];
        std::sort(pick.begin(), pick.end());
      } else {
        std::vector<Item> v = items(&pick);
        arrange(v.data(), v.size(), 4);
        k.kind = OWN_TREE;
        k.tree = emit(v);
        for (size_t j = 0; j < v.size(); j++) pick[j] = place[v[j].row];
      }
      for (u32 x : pick) put_bits(refs.data(), ref++ * h.ref_bits, h.ref_bits, x);
    }
    h.hash_size = 1;
    while (h.hash_size <= tokens.size() * 3 / 2) h.hash_size *= 2;
    std::vector<u32> hash(h.hash_size);                // token index + 1
    for (u32 i = 0; i < tokens.size(); i++) {
      u64 s = hash_bytes(words.data() + tokens[i].word, tokens[i].wordlen) & (h.hash_size - 1);
      while (hash[s]) s = (s + 1) & (h.hash_size - 1);
      hash[s] = i + 1;
    }
    section(REFS, refs.data(), refs.size());
    section(TOKENS, tokens.data(), tokens.size() * sizeof(Token));
    section(HASH, hash.data(), hash.size() * 4);
    section(WORDS, words.data(), words.size());
    section(GROUPS, groups.data(), groups.size() * sizeof(Group));
    section(HOT, hot.data(), hot.size() * 2);
    h.file_size = h.off[HOT] + h.len[HOT];
    h.head_sum = hash_bytes(&h, offsetof(Header, head_sum));
    if (pwrite(fd, &h, sizeof h, 0) != sizeof h || ftruncate(fd, h.file_size) || close(fd)) fail("write failed");
    if (rename(tmp.c_str(), path)) fail("cannot move index into place");
  }
};
