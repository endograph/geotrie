#pragma once

#include "engine.hpp"
#include "geom.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace region_neon {

static constexpr int32_t COORD_OFFSET = 1000000;
static constexpr int PREFIX_MAX_D = 21;  // 2^21 = 2,097,152 > 2,000,001

inline uint64_t split_by_1(uint32_t a) noexcept {
    uint64_t x = a & 0x1FFFFFu;
    x = (x | (x << 16)) & 0x0000FFFF0000FFFFULL;
    x = (x | (x << 8))  & 0x00FF00FF00FF00FFULL;
    x = (x | (x << 4))  & 0x0F0F0F0F0F0F0F0FULL;
    x = (x | (x << 2))  & 0x3333333333333333ULL;
    x = (x | (x << 1))  & 0x5555555555555555ULL;
    return x;
}

inline uint64_t morton2d(uint32_t x, uint32_t y) noexcept {
    return split_by_1(x) | (split_by_1(y) << 1);
}

// Flat linear-scan baseline (exact 4D AABB + exact refinement).
struct LinearIndex {
    std::vector<Prim> prims;
    std::vector<int32_t> geom_pool;
    bool has_chunked = false;

    void build_from(const Builder& b) {
        prims = b.prims;
        geom_pool = b.geom_pool;
        has_chunked = b.has_chunked;
    }

    size_t memory_bytes() const noexcept {
        return prims.size() * sizeof(Prim) + geom_pool.size() * sizeof(int32_t);
    }

    void query(const Query& q, std::vector<uint32_t>& hits) const {
        hits.clear();
        for (const Prim& p : prims) {
            if (p.box.lo[0] > q.xhi || p.box.hi[0] < q.xlo ||
                p.box.lo[1] > q.yhi || p.box.hi[1] < q.ylo ||
                p.box.lo[2] > q.zhi || p.box.hi[2] < q.zlo ||
                p.box.lo[3] > q.thi || p.box.hi[3] < q.tlo) {
                continue;
            }
            if (p.geom == 0) {
                hits.push_back(p.id);
                continue;
            }
            uint32_t kind = geom_kind(p.geom);
            uint32_t cnt = geom_count(p.geom);
            const int32_t* ptr = geom_pool.data() + geom_offset(p.geom);
            bool hit = false;
            if (kind == KIND_L) {
                hit = polyline_intersects_rect(ptr, cnt, q.xlo, q.ylo, q.xhi, q.yhi);
            } else if (kind == KIND_G) {
                hit = polygon_intersects_rect(ptr, cnt, q.xlo, q.ylo, q.xhi, q.yhi);
            } else {
                hit = trajectory_intersects_window(ptr, cnt, q.xlo, q.ylo, q.tlo,
                                                   q.xhi, q.yhi, q.thi);
            }
            if (hit) hits.push_back(p.id);
        }
        if (hits.size() > 1) {
            std::sort(hits.begin(), hits.end());
            if (has_chunked) {
                hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
            }
        }
    }
};

// Hierarchical 2D Morton prefix index (supports both 1-to-4-cell cover and single-LCA modes).
// Postings are partitioned by quadtree depth d in [0..21] and sorted by Morton cell code.
struct PrefixIndex {
    struct Posting {
        uint64_t code;
        uint32_t prim_idx;
        bool operator<(const Posting& o) const noexcept { return code < o.code; }
    };

    std::vector<Prim> prims;
    std::vector<int32_t> geom_pool;
    std::vector<Posting> levels[PREFIX_MAX_D + 1];
    bool use_cover = true;  // true = 1..4 cell cover; false = single LCA prefix
    size_t total_postings = 0;

    static int depth_for_span(uint32_t span) noexcept {
        if (span == 0) return PREFIX_MAX_D;
        // Find finest depth d such that (1u << (PREFIX_MAX_D - d)) >= span.
        int shift = 32 - __builtin_clz(span);
        if ((1u << (shift - 1)) == span) --shift;
        int d = PREFIX_MAX_D - shift;
        return d < 0 ? 0 : d;
    }

    static int lca_depth(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) noexcept {
        uint32_t diff = (x0 ^ x1) | (y0 ^ y1);
        if (diff == 0) return PREFIX_MAX_D;
        int shift = 32 - __builtin_clz(diff);
        int d = PREFIX_MAX_D - shift;
        return d < 0 ? 0 : d;
    }

    void build_from(const Builder& b, bool cover_mode) {
        use_cover = cover_mode;
        prims = b.prims;
        geom_pool = b.geom_pool;
        for (int d = 0; d <= PREFIX_MAX_D; ++d) levels[d].clear();
        total_postings = 0;

        for (uint32_t idx = 0; idx < prims.size(); ++idx) {
            const BBox4& box = prims[idx].box;
            uint32_t ux0 = static_cast<uint32_t>(box.lo[0] + COORD_OFFSET);
            uint32_t ux1 = static_cast<uint32_t>(box.hi[0] + COORD_OFFSET);
            uint32_t uy0 = static_cast<uint32_t>(box.lo[1] + COORD_OFFSET);
            uint32_t uy1 = static_cast<uint32_t>(box.hi[1] + COORD_OFFSET);

            if (!use_cover) {
                int d = lca_depth(ux0, uy0, ux1, uy1);
                int sh = PREFIX_MAX_D - d;
                uint64_t code = morton2d(ux0 >> sh, uy0 >> sh);
                levels[d].push_back({code, idx});
                ++total_postings;
            } else {
                uint32_t span = std::max(ux1 - ux0, uy1 - uy0);
                int d = depth_for_span(span);
                int sh = PREFIX_MAX_D - d;
                uint32_t cx0 = ux0 >> sh, cx1 = ux1 >> sh;
                uint32_t cy0 = uy0 >> sh, cy1 = uy1 >> sh;
                for (uint32_t cx = cx0; cx <= cx1; ++cx) {
                    for (uint32_t cy = cy0; cy <= cy1; ++cy) {
                        levels[d].push_back({morton2d(cx, cy), idx});
                        ++total_postings;
                    }
                }
            }
        }

        for (int d = 0; d <= PREFIX_MAX_D; ++d) {
            std::sort(levels[d].begin(), levels[d].end());
        }
    }

    size_t memory_bytes() const noexcept {
        size_t bytes = prims.size() * sizeof(Prim) + geom_pool.size() * sizeof(int32_t);
        for (int d = 0; d <= PREFIX_MAX_D; ++d) {
            bytes += levels[d].size() * sizeof(Posting);
        }
        return bytes;
    }

    void query(const Query& q, std::vector<uint32_t>& hits) const {
        hits.clear();
        uint32_t qx0 = static_cast<uint32_t>(q.xlo + COORD_OFFSET);
        uint32_t qx1 = static_cast<uint32_t>(q.xhi + COORD_OFFSET);
        uint32_t qy0 = static_cast<uint32_t>(q.ylo + COORD_OFFSET);
        uint32_t qy1 = static_cast<uint32_t>(q.yhi + COORD_OFFSET);

        uint32_t qspan = std::max(qx1 - qx0, qy1 - qy0);
        int dq = depth_for_span(qspan);

        auto test_prim = [&](uint32_t idx) {
            const Prim& p = prims[idx];
            if (p.box.lo[0] > q.xhi || p.box.hi[0] < q.xlo ||
                p.box.lo[1] > q.yhi || p.box.hi[1] < q.ylo ||
                p.box.lo[2] > q.zhi || p.box.hi[2] < q.zlo ||
                p.box.lo[3] > q.thi || p.box.hi[3] < q.tlo) {
                return;
            }
            if (p.geom == 0) {
                hits.push_back(p.id);
                return;
            }
            uint32_t kind = geom_kind(p.geom);
            uint32_t cnt = geom_count(p.geom);
            const int32_t* ptr = geom_pool.data() + geom_offset(p.geom);
            bool hit = false;
            if (kind == KIND_L) {
                hit = polyline_intersects_rect(ptr, cnt, q.xlo, q.ylo, q.xhi, q.yhi);
            } else if (kind == KIND_G) {
                hit = polygon_intersects_rect(ptr, cnt, q.xlo, q.ylo, q.xhi, q.yhi);
            } else {
                hit = trajectory_intersects_window(ptr, cnt, q.xlo, q.ylo, q.tlo,
                                                   q.xhi, q.yhi, q.thi);
            }
            if (hit) hits.push_back(p.id);
        };

        // For coarse levels d <= dq: query overlaps at most 4 cells at depth d.
        for (int d = 0; d <= dq; ++d) {
            const auto& lv = levels[d];
            if (lv.empty()) continue;
            int sh = PREFIX_MAX_D - d;
            uint32_t cx0 = qx0 >> sh, cx1 = qx1 >> sh;
            uint32_t cy0 = qy0 >> sh, cy1 = qy1 >> sh;
            for (uint32_t cx = cx0; cx <= cx1; ++cx) {
                for (uint32_t cy = cy0; cy <= cy1; ++cy) {
                    uint64_t code = morton2d(cx, cy);
                    auto it = std::lower_bound(lv.begin(), lv.end(), Posting{code, 0});
                    while (it != lv.end() && it->code == code) {
                        test_prim(it->prim_idx);
                        ++it;
                    }
                }
            }
        }

        // For fine levels d > dq: each of the <= 4 cells covering Q at depth dq
        // corresponds to a single contiguous Morton code range at depth d.
        int sh_q = PREFIX_MAX_D - dq;
        uint32_t qcx0 = qx0 >> sh_q, qcx1 = qx1 >> sh_q;
        uint32_t qcy0 = qy0 >> sh_q, qcy1 = qy1 >> sh_q;
        uint64_t base_codes[4];
        int nbase = 0;
        for (uint32_t cx = qcx0; cx <= qcx1; ++cx) {
            for (uint32_t cy = qcy0; cy <= qcy1; ++cy) {
                base_codes[nbase++] = morton2d(cx, cy);
            }
        }
        std::sort(base_codes, base_codes + nbase);

        for (int d = dq + 1; d <= PREFIX_MAX_D; ++d) {
            const auto& lv = levels[d];
            if (lv.empty()) continue;
            int diff_bits = 2 * (d - dq);
            for (int b = 0; b < nbase; ++b) {
                uint64_t lo_code = base_codes[b] << diff_bits;
                uint64_t hi_code = ((base_codes[b] + 1ULL) << diff_bits) - 1ULL;
                auto it = std::lower_bound(lv.begin(), lv.end(), Posting{lo_code, 0});
                while (it != lv.end() && it->code <= hi_code) {
                    test_prim(it->prim_idx);
                    ++it;
                }
            }
        }

        if (hits.size() > 1) {
            std::sort(hits.begin(), hits.end());
            hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
        }
    }
};

}  // namespace region_neon
