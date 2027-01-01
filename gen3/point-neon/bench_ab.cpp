// Interleaved A/B benchmark: point-neon vs atlas-opus vs nanoflann (same process, data, queries).
#include "api.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

#include "index.h"
#include "../../gen2/atlas-opus/atlas.h"

void* control(const Point*, size_t, int);
void release(void*);
void lookup(void*, const Point&, uint32_t*);

using Clock = std::chrono::steady_clock;
using Answer = std::array<uint32_t, 10>;

static Point samplePt(std::mt19937_64& rng, int mode, uint32_t id) {
    auto u = [&]() { return std::generate_canonical<double, 53>(rng); };
    std::normal_distribution<double> gauss;
    double a = std::asin(2 * u() - 1), b = 6.283185307179586 * u();
    if (mode == 1 && u() < 0.9) {
        int city = int(u() * 24);
        a = 0.9 * std::sin(4.7 * city) + 0.001 * gauss(rng);
        b = 3.141592653589793 + city * 2.4 + 0.001 * gauss(rng);
    } else if (mode == 2) {
        a = (int(u() * 20) - 10) * 0.03 + 0.000003 * gauss(rng);
        b = 3.1 + 0.4 * u();
    }
    return {std::cos(a) * std::cos(b), std::cos(a) * std::sin(b), std::sin(a), id};
}

struct Stats {
    size_t kinds[4] = {};
    size_t refined = 0;
    size_t outerSkipped = 0;
    size_t hops1 = 0, hops2 = 0, hops3p = 0;
};

static Stats profilePneon(const pneon::Index& ix, const std::vector<Point>& q) {
    Stats st{};
    uint32_t out[10];
    for (size_t i = 2000; i < q.size(); i++) {
        auto lk = pneon::locateKey(q[i]);
        auto stxy = pneon::locateST(lk);
        const uint32_t* t = ix.trie.data();
        uint64_t key = lk.key;
        int sh = ix.faceShift[lk.face];
        uint32_t e = t[ix.faceBase[lk.face] + (key >> sh)];
        int hops = 1;
        if (!(e & pneon::kLeafBit)) {
            key <<= (64 - sh);
            do {
                int bits = e >> 26;
                e = t[size_t(e & 0x3ffffffu) * 2 + (key >> (64 - bits))];
                key <<= bits;
                hops++;
            } while (!(e & pneon::kLeafBit));
        }
        if (hops == 1) st.hops1++;
        else if (hops == 2) st.hops2++;
        else st.hops3p++;

        uint32_t kind = (e >> 28) & 7u;
        st.kinds[kind]++;
        if (kind <= pneon::LEAF_FAST64) {
            const uint8_t* r = ix.arena + size_t(e & pneon::kOffMask) * 16;
            bool ok = (kind == pneon::LEAF_FAST32)
                ? pneon::Index::fastTier<8>(r, stxy, out)
                : pneon::Index::fastTier<16>(r, stxy, out);
            st.refined += !ok;
        }
    }
    return st;
}

int main(int argc, char** argv) {
    size_t n = argc > 1 ? std::stoull(argv[1]) : 100000;
    uint64_t seed = argc > 2 ? std::stoull(argv[2]) : 42;
    int shapeFilter = argc > 3 ? std::atoi(argv[3]) : -1;
    std::mt19937_64 rng(seed);
    const char* names[3] = {"sphere", "urban", "roads"};

    for (int m = 0; m < 3; m++) {
        std::vector<Point> p, q;
        p.reserve(n);
        q.reserve(12000);
        for (size_t i = 0; i < n; i++) p.push_back(samplePt(rng, m, uint32_t(i * 2654435761u)));
        for (int i = 0; i < 12000; i++) q.push_back(samplePt(rng, m, 0));
        if (shapeFilter >= 0 && m != shapeFilter) continue;

        auto t0 = Clock::now();
        auto* pn = pneon::make(p.data(), n);
        double pnBuild = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();

        auto t1 = Clock::now();
        auto* at = atlas::make(p.data(), n);
        double atBuild = std::chrono::duration<double, std::milli>(Clock::now() - t1).count();

        void* nf = control(p.data(), n, 16);

        for (size_t i = 0; i < q.size(); i++) {
            Answer a{}, b{};
            pn->query(q[i], a.data());
            at->query(q[i], b.data());
            if (a != b) {
                fprintf(stderr, "MISMATCH %s at query %zu!\n", names[m], i);
                return 1;
            }
        }

        std::vector<long long> pnT, atT, nfT;
        pnT.reserve(10000); atT.reserve(10000); nfT.reserve(10000);
        for (size_t base = 2000; base < 12000; base += 250) {
            for (size_t i = base; i < base + 250; i++) {
                Answer a{};
                auto s = Clock::now();
                pn->query(q[i], a.data());
                pnT.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - s).count());
            }
            for (size_t i = base; i < base + 250; i++) {
                Answer a{};
                auto s = Clock::now();
                at->query(q[i], a.data());
                atT.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - s).count());
            }
            for (size_t i = base; i < base + 250; i++) {
                Answer a{};
                auto s = Clock::now();
                lookup(nf, q[i], a.data());
                nfT.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - s).count());
            }
        }

        double pnWarm = 1e9, atWarm = 1e9, nfWarm = 1e9;
        std::vector<Answer> ans(10000);
        for (int r = 0; r < 3; r++) {
            auto s0 = Clock::now();
            for (size_t i = 0; i < 10000; i++) pn->query(q[2000 + i], ans[i].data());
            pnWarm = std::min(pnWarm, std::chrono::duration<double, std::nano>(Clock::now() - s0).count() / 10000.0);

            auto s1 = Clock::now();
            for (size_t i = 0; i < 10000; i++) at->query(q[2000 + i], ans[i].data());
            atWarm = std::min(atWarm, std::chrono::duration<double, std::nano>(Clock::now() - s1).count() / 10000.0);

            auto s2 = Clock::now();
            for (size_t i = 0; i < 10000; i++) lookup(nf, q[2000 + i], ans[i].data());
            nfWarm = std::min(nfWarm, std::chrono::duration<double, std::nano>(Clock::now() - s2).count() / 10000.0);
        }

        std::sort(pnT.begin(), pnT.end());
        std::sort(atT.begin(), atT.end());
        std::sort(nfT.begin(), nfT.end());

        Stats st = profilePneon(*pn, q);

        printf("\n=== %s n=%zu ===\n", names[m], n);
        printf("  point-neon: build=%.0fms mem=%.1fB/pt (arena=%.1f trie=%.1f)  p50=%lldns p99=%lldns warm=%.1fns  (vs nano16: p50=%.2fx p99=%.2fx warm=%.2fx)\n",
               pnBuild, double(pn->bytes()) / n, double(pn->arenaBytes) / n, 4.0 * pn->trie.size() / n,
               pnT[4999], pnT[9899], pnWarm,
               double(nfT[4999]) / pnT[4999], double(nfT[9899]) / pnT[9899], nfWarm / pnWarm);
        printf("  atlas-opus: build=%.0fms mem=%.1fB/pt (arena=%.1f trie=%.1f)  p50=%lldns p99=%lldns warm=%.1fns  (vs nano16: p50=%.2fx p99=%.2fx warm=%.2fx)\n",
               atBuild, double(at->bytes()) / n, double(at->arenaBytes) / n, 4.0 * at->trie.size() / n,
               atT[4999], atT[9899], atWarm,
               double(nfT[4999]) / atT[4999], double(nfT[9899]) / atT[9899], nfWarm / atWarm);
        printf("  nano16:                                                p50=%lldns p99=%lldns warm=%.1fns\n",
               nfT[4999], nfT[9899], nfWarm);
        printf("  pneon hits: F32=%zu F64=%zu EXACT=%zu TREE=%zu refined=%zu | hops 1=%zu 2=%zu 3+=%zu\n",
               st.kinds[0], st.kinds[1], st.kinds[2], st.kinds[3], st.refined,
               st.hops1, st.hops2, st.hops3p);

        release(nf);
        delete at;
        delete pn;
    }
    return 0;
}
