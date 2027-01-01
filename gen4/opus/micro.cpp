// Where nearest-ten time goes: serialized calls, each origin picked after the
// previous answer. hot: 64 origins over and over. cold: all distinct.
#define main driver_main
#include "../../arena/gen4/driver.cpp"
#undef main
#include "engine.h"
namespace near4 { G4_INLINE void distances_probe(const Atlas&, const u8* r, const Place& w, float32x4_t* d) { Head h = Atlas::head(r); Atlas::distances(r, h, w.st, d); } }
int main(int argc, char** argv) {
    size_t n = stoull(argv[1]); int mode = atoi(argv[2]); mt19937_64 rng(5); Data d; near4::tuning.termAtlas = false;
    for (size_t i = 0; i < n; i++) d.add(origin4(rng, mode, uint32_t(i * 2654435761u)), {{"a", "a", "a"}});
    near4::Engine e(d.p.data(), d.t.data(), n); (void)argc; vector<Query> q; for (int i = 0; i < 1 << 18; i++) q.push_back({origin4(rng, mode, 0), INFINITY, {}});
    auto run = [&](const char* name, size_t span, auto f) { double best = 1e9; for (int r = 0; r < 5; r++) { size_t m = span < 1000 ? 200000 : span / 5; uint32_t x = 0; auto t = Clock4::now();
        for (size_t i = 0; i < m; i++) { uint64_t z = x; asm volatile("and %0, %0, xzr" : "+r"(z)); x = f(q[(r * m + i) % span + z]); } best = min(best, chrono::duration<double, nano>(Clock4::now() - t).count() / double(m)); } printf("%-14s %6.1f ns\n", name, best); };
    e.report(stdout); auto a = e.all; auto serial = [](uint64_t v) { asm volatile("" : : "r"(v)); };
    auto locate = [&](const Query& c) { auto w = near4::locate(c.center); return w.a; };
    auto find = [&](const Query& c) { auto w = near4::locate(c.center); uint32_t l = a.find(w); serial(l); return l; };
    auto load = [&](const Query& c) { auto w = near4::locate(c.center); uint32_t l = a.find(w); if (l == near4::none) return 0u; const uint8_t* r = a.lines + size_t(l) * 128; uint32_t s = 0; for (int i = 0; i < 4; i++) s += r[i * 256]; serial(s); return s; };
    auto full = [&](const Query& c) { uint32_t o[10]; size_t g = e.search(c, o); return o[0] + o[9] + uint32_t(g); };
    auto keys = [&](const Query& c) { auto w = near4::locate(c.center); uint32_t l = a.find(w); if (l == near4::none) return 0u; const uint8_t* r = a.lines + size_t(l) * 128; float32x4_t d[near4::Rs]; near4::distances_probe(a, r, w, d); float32x4_t m = d[0]; for (int i = 1; i < near4::Rs; i++) m = vminq_f32(m, d[i]); return vgetq_lane_u32(vreinterpretq_u32_f32(m), 0); };
    auto sorted = [&](const Query& c) { auto w = near4::locate(c.center); uint32_t l = a.find(w); if (l == near4::none) return 0u; const uint8_t* r = a.lines + size_t(l) * 128; float32x4_t d[near4::Rs]; near4::distances_probe(a, r, w, d); near4::V k[near4::Rs], o[3]; for (int i = 0; i < near4::Rs; i++) k[i] = vreinterpretq_u32_f32(d[i]); near4::smallest(k, o); return vgetq_lane_u32(veorq_u32(o[0], veorq_u32(o[1], o[2])), 0); };
    auto kernel = [&](const Query& c) { auto w = near4::locate(c.center); uint32_t l = a.find(w); uint32_t o[10]; if (l == near4::none) return 0u; int g = a.fast(l, w, INFINITY, o); return o[0] + o[9] + uint32_t(g); };
    run("empty", 64, [&](const Query& c) { uint32_t v; memcpy(&v, &c.center.x, 4); return v; });
    run("hot locate", 64, locate); run("hot find", 64, find); run("hot load", 64, load); run("hot keys", 64, keys); run("hot sorted", 64, sorted); run("hot kernel", 64, kernel); run("hot full", 64, full);
    run("cold find", 1 << 18, find); run("cold load", 1 << 18, load); run("cold full", 1 << 18, full);
}
