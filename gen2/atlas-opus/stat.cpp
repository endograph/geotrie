// Noise-free structure statistics. Usage: stat N SHAPE SEED
#define main driver_main
#include "driver.cpp"
#undef main
#include "entry.cpp"
int main(int, char** v) {
    size_t n = stoull(v[1]); int m = atoi(v[2]); mt19937_64 g(stoull(v[3])); vector<Point> p;
    for (size_t i = 0; i < n; i++) p.push_back(sample(g, m, uint32_t(i * 2654435761u)));
    auto* ix = static_cast<atlas::Index*>(build(p.data(), n));
    int N = 200000, tree = 0, exact = 0, refined = 0; double loads = 0, list = 0;
    for (int i = 0; i < N; i++) {
        Point q = sample(g, m, 0); auto w = atlas::locate(q); uint32_t e = ix->find(w), o[10];
        uint64_t key = w.key; uint32_t t = ix->trie[(uint64_t(w.face) << (64 - ix->topShift)) | key >> ix->topShift]; key <<= 64 - ix->topShift; loads++;
        while (!(t >> 30)) { int b = t >> 25; t = ix->trie[size_t(t & 0x1ffffff) * 2 + (key >> (64 - b))]; key <<= b; loads++; }
        const uint8_t* r = ix->arena + size_t(e & atlas::lowbits) * 8;
        if (e >> 30 == 1) refined += !ix->fast(r, w.st, o), list += reinterpret_cast<const atlas::Head*>(r)->count & atlas::countMask;
        else if (e >> 30 == 2) exact++; else tree++;
    }
    printf("%-6s n=%zu  B/pt %.1f  build %.2fs work %.0f  trie loads %.2f  list %.1f  refined %.3f%% exact %.3f%% tree %.3f%%\n", array{"sphere", "urban", "roads"}[m], n,
           double(ix->bytes()) / n, ix->seconds, ix->work, loads / N, list / N, 100. * refined / N, 100. * exact / N, 100. * tree / N);
}
