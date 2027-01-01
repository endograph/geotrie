#include "engine.hpp"
#include "prefix_index.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <unistd.h>
#include <vector>

using namespace region_neon;

struct BenchResult {
    double build_ms = 0;
    double p50_us = 0;
    double p99_us = 0;
    double mean_us = 0;
    size_t mem_bytes = 0;
    uint64_t checksum = 0;
};

static void generate_workload(Builder& b, std::vector<Query>& queries,
                              uint32_t n_objects, uint32_t n_queries,
                              int mode, uint32_t seed) {
    // mode 0: mixed-scale uniform (all 5 kinds, scales 2..200k, origin crossings)
    // mode 1: clustered urban + long trajectories/polylines (10 clusters + background)
    // mode 2: 3D + spacetime selective (heavy Z and T filtering, where 2D prefix struggles)
    std::mt19937 rng(seed);
    auto rint = [&](int32_t lo, int32_t hi) {
        return std::uniform_int_distribution<int32_t>(lo, hi)(rng);
    };
    const int scales[] = {5, 50, 500, 5000, 50000};
    int32_t cx_c[10], cy_c[10];
    for (int i = 0; i < 10; ++i) {
        cx_c[i] = rint(-800000, 800000);
        cy_c[i] = rint(-800000, 800000);
    }

    for (uint32_t id = 1; id <= n_objects; ++id) {
        int kind = static_cast<int>(id % 5);
        int s = scales[rng() % 5];
        if (mode == 2 && (id % 5 == 0)) kind = 3;  // extra V
        if (mode == 2 && (id % 5 == 1)) kind = 4;  // extra T

        int32_t x, y;
        if (mode == 1 && (rng() % 10 != 0)) {
            int c = rng() % 10;
            s = scales[rng() % 3];  // tighter objects in cities
            x = std::clamp(cx_c[c] + rint(-20000, 20000), -1000000, 1000000 - s);
            y = std::clamp(cy_c[c] + rint(-20000, 20000), -1000000, 1000000 - s);
        } else {
            x = rint(-1000000, 1000000 - s);
            y = rint(-1000000, 1000000 - s);
        }

        if (kind == 0) {
            b.add_point(id, x, y);
        } else if (kind == 1) {
            uint32_t cnt = (mode == 1 && (id / 5) % 20 == 0) ? 48 : 4;
            std::vector<int32_t> xy(2 * cnt);
            int32_t px = x, py = y;
            for (uint32_t i = 0; i < cnt; ++i) {
                xy[2 * i] = px;
                xy[2 * i + 1] = py;
                px = std::clamp(px + rint(-s, s), -1000000, 1000000);
                py = std::clamp(py + rint(-s, s), -1000000, 1000000);
            }
            b.add_polyline(id, xy.data(), cnt);
        } else if (kind == 2) {
            int32_t w = std::max(4, s), h = std::max(4, s);
            int32_t xy[] = {
                x, y,
                x + w, y,
                x + w, y + h / 3,
                x + w / 3, y + h / 3,
                x + w / 3, y + h,
                x, y + h
            };
            b.add_polygon(id, xy, 6);
        } else if (kind == 3) {
            int32_t z = rint(-500000, 500000);
            int32_t sz = (mode == 2) ? rint(10, 5000) : scales[rng() % 4];
            b.add_box(id, x, y, std::max(-1000000, z - sz),
                      std::min(1000000, x + s), std::min(1000000, y + s),
                      std::min(1000000, z + sz));
        } else {
            uint32_t cnt = (mode == 1 && (id / 5) % 20 == 0) ? 48 : 5;
            std::vector<int32_t> xyt(3 * cnt);
            int32_t px = x, py = y;
            int32_t t = rint(-900000, 800000);
            for (uint32_t i = 0; i < cnt; ++i) {
                xyt[3 * i] = px;
                xyt[3 * i + 1] = py;
                xyt[3 * i + 2] = t;
                px = std::clamp(px + rint(-s, s), -1000000, 1000000);
                py = std::clamp(py + rint(-s, s), -1000000, 1000000);
                t = std::min(1000000, t + 1 + rint(10, 1000));
            }
            b.add_trajectory(id, xyt.data(), cnt);
        }
    }

    queries.clear();
    queries.reserve(n_queries);
    const int qscales[] = {0, 100, 2000, 20000};
    for (uint32_t i = 0; i < n_queries; ++i) {
        int qs = qscales[rng() % 4];
        int32_t x, y;
        if (mode == 1 && (rng() % 10 != 0)) {
            int c = rng() % 10;
            x = std::clamp(cx_c[c] + rint(-20000, 20000), -1000000, 1000000 - qs);
            y = std::clamp(cy_c[c] + rint(-20000, 20000), -1000000, 1000000 - qs);
        } else {
            x = rint(-1000000, 1000000 - qs);
            y = rint(-1000000, 1000000 - qs);
        }
        int32_t z0, z1, t0, t1;
        if (mode == 2) {
            // Selective Z and T windows (often z != 0 or narrow time slice)
            z0 = (i % 3 == 0) ? 0 : rint(1000, 400000);
            z1 = (i % 3 == 0) ? 0 : z0 + rint(100, 5000);
            t0 = rint(-900000, 800000);
            t1 = t0 + rint(100, 5000);
            qs = rint(50000, 200000);
            x = rint(-1000000, 1000000 - qs);
            y = rint(-1000000, 1000000 - qs);
        } else {
            z0 = (i % 3 == 0) ? 0 : rint(-50000, 50000);
            z1 = (i % 3 == 0) ? 0 : z0 + rint(0, 50000);
            t0 = rint(-900000, 800000);
            t1 = t0 + rint(0, 50000);
        }
        queries.push_back({x, y, z0, t0, x + qs, y + qs, z1, t1});
    }
}

template <typename Fn>
static BenchResult time_queries(const std::vector<Query>& queries, Fn&& fn,
                                double build_ms, size_t mem_bytes, int warmup = 200) {
    std::vector<uint32_t> hits;
    for (int i = 0; i < std::min<int>(warmup, static_cast<int>(queries.size())); ++i) {
        fn(queries[i], hits);
    }
    std::vector<double> times;
    times.reserve(queries.size());
    uint64_t csum = 0;
    double sum = 0.0;
    for (const auto& q : queries) {
        auto t0 = std::chrono::steady_clock::now();
        fn(q, hits);
        auto t1 = std::chrono::steady_clock::now();
        double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
        times.push_back(us);
        sum += us;
        csum = csum * 1315423911ULL + hits.size();
        for (uint32_t id : hits) csum ^= id * 2654435761ULL;
    }
    std::sort(times.begin(), times.end());
    BenchResult r;
    r.build_ms = build_ms;
    r.p50_us = times[times.size() / 2];
    r.p99_us = times[(times.size() * 99) / 100];
    r.mean_us = sum / static_cast<double>(times.size());
    r.mem_bytes = mem_bytes;
    r.checksum = csum;
    return r;
}

static void run_suite(const char* name, uint32_t n_obj, uint32_t n_q, int mode, uint32_t seed) {
    Builder b;
    std::vector<Query> queries;
    generate_workload(b, queries, n_obj, n_q, mode, seed);

    // 1. Linear baseline
    auto t0 = std::chrono::steady_clock::now();
    LinearIndex lin;
    lin.build_from(b);
    auto t1 = std::chrono::steady_clock::now();
    double lin_build = std::chrono::duration<double, std::milli>(t1 - t0).count();

    // 2. Prefix-Cover (1..4 cells)
    t0 = std::chrono::steady_clock::now();
    PrefixIndex pcov;
    pcov.build_from(b, true);
    t1 = std::chrono::steady_clock::now();
    double cov_build = std::chrono::duration<double, std::milli>(t1 - t0).count();

    // 3. Prefix-LCA (single cell)
    t0 = std::chrono::steady_clock::now();
    PrefixIndex plca;
    plca.build_from(b, false);
    t1 = std::chrono::steady_clock::now();
    double lca_build = std::chrono::duration<double, std::milli>(t1 - t0).count();

    // 4. Packed 4D BVH8 (SIMD or scalar depending on compile flag)
    t0 = std::chrono::steady_clock::now();
    b.build();
    t1 = std::chrono::steady_clock::now();
    double bvh_build = std::chrono::duration<double, std::milli>(t1 - t0).count();

    std::string idx_path = "scratch_bench_" + std::to_string(::getpid()) + ".idx";
    b.save(idx_path.c_str());
    MappedIndex mapped;
    mapped.open(idx_path.c_str());
    size_t idx_bytes = mapped.file_size();
    ::unlink(idx_path.c_str());

    QueryScratch sc;
    auto r_bvh = time_queries(queries, [&](const Query& q, std::vector<uint32_t>& out) {
        mapped.view().query(q, sc);
        out = sc.hits;
    }, bvh_build, idx_bytes);

    auto r_cov = time_queries(queries, [&](const Query& q, std::vector<uint32_t>& out) {
        pcov.query(q, out);
    }, cov_build, pcov.memory_bytes());

    auto r_lca = time_queries(queries, [&](const Query& q, std::vector<uint32_t>& out) {
        plca.query(q, out);
    }, lca_build, plca.memory_bytes());

    auto r_lin = time_queries(queries, [&](const Query& q, std::vector<uint32_t>& out) {
        lin.query(q, out);
    }, lin_build, lin.memory_bytes());

    // Compare result checksums across all four engines.
    if (r_bvh.checksum != r_cov.checksum || r_bvh.checksum != r_lca.checksum || r_bvh.checksum != r_lin.checksum) {
        std::fprintf(stderr, "CHECKSUM MISMATCH on %s!\n", name);
        std::exit(1);
    }

    const char* bvh_tag = REGION_NEON_USE_SIMD ? "packed-bvh8-neon" : "packed-bvh8-scalar";
    std::printf("\n=== %s (N=%u objs, %zu prims, Q=%u, mode=%d) ===\n",
                name, n_obj, b.prims.size(), n_q, mode);
    std::printf("%-20s %9s %9s %9s %9s %10s\n",
                "Engine", "build_ms", "p50_us", "p99_us", "mean_us", "size_KB");
    auto row = [](const char* lbl, const BenchResult& r) {
        std::printf("%-20s %9.2f %9.2f %9.2f %9.2f %10.1f\n",
                    lbl, r.build_ms, r.p50_us, r.p99_us, r.mean_us,
                    static_cast<double>(r.mem_bytes) / 1024.0);
    };
    row(bvh_tag, r_bvh);
    row("prefix-cover-4", r_cov);
    row("prefix-lca-1", r_lca);
    row("linear-scan", r_lin);
    std::printf("Speedup vs linear:       p50=%.1fx  mean=%.1fx\n",
                r_lin.p50_us / r_bvh.p50_us, r_lin.mean_us / r_bvh.mean_us);
    std::printf("Speedup vs prefix-cover: p50=%.2fx  p99=%.2fx  mean=%.2fx\n",
                r_cov.p50_us / r_bvh.p50_us, r_cov.p99_us / r_bvh.p99_us, r_cov.mean_us / r_bvh.mean_us);
    std::printf("Speedup vs prefix-lca:   p50=%.2fx  p99=%.2fx  mean=%.2fx\n",
                r_lca.p50_us / r_bvh.p50_us, r_lca.p99_us / r_bvh.p99_us, r_lca.mean_us / r_bvh.mean_us);
}

int main() {
    run_suite("mixed_10k", 10000, 2000, 0, 42);
    run_suite("mixed_100k", 100000, 2000, 0, 42);
    run_suite("urban_100k", 100000, 2000, 1, 1337);
    run_suite("spacetime_3d_100k", 100000, 2000, 2, 99);
    return 0;
}
