#include "engine.hpp"
#include "prefix_index.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <unistd.h>
#include <vector>

using namespace region_neon;

static void check_eq(const std::vector<uint32_t>& got,
                     const std::vector<uint32_t>& want,
                     const char* label,
                     const Query& q) {
    if (got != want) {
        std::fprintf(stderr, "FAIL [%s] Q=(%d %d %d %d .. %d %d %d %d)\n",
                     label, q.xlo, q.ylo, q.zlo, q.tlo, q.xhi, q.yhi, q.zhi, q.thi);
        std::fprintf(stderr, "  want (%zu):", want.size());
        for (size_t i = 0; i < std::min<size_t>(want.size(), 12); ++i) std::fprintf(stderr, " %u", want[i]);
        std::fprintf(stderr, "\n  got  (%zu):", got.size());
        for (size_t i = 0; i < std::min<size_t>(got.size(), 12); ++i) std::fprintf(stderr, " %u", got[i]);
        std::fprintf(stderr, "\n");
        std::exit(1);
    }
}

static void test_adversarial_predicates() {
    Builder b;
    // ID 1: Point at origin
    b.add_point(1, 0, 0);
    // ID 2: Extreme point at (-1000000, 1000000) with UINT32_MAX ID
    b.add_point(UINT32_MAX, -1000000, 1000000);
    // ID 3: Diagonal polyline (-100, 100) -> (100, -100)
    int32_t l3[] = {-100, 100, 100, -100};
    b.add_polyline(3, l3, 2);
    // ID 4: Concave U-shaped polygon (CCW)
    int32_t g4[] = {0, 0, 100, 0, 100, 100, 80, 100, 80, 20, 20, 20, 20, 100, 0, 100};
    b.add_polygon(4, g4, 8);
    // ID 5: Same U-shaped polygon reversed (CW winding), shifted by +200 in x
    int32_t g5[] = {200, 100, 220, 100, 220, 20, 280, 20, 280, 100, 300, 100, 300, 0, 200, 0};
    b.add_polygon(5, g5, 8);
    // ID 6: Thin horizontal polygon bar [-50, 50] x [10, 12]
    int32_t g6[] = {-50, 10, 50, 10, 50, 12, -50, 12};
    b.add_polygon(6, g6, 4);
    // ID 7: 3D Box strictly above z=0: [-10, 10] x [-10, 10] x [1, 5]
    b.add_box(7, -10, -10, 1, 10, 10, 5);
    // ID 8: Trajectory (0,0,0) -> (10,20,3) -> (20,0,10)
    int32_t t8[] = {0, 0, 0, 10, 20, 3, 20, 0, 10};
    b.add_trajectory(8, t8, 3);
    // ID 9: Trajectory with large coordinates (tests int64_t overflow safety)
    int32_t t9[] = {-1000000, -1000000, -1000000, 1000000, 1000000, 1000000};
    b.add_trajectory(9, t9, 2);

    // ID 10: Long chunked polyline (100 vertices)
    std::vector<int32_t> l10;
    for (int i = 0; i < 100; ++i) {
        l10.push_back(500 + i * 10);
        l10.push_back(500 + ((i & 1) ? 20 : 0));
    }
    b.add_polyline(10, l10.data(), 100);

    // ID 11: Long chunked trajectory (120 samples)
    std::vector<int32_t> t11;
    for (int i = 0; i < 120; ++i) {
        t11.push_back(-500 - i * 10);
        t11.push_back(-500 + ((i & 1) ? 15 : -15));
        t11.push_back(-1000 + i * 20);
    }
    b.add_trajectory(11, t11.data(), 120);

    b.build();
    std::string tmp_path = "scratch_test_adv_" + std::to_string(::getpid()) + ".idx";
    assert(b.save(tmp_path.c_str()));
    MappedIndex mapped;
    assert(mapped.open(tmp_path.c_str()));
    ::unlink(tmp_path.c_str());

    LinearIndex lin;
    lin.build_from(b);
    PrefixIndex pcov, plca;
    pcov.build_from(b, true);
    plca.build_from(b, false);

    QueryScratch sc;
    std::vector<uint32_t> h_lin, h_cov, h_lca;

    struct Case { Query q; std::vector<uint32_t> want; const char* name; };
    std::vector<Case> cases = {
        // Concave pocket of U-shape (CCW and CW): AABB hits, exact must MISS!
        {{30, 30, 0, 500, 70, 90, 0, 500}, {}, "concave_pocket_ccw"},
        {{230, 30, 0, 500, 270, 90, 0, 500}, {}, "concave_pocket_cw"},
        // Strictly inside U-shape bottom bar (no edges intersect query!)
        {{40, 5, 0, 500, 60, 15, 0, 500}, {4, 6}, "inside_u_bottom_ccw"},
        {{240, 5, 0, 500, 260, 15, 0, 500}, {5}, "inside_u_bottom_cw"},
        // Point on horizontal edge / concave inner corner
        {{20, 20, 0, 500, 20, 20, 0, 500}, {4}, "concave_inner_corner"},
        {{280, 20, 0, 500, 280, 20, 0, 500}, {5}, "concave_inner_corner_cw"},
        // Thin vertical query crossing horizontal bar g6 with no vertices inside either!
        {{5, 0, 0, 500, 6, 25, 0, 500}, {4, 6}, "cross_no_vertices"},
        // Diagonal polyline crossing without endpoints inside
        {{-1, -1, 0, 500, 1, 1, 0, 500}, {1, 3, 4}, "diag_cross_origin"},
        // z > 0 excludes all P/L/G/T, hits only V (ID 7)
        {{-5, -5, 1, 0, 5, 5, 2, 0}, {7}, "z_above_zero"},
        // z = 0 touches P/L/G/T, misses V (z in [1,5])
        {{0, 0, 0, 0, 0, 0, 0, 0}, {1, 3, 4, 8, 9}, "origin_t0"},
        // Fractional trajectory position at t=1: (10/3, 20/3) = (3.333, 6.666)
        {{3, 6, 0, 1, 3, 6, 0, 1}, {4}, "traj_frac_miss"},
        {{3, 6, 0, 1, 4, 7, 0, 1}, {4, 8}, "traj_frac_hit"},
        // Trajectory no extrapolation (t = -1 and t = 11)
        {{0, 0, 0, -1, 0, 0, 0, -1}, {1, 3, 4}, "traj_no_extrap_before"},
        {{20, 0, 0, 11, 20, 0, 0, 11}, {4}, "traj_no_extrap_after"},
        // Trajectory t9 at t = 0 is at (0, 0), NOT at (100, -100)
        {{100, -100, 0, -10, 100, -100, 0, 10}, {3}, "traj_spacetime_mismatch"},
        // Extreme corner point UINT32_MAX
        {{-1000000, 1000000, 0, 0, -1000000, 1000000, 0, 0}, {UINT32_MAX}, "extreme_u32max"},
        // Chunked polyline covered by large query -> must deduplicate ID 10!
        {{500, 500, 0, 0, 1500, 520, 0, 0}, {10}, "chunked_polyline_dedup"},
        // Chunked trajectory covered by large spacetime query -> must deduplicate ID 11!
        // (ID 9 is x=y=t, which also passes through (-550,-550,-550).)
        {{-2000, -600, 0, -1000, -500, -400, 0, 2000}, {9, 11}, "chunked_traj_dedup"},
    };

    for (const auto& c : cases) {
        mapped.view().query(c.q, sc);
        check_eq(sc.hits, c.want, c.name, c.q);
        lin.query(c.q, h_lin);
        check_eq(h_lin, c.want, "linear", c.q);
        pcov.query(c.q, h_cov);
        check_eq(h_cov, c.want, "prefix_cover", c.q);
        plca.query(c.q, h_lca);
        check_eq(h_lca, c.want, "prefix_lca", c.q);
    }
    std::printf("PASS test_adversarial_predicates (%zu cases)\n", cases.size());
}

static void test_empty_and_single() {
    // 0 objects
    {
        Builder b;
        b.build();
        std::string p = "scratch_empty_" + std::to_string(::getpid()) + ".idx";
        assert(b.save(p.c_str()));
        MappedIndex m;
        assert(m.open(p.c_str()));
        ::unlink(p.c_str());
        QueryScratch sc;
        Query q{-1000000, -1000000, -1000000, -1000000, 1000000, 1000000, 1000000, 1000000};
        m.view().query(q, sc);
        assert(sc.hits.empty());
    }
    // 1 object of each kind
    for (int k = 0; k < 5; ++k) {
        Builder b;
        if (k == 0) b.add_point(42, 10, 20);
        if (k == 1) { int32_t v[] = {0, 0, 10, 20}; b.add_polyline(42, v, 2); }
        if (k == 2) { int32_t v[] = {0, 0, 20, 0, 10, 20}; b.add_polygon(42, v, 3); }
        if (k == 3) b.add_box(42, 0, 0, -5, 20, 20, 5);
        if (k == 4) { int32_t v[] = {0, 0, 0, 20, 20, 10}; b.add_trajectory(42, v, 2); }
        b.build();
        std::string p = "scratch_single_" + std::to_string(::getpid()) + ".idx";
        assert(b.save(p.c_str()));
        MappedIndex m;
        assert(m.open(p.c_str()));
        ::unlink(p.c_str());
        QueryScratch sc;
        Query hit_q{10, 10, 0, 5, 10, 20, 0, 5};
        m.view().query(hit_q, sc);
        check_eq(sc.hits, {42}, "single_hit", hit_q);
        Query miss_q{100, 100, 0, 5, 200, 200, 0, 5};
        m.view().query(miss_q, sc);
        check_eq(sc.hits, {}, "single_miss", miss_q);
    }
    std::printf("PASS test_empty_and_single\n");
}

static void test_randomized_mixed_scales() {
    std::mt19937 rng(20261231);
    Builder b;
    const int scales[] = {2, 20, 200, 2000, 20000, 200000};
    auto rand_coord = [&](int lim) {
        return std::uniform_int_distribution<int32_t>(-lim, lim)(rng);
    };

    for (uint32_t id = 1; id <= 4000; ++id) {
        int kind = id % 5;
        int s = scales[rng() % 6];
        int32_t x = rand_coord(1000000 - s);
        int32_t y = rand_coord(1000000 - s);
        if (kind == 0) {
            b.add_point(id, x, y);
        } else if (kind == 1) {
            uint32_t cnt = (id % 50 == 0) ? 40 : (2 + rng() % 5);
            std::vector<int32_t> xy(2 * cnt);
            int32_t cx = x, cy = y;
            for (uint32_t i = 0; i < cnt; ++i) {
                xy[2 * i] = cx;
                xy[2 * i + 1] = cy;
                cx = std::clamp(cx + rand_coord(s / 2 + 1), -1000000, 1000000);
                cy = std::clamp(cy + rand_coord(s / 2 + 1), -1000000, 1000000);
            }
            b.add_polyline(id, xy.data(), cnt);
        } else if (kind == 2) {
            // Simple concave L-shape polygon (random winding)
            int32_t w = std::max(4, s);
            int32_t h = std::max(4, s);
            int32_t xy[] = {
                x, y,
                x + w, y,
                x + w, y + h / 3,
                x + w / 3, y + h / 3,
                x + w / 3, y + h,
                x, y + h
            };
            if (rng() & 1) {
                for (int i = 0; i < 3; ++i) {
                    std::swap(xy[2 * i], xy[2 * (5 - i)]);
                    std::swap(xy[2 * i + 1], xy[2 * (5 - i) + 1]);
                }
            }
            b.add_polygon(id, xy, 6);
        } else if (kind == 3) {
            int32_t z = rand_coord(500000);
            int32_t sz = scales[rng() % 5];
            b.add_box(id, x, y, std::max(-1000000, z - sz),
                      std::min(1000000, x + s), std::min(1000000, y + s),
                      std::min(1000000, z + sz));
        } else {
            uint32_t cnt = (id % 50 == 0) ? 40 : (2 + rng() % 6);
            std::vector<int32_t> xyt(3 * cnt);
            int32_t cx = x, cy = y;
            int32_t t = rand_coord(800000);
            for (uint32_t i = 0; i < cnt; ++i) {
                xyt[3 * i] = cx;
                xyt[3 * i + 1] = cy;
                xyt[3 * i + 2] = t;
                cx = std::clamp(cx + rand_coord(s / 2 + 1), -1000000, 1000000);
                cy = std::clamp(cy + rand_coord(s / 2 + 1), -1000000, 1000000);
                t = std::min(1000000, t + 1 + static_cast<int32_t>(rng() % 2000));
                if (i + 1 < cnt && t >= 1000000 - static_cast<int32_t>(cnt)) {
                    cnt = i + 1;
                    break;
                }
            }
            b.add_trajectory(id, xyt.data(), cnt);
        }
    }

    b.build();
    std::string p = "scratch_rand_" + std::to_string(::getpid()) + ".idx";
    assert(b.save(p.c_str()));
    MappedIndex mapped;
    assert(mapped.open(p.c_str()));
    ::unlink(p.c_str());

    LinearIndex lin;
    lin.build_from(b);
    PrefixIndex pcov, plca;
    pcov.build_from(b, true);
    plca.build_from(b, false);

    QueryScratch sc;
    std::vector<uint32_t> h_lin, h_cov, h_lca;
    const int qscales[] = {0, 10, 500, 5000, 50000, 300000};
    size_t total_hits = 0;

    for (int qi = 0; qi < 500; ++qi) {
        int qs = qscales[rng() % 6];
        int32_t x = rand_coord(1000000 - qs);
        int32_t y = rand_coord(1000000 - qs);
        int32_t z0 = (qi % 4 == 0) ? 0 : rand_coord(500000);
        int32_t z1 = (qi % 4 == 0) ? 0 : std::min(1000000, z0 + qscales[rng() % 5]);
        int32_t t0 = rand_coord(900000);
        int32_t t1 = std::min(1000000, t0 + qscales[rng() % 5]);
        Query q{x, y, z0, t0, x + qs, y + qs, z1, t1};

        lin.query(q, h_lin);
        mapped.view().query(q, sc);
        pcov.query(q, h_cov);
        plca.query(q, h_lca);

        check_eq(sc.hits, h_lin, "bvh8_vs_linear", q);
        check_eq(h_cov, h_lin, "prefix_cover_vs_linear", q);
        check_eq(h_lca, h_lin, "prefix_lca_vs_linear", q);
        total_hits += h_lin.size();
    }
    std::printf("PASS test_randomized_mixed_scales (4000 objects, 500 queries, %zu total hits)\n",
                total_hits);
}

int main() {
    test_adversarial_predicates();
    test_empty_and_single();
    test_randomized_mixed_scales();
    std::printf("ALL TESTS PASSED\n");
    return 0;
}
