// Structure counts without timing: stat N SEED SHAPE. Directory depth and lines
// are averaged over queries drawn like the points.
#define main driver_main
#include "../../arena/gen4/driver.cpp"
#undef main
#include "engine.h"
#include <unordered_set>
int main(int argc, char** argv) {
    size_t n = stoull(argv[1]); string shape = argv[3]; int mode = shape == "sphere" ? 0 : shape == "urban" ? 1 : 2; mt19937_64 rng(stoull(argv[2])); (void)argc;
    Data d; near4::tuning.termAtlas = false; for (size_t i = 0; i < n; i++) d.add(origin4(rng, mode, uint32_t(i * 2654435761u)), {{"a", "a", "a"}});
    near4::Engine e(d.p.data(), d.t.data(), n); e.report(stdout);
    auto& c = *e.charts[0]; const uint32_t* t = c.dir.data(); size_t levels[8] = {}, open = 0, careful = 0; unordered_set<size_t> lines, recs; double tableBytes[8] = {};
    for (int q = 0; q < 200000; q++) {
        Point p = origin4(rng, mode, 0); auto w = near4::locate(p); int k = int(c.view.topBits), depth = 0; uint64_t a = uint64_t(w.a) << 32, b = uint64_t(w.b) << 32;
        size_t at = ((uint64_t(w.face) << k | a >> (64 - k)) << k) | b >> (64 - k); uint32_t v = t[at]; lines.insert(at / 32); a <<= k; b <<= k;
        for (;; depth++) { int i = v >> 27 & 7, j = v >> 24 & 7; size_t slot = (a >> 1 >> (63 - i)) << j | b >> 1 >> (63 - j), base = size_t(v & 0xffffff) * 4;
            if (v >> 30 > 1) break; tableBytes[depth] += double((size_t(1) << (i + j)) * (v >> 30 ? 2 : 4)); if (v >> 30 == 1) { lines.insert(base / 32); lines.insert((base + 1 + slot / 2) / 32); depth++; break; }
            lines.insert((base + slot) / 32); v = t[base + slot]; a <<= i; b <<= j; }
        levels[min(depth, 7)]++; uint32_t l = c.view.find(w); if (l == near4::none) { open++; continue; } recs.insert(l); uint32_t o[10]; careful += c.view.fast(l, w, INFINITY, o) < 0;
    }
    printf("topBits %d  directory lines touched %zu  records touched %zu  open %.3f%%  careful %.3f%%\ntables followed:", int(c.view.topBits), lines.size(), recs.size(), double(open) / 2000, double(careful) / 2000);
    for (int i = 0; i < 8; i++) if (levels[i]) printf("  %d: %.1f%%", i, double(levels[i]) / 2000); printf("\nmean table bytes by depth:"); for (int i = 0; i < 5; i++) printf(" %.0f", tableBytes[i] / 200000); puts("");
}
