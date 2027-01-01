// Cold latency until k lines at a given stride have all arrived, each fetch after
// the previous one. Median of rotating rounds. Usage: stride [MB]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
int main(int argc, char** argv) {
    size_t size = size_t(argc > 1 ? atoi(argv[1]) : 60) << 20; auto* m = static_cast<uint8_t*>(aligned_alloc(16384, size)); uint64_t z = 1; for (size_t i = 0; i < size; i += 8) { z = z * 6364136223846793005ull + 1442695040888963407ull; memcpy(m + i, &z, 8); }
    const size_t strides[] = {128, 256, 384, 512, 768, 1024, 2176, 4224}; const int ks[] = {1, 3, 4, 5, 6, 7}; std::vector<double> t[8][6]; uint64_t x = 88172645463325252ull;
    for (int r = 0; r < 9; r++) for (int a = 0; a < 8; a++) for (int b = 0; b < 6; b++) { const int n = 12000; size_t stride = strides[(a + r) % 8]; int k = ks[b]; auto s0 = std::chrono::steady_clock::now();
        for (int i = 0; i < n; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; const uint8_t* p = m + (x % (size / 128 - 256)) * 128; uint64_t s = 0; for (int j = 0; j < k; j++) s += p[size_t(j) * stride]; asm volatile("and %0,%0,xzr" : "+r"(s)); x += s; }
        t[(a + r) % 8][b].push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - s0).count() / n); }
    printf("stride "); for (int k : ks) printf("  %d lines", k); puts("");
    for (int a = 0; a < 8; a++) { printf("%6zu ", strides[a]); for (auto& v : t[a]) { std::sort(v.begin(), v.end()); printf(" %7.1f ", v[v.size() / 2]); } puts(""); }
}
