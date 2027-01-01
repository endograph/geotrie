#include "api.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

using namespace curve;

// ============================================================================
// Baseline Reference Curves: Morton (Z-order) and Hilbert
// ============================================================================
namespace ref {

inline uint64_t split_by_1(uint32_t a) {
    uint64_t x = a;
    x = (x | (x << 16)) & 0x0000FFFF0000FFFFULL;
    x = (x | (x << 8)) & 0x00FF00FF00FF00FFULL;
    x = (x | (x << 4)) & 0x0F0F0F0F0F0F0F0FULL;
    x = (x | (x << 2)) & 0x3333333333333333ULL;
    x = (x | (x << 1)) & 0x5555555555555555ULL;
    return x;
}

inline uint64_t morton_encode(XY p) {
    return (split_by_1(p.x) << 1) | split_by_1(p.y);
}

// Fast 4-level Hilbert baseline (matches real-world fast Hilbert)
struct RefHilbert {
    uint16_t enc4[4][256]{};
    constexpr RefHilbert() {
        constexpr uint8_t dec1_xy[4][4] = {
            {0, 1, 3, 2}, {0, 2, 3, 1}, {3, 2, 0, 1}, {3, 1, 0, 2}};
        constexpr uint8_t dec1_ns[4][4] = {
            {1, 0, 0, 3}, {0, 1, 1, 2}, {3, 2, 2, 1}, {2, 3, 3, 0}};
        uint8_t enc1[4][4]{};
        for (uint8_t s = 0; s < 4; ++s)
            for (uint8_t q = 0; q < 4; ++q)
                enc1[s][dec1_xy[s][q]] = static_cast<uint8_t>((dec1_ns[s][q] << 2) | q);
        for (uint8_t s0 = 0; s0 < 4; ++s0) {
            for (uint32_t x4 = 0; x4 < 16; ++x4) {
                for (uint32_t y4 = 0; y4 < 16; ++y4) {
                    uint8_t s = s0, h8 = 0;
                    for (int b = 3; b >= 0; --b) {
                        uint8_t xy = static_cast<uint8_t>((((x4 >> b) & 1u) << 1) | ((y4 >> b) & 1u));
                        uint8_t v = enc1[s][xy];
                        h8 = static_cast<uint8_t>((h8 << 2) | (v & 3u));
                        s = v >> 2;
                    }
                    enc4[s0][(x4 << 4) | y4] = static_cast<uint16_t>((uint16_t(s) << 8) | h8);
                }
            }
        }
    }
};
constexpr RefHilbert kRefHilbert{};

inline uint64_t hilbert_encode(XY p) {
    uint64_t h = 0;
    uint8_t s = 0;
    for (int shift = 28; shift >= 0; shift -= 4) {
        uint32_t idx = (((p.x >> shift) & 0xFu) << 4) | ((p.y >> shift) & 0xFu);
        uint16_t v = kRefHilbert.enc4[s][idx];
        h = (h << 8) | (v & 0xFFu);
        s = static_cast<uint8_t>(v >> 8);
    }
    return h;
}

} // namespace ref

// ============================================================================
// Exact Runner Simulator: 64-record pages + packed 8-way bounding boxes
// ============================================================================
struct PackedIndex {
    struct Node {
        Box box;
        uint32_t child_begin;
        uint32_t child_end;
        bool is_page_level;
    };
    std::vector<Box> page_boxes;
    std::vector<std::vector<Node>> levels; // levels[0] = above pages, levels.back() = root

    void build(const std::vector<std::pair<uint64_t, XY>>& sorted) {
        page_boxes.clear();
        levels.clear();
        size_t n = sorted.size();
        size_t num_pages = (n + 63) / 64;
        page_boxes.resize(num_pages);
        for (size_t p = 0; p < num_pages; ++p) {
            size_t b = p * 64;
            size_t e = std::min(n, b + 64);
            uint32_t x0 = UINT32_MAX, x1 = 0, y0 = UINT32_MAX, y1 = 0;
            for (size_t i = b; i < e; ++i) {
                XY pt = sorted[i].second;
                if (pt.x < x0) x0 = pt.x;
                if (pt.x > x1) x1 = pt.x;
                if (pt.y < y0) y0 = pt.y;
                if (pt.y > y1) y1 = pt.y;
            }
            page_boxes[p] = {{x0, y0}, {x1, y1}};
        }
        // Build packed 8-way bounding box tree bottom-up
        if (num_pages <= 1) return;
        std::vector<Node> cur;
        for (size_t i = 0; i < num_pages; i += 8) {
            size_t e = std::min(num_pages, i + 8);
            Box bb = page_boxes[i];
            for (size_t j = i + 1; j < e; ++j) {
                bb.lo.x = std::min(bb.lo.x, page_boxes[j].lo.x);
                bb.lo.y = std::min(bb.lo.y, page_boxes[j].lo.y);
                bb.hi.x = std::max(bb.hi.x, page_boxes[j].hi.x);
                bb.hi.y = std::max(bb.hi.y, page_boxes[j].hi.y);
            }
            cur.push_back({bb, uint32_t(i), uint32_t(e), true});
        }
        levels.push_back(std::move(cur));
        while (levels.back().size() > 1) {
            const auto& prev = levels.back();
            std::vector<Node> next;
            for (size_t i = 0; i < prev.size(); i += 8) {
                size_t e = std::min(prev.size(), i + 8);
                Box bb = prev[i].box;
                for (size_t j = i + 1; j < e; ++j) {
                    bb.lo.x = std::min(bb.lo.x, prev[j].box.lo.x);
                    bb.lo.y = std::min(bb.lo.y, prev[j].box.lo.y);
                    bb.hi.x = std::max(bb.hi.x, prev[j].box.hi.x);
                    bb.hi.y = std::max(bb.hi.y, prev[j].box.hi.y);
                }
                next.push_back({bb, uint32_t(i), uint32_t(e), false});
            }
            levels.push_back(std::move(next));
        }
    }

    static bool intersects(const Window& w, const Box& b) {
        uint64_t dx = 0;
        if (w.center.x < b.lo.x) dx = uint64_t(b.lo.x) - w.center.x;
        else if (w.center.x > b.hi.x) dx = uint64_t(w.center.x) - b.hi.x;
        uint64_t dy = 0;
        if (w.center.y < b.lo.y) dy = uint64_t(b.lo.y) - w.center.y;
        else if (w.center.y > b.hi.y) dy = uint64_t(w.center.y) - b.hi.y;
        __uint128_t d2 = __uint128_t(dx) * dx + __uint128_t(dy) * dy;
        __uint128_t r2 = __uint128_t(w.radius) * w.radius;
        return d2 <= r2;
    }

    void traverse(int lvl, uint32_t idx, const Window& w, std::vector<uint32_t>& hit_pages) const {
        const Node& nd = levels[lvl][idx];
        if (!intersects(w, nd.box)) return;
        if (nd.is_page_level) {
            for (uint32_t p = nd.child_begin; p < nd.child_end; ++p) {
                if (intersects(w, page_boxes[p])) hit_pages.push_back(p);
            }
        } else {
            for (uint32_t c = nd.child_begin; c < nd.child_end; ++c) {
                traverse(lvl - 1, c, w, hit_pages);
            }
        }
    }

    void query(const Window& w, uint32_t& pages_read, uint32_t& runs) const {
        if (page_boxes.empty()) {
            pages_read = 0;
            runs = 0;
            return;
        }
        std::vector<uint32_t> hits;
        if (levels.empty()) {
            if (intersects(w, page_boxes[0])) hits.push_back(0);
        } else {
            traverse(int(levels.size()) - 1, 0, w, hits);
        }
        pages_read = static_cast<uint32_t>(hits.size());
        if (hits.empty()) {
            runs = 0;
            return;
        }
        // Traversal visits children in ascending page order
        runs = 1;
        for (size_t i = 1; i < hits.size(); ++i) {
            if (hits[i] != hits[i - 1] + 1) ++runs;
        }
    }
};

// ============================================================================
// Workload Generators (Uniform, Clustered, Road Corridors, Coastal, Shift)
// ============================================================================
inline uint32_t clamp_u32(double v) {
    if (v <= 0.0) return 0;
    if (v >= 4294967295.0) return 0xFFFFFFFFu;
    return static_cast<uint32_t>(v);
}

struct Dataset {
    std::string name;
    std::vector<XY> points;
    std::vector<Window> train;
    std::vector<Window> test;
};

Dataset make_uniform(size_t n, uint64_t seed) {
    std::mt19937_64 rng(seed);
    Dataset ds;
    ds.name = "uniform";
    ds.points.resize(n);
    for (size_t i = 0; i < n; ++i) {
        ds.points[i] = {uint32_t(rng()), uint32_t(rng())};
    }
    auto make_q = [&](size_t qn) {
        std::vector<Window> q(qn);
        std::uniform_real_distribution<double> rdist(3e7, 1.5e8);
        for (size_t i = 0; i < qn; ++i) {
            q[i] = {{uint32_t(rng()), uint32_t(rng())}, clamp_u32(rdist(rng))};
        }
        return q;
    };
    ds.train = make_q(1000);
    ds.test = make_q(1000);
    return ds;
}

Dataset make_clustered(size_t n, uint64_t seed) {
    std::mt19937_64 rng(seed);
    Dataset ds;
    ds.name = "clustered";
    const int K = 16;
    std::vector<XY> centers(K);
    std::vector<double> sigmas(K);
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    for (int i = 0; i < K; ++i) {
        centers[i] = {uint32_t(rng()), uint32_t(rng())};
        sigmas[i] = 2e7 + 1.2e8 * u01(rng);
    }
    std::normal_distribution<double> norm(0.0, 1.0);
    ds.points.resize(n);
    for (size_t i = 0; i < n; ++i) {
        if (u01(rng) < 0.08) {
            ds.points[i] = {uint32_t(rng()), uint32_t(rng())};
        } else {
            int c = int(rng() % K);
            double x = double(centers[c].x) + norm(rng) * sigmas[c];
            double y = double(centers[c].y) + norm(rng) * sigmas[c];
            ds.points[i] = {clamp_u32(x), clamp_u32(y)};
        }
    }
    auto make_q = [&](size_t qn) {
        std::vector<Window> q(qn);
        std::uniform_real_distribution<double> rdist(1e7, 8e7);
        for (size_t i = 0; i < qn; ++i) {
            const XY& p = ds.points[rng() % n];
            q[i] = {p, clamp_u32(rdist(rng))};
        }
        return q;
    };
    ds.train = make_q(1000);
    ds.test = make_q(1000);
    return ds;
}

Dataset make_roads(size_t n, uint64_t seed) {
    std::mt19937_64 rng(seed);
    Dataset ds;
    ds.name = "roads";
    struct Seg { double x0, y0, x1, y1, w; };
    std::vector<Seg> segs = {
        {1e8, 2.12e9, 4.1e9, 2.16e9, 1.5e7}, // major E-W highway near midline
        {2.10e9, 1e8, 2.18e9, 4.1e9, 1.5e7}, // major N-S highway near midline
        {2e8, 8e8, 4.0e9, 8.5e8, 1.2e7},     // southern E-W corridor
        {2e8, 3.4e9, 4.0e9, 3.45e9, 1.2e7},  // northern E-W corridor
        {5e8, 5e8, 3.8e9, 3.7e9, 1.8e7},     // diagonal arterial
        {3.7e9, 4e8, 6e8, 3.6e9, 1.8e7},     // cross diagonal
    };
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    std::normal_distribution<double> norm(0.0, 1.0);
    ds.points.resize(n);
    for (size_t i = 0; i < n; ++i) {
        if (u01(rng) < 0.05) {
            ds.points[i] = {uint32_t(rng()), uint32_t(rng())};
        } else {
            const Seg& s = segs[rng() % segs.size()];
            double t = u01(rng);
            double x = s.x0 + t * (s.x1 - s.x0) + norm(rng) * s.w;
            double y = s.y0 + t * (s.y1 - s.y0) + norm(rng) * s.w;
            ds.points[i] = {clamp_u32(x), clamp_u32(y)};
        }
    }
    auto make_q = [&](size_t qn) {
        std::vector<Window> q(qn);
        std::uniform_real_distribution<double> rdist(1.5e7, 9e7);
        for (size_t i = 0; i < qn; ++i) {
            const XY& p = ds.points[rng() % n];
            q[i] = {p, clamp_u32(rdist(rng))};
        }
        return q;
    };
    ds.train = make_q(1000);
    ds.test = make_q(1000);
    return ds;
}

Dataset make_coastal(size_t n, uint64_t seed) {
    std::mt19937_64 rng(seed);
    Dataset ds;
    ds.name = "coastal";
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    std::normal_distribution<double> norm(0.0, 1.0);
    std::exponential_distribution<double> expd(1.0);
    ds.points.resize(n);
    for (size_t i = 0; i < n; ++i) {
        double y = u01(rng) * 4294967295.0;
        double coast_x = 2.0e9 + 5.0e8 * std::sin(y / 6.0e8) + 2.0e8 * std::cos(y / 2.2e8);
        double x;
        if (u01(rng) < 0.70) {
            // Dense coastal band
            x = coast_x + norm(rng) * 4.0e7;
        } else {
            // Sparse inland to the right (empty ocean on the left)
            x = coast_x + expd(rng) * 5.0e8;
        }
        ds.points[i] = {clamp_u32(x), clamp_u32(y)};
    }
    auto make_q = [&](size_t qn) {
        std::vector<Window> q(qn);
        std::uniform_real_distribution<double> rdist(1.5e7, 9e7);
        for (size_t i = 0; i < qn; ++i) {
            const XY& p = ds.points[rng() % n];
            q[i] = {p, clamp_u32(rdist(rng))};
        }
        return q;
    };
    ds.train = make_q(1000);
    ds.test = make_q(1000);
    return ds;
}

Dataset make_shift(size_t n, uint64_t seed) {
    Dataset ds = make_clustered(n, seed);
    ds.name = "shift";
    std::mt19937_64 rng(seed ^ 0x9E3779B97F4A7C15ULL);
    // Train only in left half with small radii; test in right half with larger radii!
    ds.train.clear();
    ds.test.clear();
    std::uniform_real_distribution<double> r_small(1e7, 4e7);
    std::uniform_real_distribution<double> r_large(4e7, 1.4e8);
    for (size_t i = 0; i < 1000; ++i) {
        XY p = ds.points[rng() % n];
        if (p.x >= 0x80000000u) p.x -= 0x80000000u;
        ds.train.push_back({p, clamp_u32(r_small(rng))});
    }
    for (size_t i = 0; i < 1000; ++i) {
        XY p = ds.points[rng() % n];
        if (p.x < 0x80000000u) p.x += 0x80000000u;
        ds.test.push_back({p, clamp_u32(r_large(rng))});
    }
    return ds;
}

// ============================================================================
// Exhaustive Correctness Tests
// ============================================================================
void verify_model(const Model* m, const std::vector<XY>& sample_pts, const char* label) {
    assert(bytes(m) <= 1024 * 1024);

    // 1. Boundary & corner round-trip
    const uint32_t edge_vals[] = {0u, 1u, 2u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFEu, 0xFFFFFFFFu};
    for (uint32_t x : edge_vals) {
        for (uint32_t y : edge_vals) {
            XY p{x, y};
            uint64_t k = encode(m, p);
            XY d = decode(m, k);
            assert(d.x == p.x && d.y == p.y);
            Box b64 = bounds(m, k, 64);
            assert(b64.lo.x == p.x && b64.hi.x == p.x && b64.lo.y == p.y && b64.hi.y == p.y);
        }
    }

    // 2. Data points round-trip
    for (size_t i = 0; i < sample_pts.size(); i += std::max<size_t>(1, sample_pts.size() / 5000)) {
        XY p = sample_pts[i];
        uint64_t k = encode(m, p);
        XY d = decode(m, k);
        assert(d.x == p.x && d.y == p.y);
    }

    // 3. Random 64-bit keys round-trip (empty space + bijection check)
    std::mt19937_64 rng(12345);
    for (int i = 0; i < 50000; ++i) {
        uint64_t k = rng();
        XY p = decode(m, k);
        uint64_t k2 = encode(m, p);
        assert(k2 == k);
    }

    // 4. Depth 0..64 exact area, nesting, low-bit invariance, sibling complementarity
    Box b0 = bounds(m, rng(), 0);
    assert(b0.lo.x == 0 && b0.lo.y == 0 && b0.hi.x == 0xFFFFFFFFu && b0.hi.y == 0xFFFFFFFFu);

    for (int t = 0; t < 200; ++t) {
        uint64_t k = rng();
        XY p = decode(m, k);
        Box prev = bounds(m, k, 0);
        for (unsigned d = 1; d <= 64; ++d) {
            Box cur = bounds(m, k, d);
            // Low-bit invariance
            uint64_t noise = (d == 64) ? 0ULL : (rng() & ((1ULL << (64 - d)) - 1ULL));
            uint64_t k_noisy = (d == 64) ? k : ((k & ~((1ULL << (64 - d)) - 1ULL)) | noise);
            Box cur2 = bounds(m, k_noisy, d);
            assert(cur.lo.x == cur2.lo.x && cur.lo.y == cur2.lo.y &&
                   cur.hi.x == cur2.hi.x && cur.hi.y == cur2.hi.y);

            // Contains decoded point
            assert(p.x >= cur.lo.x && p.x <= cur.hi.x && p.y >= cur.lo.y && p.y <= cur.hi.y);

            // Exact area = 2^(64 - d)
            __uint128_t w = __uint128_t(cur.hi.x) - cur.lo.x + 1;
            __uint128_t h = __uint128_t(cur.hi.y) - cur.lo.y + 1;
            __uint128_t expected = __uint128_t(1) << (64 - d);
            assert(w * h == expected);

            // Sibling complementarity: flipping bit (64-d) gives exact other half of prev
            uint64_t sib_k = k ^ (1ULL << (64 - d));
            Box sib = bounds(m, sib_k, d);
            bool x_split = (cur.lo.y == prev.lo.y && cur.hi.y == prev.hi.y &&
                            sib.lo.y == prev.lo.y && sib.hi.y == prev.hi.y &&
                            ((cur.lo.x == prev.lo.x && cur.hi.x + 1 == sib.lo.x && sib.hi.x == prev.hi.x) ||
                             (sib.lo.x == prev.lo.x && sib.hi.x + 1 == cur.lo.x && cur.hi.x == prev.hi.x)));
            bool y_split = (cur.lo.x == prev.lo.x && cur.hi.x == prev.hi.x &&
                            sib.lo.x == prev.lo.x && sib.hi.x == prev.hi.x &&
                            ((cur.lo.y == prev.lo.y && cur.hi.y + 1 == sib.lo.y && sib.hi.y == prev.hi.y) ||
                             (sib.lo.y == prev.lo.y && sib.hi.y + 1 == cur.lo.y && cur.hi.y == prev.hi.y)));
            assert(x_split != y_split);
            prev = cur;
        }
    }

    // 5. Exhaustive prefix coverage for depth 58..63 (all 2^(64-d) points inside Box)
    for (unsigned d = 58; d <= 63; ++d) {
        uint64_t prefix = rng() & ~((1ULL << (64 - d)) - 1ULL);
        Box b = bounds(m, prefix, d);
        uint64_t count = 1ULL << (64 - d);
        uint64_t bw = uint64_t(b.hi.x) - b.lo.x + 1;
        uint64_t bh = uint64_t(b.hi.y) - b.lo.y + 1;
        assert(bw * bh == count);
        std::vector<uint8_t> seen(count, 0);
        for (uint64_t s = 0; s < count; ++s) {
            XY p = decode(m, prefix | s);
            assert(p.x >= b.lo.x && p.x <= b.hi.x && p.y >= b.lo.y && p.y <= b.hi.y);
            uint64_t idx = (p.y - b.lo.y) * bw + (p.x - b.lo.x);
            assert(seen[idx] == 0);
            seen[idx] = 1;
        }
    }

    std::printf("[PASS] invariants verified for %s (bytes=%zu)\n", label, bytes(m));
}

// ============================================================================
// Benchmark Harness
// ============================================================================
struct BenchStats {
    double p50_pages, p95_pages;
    double p50_runs, p95_runs;
    double enc_ns;
};

template <typename EncFn>
BenchStats run_bench(const Dataset& ds, EncFn&& enc_fn) {
    const size_t n = ds.points.size();
    std::vector<std::pair<uint64_t, XY>> kv(n);

    // Measure encode speed
    auto t0 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < n; ++i) {
        kv[i] = {enc_fn(ds.points[i]), ds.points[i]};
    }
    auto t1 = std::chrono::steady_clock::now();
    double enc_ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / double(n);

    std::sort(kv.begin(), kv.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    PackedIndex idx;
    idx.build(kv);

    std::vector<uint32_t> pages(ds.test.size()), runs(ds.test.size());
    for (size_t i = 0; i < ds.test.size(); ++i) {
        idx.query(ds.test[i], pages[i], runs[i]);
    }
    std::sort(pages.begin(), pages.end());
    std::sort(runs.begin(), runs.end());

    auto pct = [](const std::vector<uint32_t>& v, double p) {
        size_t i = std::min(v.size() - 1, size_t(p * double(v.size())));
        return double(v[i]);
    };
    return {pct(pages, 0.50), pct(pages, 0.95), pct(runs, 0.50), pct(runs, 0.95), enc_ns};
}

int main() {
    // Edge case tests
    {
        Model* m0 = compile(nullptr, 0, nullptr, 0);
        verify_model(m0, {}, "empty(n=0)");
        release(m0);

        XY one{42, 99};
        Model* m1 = compile(&one, 1, nullptr, 0);
        verify_model(m1, {one}, "single(n=1)");
        release(m1);

        std::vector<XY> dup(200, XY{123456789u, 987654321u});
        Model* md = compile(dup.data(), dup.size(), nullptr, 0);
        verify_model(md, dup, "duplicates(n=200)");
        release(md);
    }

    const size_t N = 50000;
    std::vector<Dataset> datasets = {
        make_uniform(N, 42),
        make_clustered(N, 43),
        make_roads(N, 44),
        make_coastal(N, 45),
        make_shift(N, 46),
    };

    std::printf("\n%-10s | %-8s | %7s %7s | %7s %7s | %7s | %7s %7s\n",
                "dataset", "curve", "p50_pg", "p95_pg", "p50_run", "p95_run", "enc_ns", "cmp_ms", "kB");
    std::printf("------------------------------------------------------------------------------------\n");

    for (const auto& ds : datasets) {
        auto c0 = std::chrono::steady_clock::now();
        Model* m = compile(ds.points.data(), ds.points.size(), ds.train.data(), ds.train.size());
        auto c1 = std::chrono::steady_clock::now();
        double cmp_ms = std::chrono::duration<double, std::milli>(c1 - c0).count();

        // Determinism check
        Model* m_det = compile(ds.points.data(), ds.points.size(), ds.train.data(), ds.train.size());
        assert(bytes(m) == bytes(m_det));
        for (size_t i = 0; i < 100; ++i) {
            assert(encode(m, ds.points[i]) == encode(m_det, ds.points[i]));
        }
        release(m_det);

        verify_model(m, ds.points, ds.name.c_str());

        auto s_morton = run_bench(ds, [](XY p) { return ref::morton_encode(p); });
        auto s_hilbert = run_bench(ds, [](XY p) { return ref::hilbert_encode(p); });
        auto s_neon = run_bench(ds, [m](XY p) { return encode(m, p); });

        // Measure decode and bounds speed on Neon
        auto d0 = std::chrono::steady_clock::now();
        uint64_t sink = 0;
        for (size_t i = 0; i < N; ++i) {
            XY p = decode(m, uint64_t(i) * 0x9E3779B97F4A7C15ULL);
            sink ^= p.x ^ p.y;
        }
        auto d1 = std::chrono::steady_clock::now();
        double dec_ns = std::chrono::duration<double, std::nano>(d1 - d0).count() / double(N);

        auto b0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < N; ++i) {
            Box bx = bounds(m, uint64_t(i) * 0x9E3779B97F4A7C15ULL, unsigned((i % 64) + 1));
            sink ^= bx.lo.x ^ bx.hi.y;
        }
        auto b1 = std::chrono::steady_clock::now();
        double bnd_ns = std::chrono::duration<double, std::nano>(b1 - b0).count() / double(N);
        if (sink == 1) std::printf(" ");

        std::printf("%-10s | %-8s | %7.1f %7.1f | %7.1f %7.1f | %7.1f | %7s %7s\n",
                    ds.name.c_str(), "morton", s_morton.p50_pages, s_morton.p95_pages,
                    s_morton.p50_runs, s_morton.p95_runs, s_morton.enc_ns, "-", "-");
        std::printf("%-10s | %-8s | %7.1f %7.1f | %7.1f %7.1f | %7.1f | %7s %7s\n",
                    ds.name.c_str(), "hilbert", s_hilbert.p50_pages, s_hilbert.p95_pages,
                    s_hilbert.p50_runs, s_hilbert.p95_runs, s_hilbert.enc_ns, "-", "-");
        std::printf("%-10s | %-8s | %7.1f %7.1f | %7.1f %7.1f | %7.1f | %7.1f %7.1f  (dec=%.1fns bnd=%.1fns)\n",
                    ds.name.c_str(), "neon", s_neon.p50_pages, s_neon.p95_pages,
                    s_neon.p50_runs, s_neon.p95_runs, s_neon.enc_ns, cmp_ms, double(bytes(m)) / 1024.0,
                    dec_ns, bnd_ns);
        std::printf("------------------------------------------------------------------------------------\n");

        release(m);
    }
    return 0;
}
