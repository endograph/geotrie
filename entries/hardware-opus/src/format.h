// On-disk layout. Everything is little endian and used in place through mmap.
#pragma once
#include "exact.h"
#include <vector>

#ifndef GT_FAN
#define GT_FAN 16
#endif
#ifndef GT_SLOTS
#define GT_SLOTS 8
#endif
#ifndef GT_SLOT_SHARE          // a token gets a slot when it is >= 1/share of rows
#define GT_SLOT_SHARE 32
#endif
constexpr u32 LEAF = 64;       // rows per leaf: one machine word of match bits
constexpr u32 FAN = GT_FAN;
constexpr u32 SLOTS = GT_SLOTS;
constexpr u32 TINY = 64;       // tokens this small are a bare list of rows
constexpr u32 HOT_BYTES = LEAF * 3 * 2;

// FAN child boxes as columns. Unused children have inverted infinite boxes.
struct Group { float lo[3][FAN], hi[3][FAN]; };

// Cold rows of a leaf: [lat | lon | id] bit records, frame of reference.
struct Cold {
  u64 base[3];
  u64 off;                     // byte offset into the cold section
  u8 width[3];
  u8 mode[2];                  // 255: ordered double bits, else decimal digits
  u8 pad[3];
};
static_assert(sizeof(Cold) == 40);

struct Tree { u32 rows, group0; u64 hot; };   // hot in units of 16 bytes

enum Kind : u32 { TINY_LIST = 0, SLOT = 1, OWN_TREE = 2 };
struct Token { u64 word; u64 ref0; Tree tree; u32 wordlen, kind, slot, pad; };
static_assert(sizeof(Token) == 48);

enum Section { GROUPS, HOT, MASKS, ENDS, COLDHDR, COLD, REFS, TOKENS, HASH, WORDS, SECTIONS };
inline const char* const SECTION_NAME[] = {"boxes", "hot", "masks", "ends", "cold-headers",
                                           "cold", "refs", "tokens", "hash", "words"};
struct Header {
  char magic[8];
  u32 version, leaf, fan, slots;
  u64 rows, tokens, hash_size, file_size;
  u32 ref_bits, pad;
  Tree primary;
  u64 off[SECTIONS], len[SECTIONS];
  u64 body_sum, head_sum;
};
constexpr char MAGIC[8] = {'G','T','2','H','W','O','P','1'};

inline u64 mix(u64 h, u64 v) {
  u128 m = (u128)(h ^ v ^ 0x9E3779B97F4A7C15ull) * 0xD6E8FEB86659FD93ull;
  return (u64)m ^ (u64)(m >> 64);
}
inline u64 hash_bytes(const void* d, size_t n, u64 h = 0x243F6A8885A308D3ull) {
  const char* p = (const char*)d;
  h = mix(h, n);
  for (; n >= 8; n -= 8, p += 8) { u64 v; std::memcpy(&v, p, 8); h = mix(h, v); }
  if (n) { u64 v = 0; std::memcpy(&v, p, n); h = mix(h, v); }
  return h;
}

// Monotone bijection from doubles to unsigned integers.
inline u64 ordered(double x) {
  u64 b; std::memcpy(&b, &x, 8);
  return b >> 63 ? ~b : b | (1ull << 63);
}
inline double unordered(u64 v) {
  u64 b = v >> 63 ? v & ~(1ull << 63) : ~v;
  double x; std::memcpy(&x, &b, 8);
  return x;
}
constexpr double DEC[16] = {1e0,1e1,1e2,1e3,1e4,1e5,1e6,1e7,1e8,1e9,1e10,1e11,1e12,1e13,1e14,1e15};
constexpr u64 DEC_BIAS = 1ull << 60;

inline u64 bits_at(const u8* p, u64 bit, u32 width) {      // reads 16 bytes
  u128 v; std::memcpy(&v, p + (bit >> 3), 16);
  u64 r = (u64)(v >> (bit & 7));
  return width == 64 ? r : r & ((1ull << width) - 1);
}
inline void put_bits(u8* p, u64 bit, u32 width, u64 val) { // region starts zeroed
  u128 v = (u128)val << (bit & 7);
  u32 n = ((bit & 7) + width + 7) >> 3;
  p += bit >> 3;
  for (u32 i = 0; i < n; i++) p[i] |= (u8)(v >> (8 * i));
}
inline u32 bit_width(u64 v) { return v ? 64 - __builtin_clzll(v) : 0; }

inline double coord(u64 v, u8 mode) {
  return mode == 255 ? unordered(v) : (double)(i64)(v - DEC_BIAS) / DEC[mode];
}

// Quantisation frame of a leaf, derived from its box so it costs no bytes.
struct Frame {
  double lo[3], s[3], half;    // half: bound on the distance from code to point
  Frame(const Group& g, u32 c) {
    double t = 0;
    for (int a = 0; a < 3; a++) {
      lo[a] = g.lo[a][c];
      s[a] = ((double)g.hi[a][c] - lo[a]) * (1 / 65535.0);
      t += s[a] * s[a];
    }
    half = 0.5 * sqrt(t) * (1 + 1e-9);
  }
};

struct Levels {                // group index base per level; level 0 is leaves
  u32 n = 0, leaves; u32 base[10];
  Levels(u32 rows, u32 group0) : leaves((u32)(((u64)rows + LEAF - 1) / LEAF)) {
    u32 c = leaves;
    while (true) {
      c = (c + FAN - 1) / FAN;
      base[n++] = group0; group0 += c;
      if (c <= 1) break;
    }
  }
  u32 end() const { return base[n - 1] + 1; }
};
inline u64 hot_units(u32 rows) {   // 16 byte units; the last leaf is short
  u32 full = rows / LEAF, rest = rows % LEAF;
  return (u64)full * (HOT_BYTES / 16) + (rest + 7) / 8 * 3;
}
