#pragma once
#include "api.h"
#include <arm_neon.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <queue>
#include <stdexcept>
#include <vector>
#define G4_INLINE inline __attribute__((always_inline))
#define G4_COLD __attribute__((noinline, cold))
namespace near4 {
using std::vector;
using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t; using u64 = uint64_t;
constexpr size_t lineBytes = 128; // Apple cache line

struct Hit {
    double d; u32 id;
    bool operator<(const Hit& o) const { return d < o.d || (d == o.d && id < o.id); }
};
struct Top { // ten best exact hits
    Hit h[10]; int n = 0;
    G4_INLINE void add(Hit v) {
        if (n == 10) { if (!(v < h[9])) return; } else ++n;
        int i = n - 1;
        while (i && v < h[i - 1]) { h[i] = h[i - 1]; --i; }
        h[i] = v;
    }
    double worst() const { return n == 10 ? h[9].d : DBL_MAX; }
};
struct Free { void operator()(void* p) const { free(p); } };
struct Block { // page-aligned bytes that count toward the index size
    std::unique_ptr<u8, Free> data; size_t size = 0;
    void allocate(size_t bytes) {
        size = (bytes + 16383) & ~size_t(16383);
        data.reset(static_cast<u8*>(aligned_alloc(16384, size)));
        if (!data) throw std::bad_alloc();
        memset(data.get(), 0, size);
    }
    const u8* get() const { return data.get(); }
};
// Caller rows by ID, for the rare queries that need the original doubles.
struct Rows {
    const Point* points = nullptr; vector<u32> slot;
    size_t at(u32 id) const { return size_t((unsigned __int128)(id * 0x9E3779B97F4A7C15ull) * slot.size() >> 64); }
    void build(const Point* p, size_t n) {
        points = p; slot.assign(n + n / 4 + 1, ~0u);
        for (size_t i = 0; i < n; i++) { size_t s = at(p[i].id); while (slot[s] != ~0u) if (++s == slot.size()) s = 0; slot[s] = u32(i); }
    }
    const Point& find(u32 id) const {
        for (size_t s = at(id);;) { const Point& p = points[slot[s]]; if (p.id == id) return p; if (++s == slot.size()) s = 0; }
    }
};
} // namespace near4
