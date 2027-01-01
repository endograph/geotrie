// Noise-free structure statistics. Usage: stat N SHAPE SEED [TUNING]
// "touched" counts the distinct 128-byte lines that a million queries read.
#define main driver_main
#include "driver.cpp"
#undef main
#include "entry.cpp"
#include "tune.h"
#include <set>
using namespace rows;
int main(int argc, char** v) {
    size_t n = stoull(v[1]); int m = atoi(v[2]); mt19937_64 g(stoull(v[3])); vector<Point> p; if (argc > 4) tuning = parse(v[4]);
    for (size_t i = 0; i < n; i++) p.push_back(sample(g, m, uint32_t(i * 2654435761u)));
    setenv("RW_STATS", "1", 1);
    auto* ix = static_cast<Index*>(build(p.data(), n));
    for (int kind = 0; kind < 2; kind++) {
        int N = 1000000, c[4] = {}, k[4] = {}, refined = 0; double runs = 0, loads = 0; vector<u32> lines[3];
        auto touch = [&](int w, const void* a, size_t bytes) { for (u64 i = u64(a) / 128; i <= (u64(a) + bytes - 1) / 128; i++) lines[w].push_back(u32(i)); };
        for (int i = 0; i < N; i++) {
            Point q = sample(g, kind ? 0 : m, 0); auto w = locate(q); uint32_t e, o[10];
            { const u32* t = ix->trie.data(); int k = ix->topBits; u64 a = u64(w.a) << 32, b = u64(w.b) << 32; const u32* s = &t[((u64(w.face) << k | a >> (64 - k)) << k) | b >> (64 - k)]; a <<= k; b <<= k; e = *s; touch(0, s, 4); loads++;
              while (!(e >> 30)) { int i = e >> 27, j = e >> 24 & 7; s = &t[size_t(e & 0xffffff) * 4 + ((a >> 1 >> (63 - i)) << j | b >> 1 >> (63 - j))]; e = *s; touch(0, s, 4); loads++; a <<= i; b <<= j; } }
            c[e >> 30]++;
            if (e >> 30 != ROWS && e >> 30 != INLINE) continue;
            u8 tmp[8]; auto* r = ix->record(e, tmp); uint32_t h; memcpy(&h, r, 4); k[h >> 5 & 3]++; int nr = 1 + __builtin_popcount(h >> 7); runs += nr;
            if (e >> 30 == ROWS) touch(1, r, 4 + 3 * nr), loads++;
            const u8* at[24]; bool ok; int R = classRows[h >> 5 & 3];
            switch (h >> 5 & 3) { case 0: ix->expand<8>(r, h, at); ok = ix->fast<8>(r, h, w.st, o); break; case 1: ix->expand<12>(r, h, at); ok = ix->fast<12>(r, h, w.st, o); break; case 2: ix->expand<16>(r, h, at); ok = ix->fast<16>(r, h, w.st, o); break; default: ix->expand<24>(r, h, at); ok = ix->fast<24>(r, h, w.st, o); }
            for (int j = 0; j < R; j++) touch(2, at[j], rowBytes);
            refined += !ok;
        }
        double mb[3]; for (int w = 0; w < 3; w++) { sort(lines[w].begin(), lines[w].end()); mb[w] = double(unique(lines[w].begin(), lines[w].end()) - lines[w].begin()) * 128 / 1e6; }
        printf("  %-6s %s origins: touched %.1f MB (directory %.1f records %.1f rows %.1f)  loads before rows %.2f  rows 8/12/16/24 %.1f %.1f %.1f %.1f%%  runs %.1f  refined %.3f%% exact %.3f%% tree %.3f%%\n", array{"sphere", "urban", "roads"}[m], kind ? "uniform" : "similar",
               mb[0] + mb[1] + mb[2], mb[0], mb[1], mb[2], loads / N, k[0] * 100. / N, k[1] * 100. / N, k[2] * 100. / N, k[3] * 100. / N, runs / (c[ROWS] + c[INLINE]), 100. * refined / N, 100. * (c[EXACT]) / N, 0.);
    }
}
