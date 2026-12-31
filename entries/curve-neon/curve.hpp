#pragma once

#include "codec.hpp"
#include "geo.hpp"
#include "index_format.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <queue>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace geotrie {

struct RawPoint {
    uint64_t id;
    double lat;
    double lon;
    float ux, uy, uz;
    uint32_t token_id;
};

namespace curve_detail {

constexpr uint32_t GLOBAL_LEAF_MAX = 64;
constexpr uint32_t TOKEN_LEAF_SIZE = 32;
constexpr int SAH_BINS = 16;

struct Bin {
    AABB3f box = AABB3f::empty();
    uint32_t count = 0;
};

struct BinaryNode {
    AABB3f box;
    uint32_t start;
    uint32_t end;
    int32_t left;
    int32_t right;
};

inline float coord_of(const RawPoint& p, int axis) noexcept {
    return axis == 0 ? p.ux : (axis == 1 ? p.uy : p.uz);
}

inline float box_min(const AABB3f& b, int axis) noexcept {
    return axis == 0 ? b.min_x : (axis == 1 ? b.min_y : b.min_z);
}

inline float box_max(const AABB3f& b, int axis) noexcept {
    return axis == 0 ? b.max_x : (axis == 1 ? b.max_y : b.max_z);
}

inline float dist2_3f(const Vec3f& a, const Vec3f& b) noexcept {
    float dx = a.x - b.x;
    float dy = a.y - b.y;
    float dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

inline Vec3f centroid_of(const std::vector<RawPoint>& pts, uint32_t lo, uint32_t hi) noexcept {
    double sx = 0.0, sy = 0.0, sz = 0.0;
    for (uint32_t i = lo; i < hi; ++i) {
        sx += pts[i].ux;
        sy += pts[i].uy;
        sz += pts[i].uz;
    }
    double inv = 1.0 / static_cast<double>(hi - lo);
    return {static_cast<float>(sx * inv), static_cast<float>(sy * inv), static_cast<float>(sz * inv)};
}

// Recursive 2D/3D Hilbert-chained ordering inside a leaf (down to n <= 2)
// so consecutive points along the curve have minimal jump distance.
inline void order_leaf_hilbert(std::vector<RawPoint>& pts,
                               uint32_t lo,
                               uint32_t hi,
                               Vec3f entry_pt,
                               Vec3f exit_pt) {
    uint32_t n = hi - lo;
    if (n <= 1) return;
    if (n == 2) {
        float c01 = dist2_3f(entry_pt, {pts[lo].ux, pts[lo].uy, pts[lo].uz}) +
                    dist2_3f({pts[lo + 1].ux, pts[lo + 1].uy, pts[lo + 1].uz}, exit_pt);
        float c10 = dist2_3f(entry_pt, {pts[lo + 1].ux, pts[lo + 1].uy, pts[lo + 1].uz}) +
                    dist2_3f({pts[lo].ux, pts[lo].uy, pts[lo].uz}, exit_pt);
        if (c10 < c01) std::swap(pts[lo], pts[lo + 1]);
        return;
    }

    AABB3f box = AABB3f::empty();
    for (uint32_t i = lo; i < hi; ++i) box.expand(pts[i].ux, pts[i].uy, pts[i].uz);
    float ex = box.max_x - box.min_x;
    float ey = box.max_y - box.min_y;
    float ez = box.max_z - box.min_z;
    if (std::max({ex, ey, ez}) <= 1e-9f) return;

    int axis = (ey > ex && ey >= ez) ? 1 : ((ez > ex && ez > ey) ? 2 : 0);
    uint32_t mid = lo + n / 2;
    std::nth_element(pts.begin() + lo, pts.begin() + mid, pts.begin() + hi,
                     [axis](const RawPoint& a, const RawPoint& b) {
                         return coord_of(a, axis) < coord_of(b, axis);
                     });

    Vec3f cL = centroid_of(pts, lo, mid);
    Vec3f cR = centroid_of(pts, mid, hi);
    if (dist2_3f(entry_pt, cR) + dist2_3f(cL, exit_pt) <
        dist2_3f(entry_pt, cL) + dist2_3f(cR, exit_pt)) {
        std::rotate(pts.begin() + lo, pts.begin() + mid, pts.begin() + hi);
        mid = lo + (hi - mid);
        std::swap(cL, cR);
    }
    Vec3f seam = {0.5f * (cL.x + cR.x), 0.5f * (cL.y + cR.y), 0.5f * (cL.z + cR.z)};
    order_leaf_hilbert(pts, lo, mid, entry_pt, seam);
    order_leaf_hilbert(pts, mid, hi, seam, exit_pt);
}

// Recursive SAH + Hilbert entry-exit chained adaptive spherical curve synthesis.
inline int32_t build_sah_hilbert_rec(std::vector<RawPoint>& pts,
                                     std::vector<BinaryNode>& tree,
                                     uint32_t lo,
                                     uint32_t hi,
                                     Vec3f entry_pt,
                                     Vec3f exit_pt,
                                     int depth) {
    AABB3f box = AABB3f::empty();
    for (uint32_t i = lo; i < hi; ++i) {
        box.expand(pts[i].ux, pts[i].uy, pts[i].uz);
    }

    uint32_t n = hi - lo;
    if (n <= GLOBAL_LEAF_MAX || depth >= 48) {
        order_leaf_hilbert(pts, lo, hi, entry_pt, exit_pt);
        int32_t idx = static_cast<int32_t>(tree.size());
        tree.push_back({box, lo, hi, -1, -1});
        return idx;
    }

    // Evaluate SAH across all 3 axes using SAH_BINS buckets.
    int best_axis = -1;
    int best_split = -1;
    float best_cost = std::numeric_limits<float>::infinity();
    float best_min_c = 0.0f;
    float best_scale = 0.0f;

    for (int axis = 0; axis < 3; ++axis) {
        float cmin = box_min(box, axis);
        float cmax = box_max(box, axis);
        float extent = cmax - cmin;
        if (extent <= 1e-7f) continue;

        std::array<Bin, SAH_BINS> bins;
        float scale = static_cast<float>(SAH_BINS) / extent;
        for (uint32_t i = lo; i < hi; ++i) {
            int b = static_cast<int>((coord_of(pts[i], axis) - cmin) * scale);
            if (b < 0) b = 0;
            if (b >= SAH_BINS) b = SAH_BINS - 1;
            bins[b].count++;
            bins[b].box.expand(pts[i].ux, pts[i].uy, pts[i].uz);
        }

        std::array<AABB3f, SAH_BINS> left_box;
        std::array<uint32_t, SAH_BINS> left_cnt;
        AABB3f acc = AABB3f::empty();
        uint32_t cnt = 0;
        for (int b = 0; b < SAH_BINS - 1; ++b) {
            if (bins[b].count > 0) {
                acc.expand(bins[b].box);
                cnt += bins[b].count;
            }
            left_box[b] = acc;
            left_cnt[b] = cnt;
        }

        acc = AABB3f::empty();
        cnt = 0;
        for (int b = SAH_BINS - 1; b >= 1; --b) {
            if (bins[b].count > 0) {
                acc.expand(bins[b].box);
                cnt += bins[b].count;
            }
            uint32_t lc = left_cnt[b - 1];
            uint32_t rc = cnt;
            if (lc == 0 || rc == 0) continue;
            float cost = static_cast<float>(lc) * left_box[b - 1].surface_area() +
                         static_cast<float>(rc) * acc.surface_area();
            if (cost < best_cost) {
                best_cost = cost;
                best_axis = axis;
                best_split = b;
                best_min_c = cmin;
                best_scale = scale;
            }
        }
    }

    uint32_t mid = lo + n / 2;
    if (best_axis >= 0) {
        auto it = std::partition(pts.begin() + lo, pts.begin() + hi,
                                 [best_axis, best_split, best_min_c, best_scale](const RawPoint& p) {
                                     int b = static_cast<int>((coord_of(p, best_axis) - best_min_c) * best_scale);
                                     if (b < 0) b = 0;
                                     if (b >= SAH_BINS) b = SAH_BINS - 1;
                                     return b < best_split;
                                 });
        uint32_t part_mid = static_cast<uint32_t>(it - pts.begin());
        if (part_mid > lo && part_mid < hi) {
            mid = part_mid;
        }
    } else {
        // Zero-extent or degenerate cluster: split in half on widest axis or index.
        int axis = 0;
        float ex = box.max_x - box.min_x;
        float ey = box.max_y - box.min_y;
        float ez = box.max_z - box.min_z;
        if (ey > ex && ey >= ez) axis = 1;
        else if (ez > ex && ez > ey) axis = 2;
        if (std::max({ex, ey, ez}) > 0.0f) {
            std::nth_element(pts.begin() + lo, pts.begin() + mid, pts.begin() + hi,
                             [axis](const RawPoint& a, const RawPoint& b) {
                                 return coord_of(a, axis) < coord_of(b, axis);
                             });
        }
    }

    // Hilbert entry-exit chaining: order the two children so child 0 is near entry_pt
    // and child 1 is near exit_pt, then bridge them through their seam midpoint.
    Vec3f cL = centroid_of(pts, lo, mid);
    Vec3f cR = centroid_of(pts, mid, hi);
    float cost_LR = dist2_3f(entry_pt, cL) + dist2_3f(cR, exit_pt);
    float cost_RL = dist2_3f(entry_pt, cR) + dist2_3f(cL, exit_pt);
    if (cost_RL < cost_LR) {
        std::rotate(pts.begin() + lo, pts.begin() + mid, pts.begin() + hi);
        mid = lo + (hi - mid);
        std::swap(cL, cR);
    }

    Vec3f seam = {0.5f * (cL.x + cR.x), 0.5f * (cL.y + cR.y), 0.5f * (cL.z + cR.z)};

    int32_t my_idx = static_cast<int32_t>(tree.size());
    tree.push_back({box, lo, hi, -1, -1});

    int32_t left_idx = build_sah_hilbert_rec(pts, tree, lo, mid, entry_pt, seam, depth + 1);
    int32_t right_idx = build_sah_hilbert_rec(pts, tree, mid, hi, seam, exit_pt, depth + 1);
    tree[my_idx].left = left_idx;
    tree[my_idx].right = right_idx;
    return my_idx;
}

// Build SAH-Hilbert sub-tree directly over a token's posting slice postings[lo..hi).
inline int32_t build_token_sah_rec(const std::vector<RawPoint>& pts,
                                   std::vector<uint32_t>& postings,
                                   std::vector<BinaryNode>& tree,
                                   uint32_t lo,
                                   uint32_t hi,
                                   int depth) {
    AABB3f box = AABB3f::empty();
    for (uint32_t i = lo; i < hi; ++i) {
        const auto& p = pts[postings[i]];
        box.expand(p.ux, p.uy, p.uz);
    }

    uint32_t n = hi - lo;
    if (n <= TOKEN_LEAF_SIZE || depth >= 44) {
        // Keep posting indices in ascending global curve order inside each leaf for sequential cache access!
        std::sort(postings.begin() + lo, postings.begin() + hi);
        int32_t idx = static_cast<int32_t>(tree.size());
        tree.push_back({box, lo, hi, -1, -1});
        return idx;
    }

    int best_axis = -1;
    int best_split = -1;
    float best_cost = std::numeric_limits<float>::infinity();
    float best_min_c = 0.0f;
    float best_scale = 0.0f;

    for (int axis = 0; axis < 3; ++axis) {
        float cmin = box_min(box, axis);
        float cmax = box_max(box, axis);
        float extent = cmax - cmin;
        if (extent <= 1e-7f) continue;

        std::array<Bin, SAH_BINS> bins;
        float scale = static_cast<float>(SAH_BINS) / extent;
        for (uint32_t i = lo; i < hi; ++i) {
            const auto& p = pts[postings[i]];
            int b = static_cast<int>((coord_of(p, axis) - cmin) * scale);
            if (b < 0) b = 0;
            if (b >= SAH_BINS) b = SAH_BINS - 1;
            bins[b].count++;
            bins[b].box.expand(p.ux, p.uy, p.uz);
        }

        std::array<AABB3f, SAH_BINS> left_box;
        std::array<uint32_t, SAH_BINS> left_cnt;
        AABB3f acc = AABB3f::empty();
        uint32_t cnt = 0;
        for (int b = 0; b < SAH_BINS - 1; ++b) {
            if (bins[b].count > 0) {
                acc.expand(bins[b].box);
                cnt += bins[b].count;
            }
            left_box[b] = acc;
            left_cnt[b] = cnt;
        }

        acc = AABB3f::empty();
        cnt = 0;
        for (int b = SAH_BINS - 1; b >= 1; --b) {
            if (bins[b].count > 0) {
                acc.expand(bins[b].box);
                cnt += bins[b].count;
            }
            uint32_t lc = left_cnt[b - 1];
            uint32_t rc = cnt;
            if (lc == 0 || rc == 0) continue;
            float cost = static_cast<float>(lc) * left_box[b - 1].surface_area() +
                         static_cast<float>(rc) * acc.surface_area();
            if (cost < best_cost) {
                best_cost = cost;
                best_axis = axis;
                best_split = b;
                best_min_c = cmin;
                best_scale = scale;
            }
        }
    }

    uint32_t mid = lo + n / 2;
    if (best_axis >= 0) {
        auto it = std::partition(postings.begin() + lo, postings.begin() + hi,
                                 [&](uint32_t pi) {
                                     int b = static_cast<int>((coord_of(pts[pi], best_axis) - best_min_c) * best_scale);
                                     if (b < 0) b = 0;
                                     if (b >= SAH_BINS) b = SAH_BINS - 1;
                                     return b < best_split;
                                 });
        uint32_t part_mid = static_cast<uint32_t>(it - postings.begin());
        if (part_mid > lo && part_mid < hi) {
            mid = part_mid;
        }
    } else {
        int axis = 0;
        float ex = box.max_x - box.min_x;
        float ey = box.max_y - box.min_y;
        float ez = box.max_z - box.min_z;
        if (ey > ex && ey >= ez) axis = 1;
        else if (ez > ex && ez > ey) axis = 2;
        if (std::max({ex, ey, ez}) > 0.0f) {
            std::nth_element(postings.begin() + lo, postings.begin() + mid, postings.begin() + hi,
                             [&](uint32_t a, uint32_t b) {
                                 return coord_of(pts[a], axis) < coord_of(pts[b], axis);
                             });
        }
    }

    int32_t my_idx = static_cast<int32_t>(tree.size());
    tree.push_back({box, lo, hi, -1, -1});
    int32_t lidx = build_token_sah_rec(pts, postings, tree, lo, mid, depth + 1);
    int32_t ridx = build_token_sah_rec(pts, postings, tree, mid, hi, depth + 1);
    tree[my_idx].left = lidx;
    tree[my_idx].right = ridx;
    return my_idx;
}

// Collapse a binary SAH tree into a flat 4-ary CurveNode tree appended to `out`.
// Returns the root index in `out`.
inline uint32_t collapse_to_4ary_append(const std::vector<BinaryNode>& btree,
                                        int32_t root,
                                        std::vector<CurveNode>& out) {
    if (root < 0 || btree.empty()) return NO_TREE;

    auto make_leaf = [&](const BinaryNode& bn) {
        CurveNode cn;
        cn.box = bn.box;
        cn.box.pad_outward();
        cn.first = bn.start;
        cn.count_or_children = LEAF_FLAG | (bn.end - bn.start);
        return cn;
    };

    uint32_t root_out_idx = static_cast<uint32_t>(out.size());
    if (btree[root].left < 0) {
        out.push_back(make_leaf(btree[root]));
        return root_out_idx;
    }

    CurveNode root_cn;
    root_cn.box = btree[root].box;
    root_cn.box.pad_outward();
    root_cn.first = 0;
    root_cn.count_or_children = 0;
    out.push_back(root_cn);

    std::queue<std::pair<uint32_t, int32_t>> q;
    q.push({root_out_idx, root});

    while (!q.empty()) {
        auto [out_idx, b_idx] = q.front();
        q.pop();

        int32_t kids[4];
        uint32_t nkids = 0;
        const BinaryNode& bn = btree[b_idx];
        int32_t c0 = bn.left;
        int32_t c1 = bn.right;

        if (btree[c0].left >= 0) {
            kids[nkids++] = btree[c0].left;
            kids[nkids++] = btree[c0].right;
        } else {
            kids[nkids++] = c0;
        }
        if (btree[c1].left >= 0) {
            kids[nkids++] = btree[c1].left;
            kids[nkids++] = btree[c1].right;
        } else {
            kids[nkids++] = c1;
        }

        uint32_t first_child = static_cast<uint32_t>(out.size());
        out[out_idx].first = first_child;
        out[out_idx].count_or_children = nkids;

        for (uint32_t k = 0; k < nkids; ++k) {
            int32_t kb = kids[k];
            if (btree[kb].left < 0) {
                out.push_back(make_leaf(btree[kb]));
            } else {
                CurveNode cn;
                cn.box = btree[kb].box;
                cn.box.pad_outward();
                cn.first = 0;
                cn.count_or_children = 0;
                uint32_t child_out_idx = static_cast<uint32_t>(out.size());
                out.push_back(cn);
                q.push({child_out_idx, kb});
            }
        }
    }
    return root_out_idx;
}

// Collapse a binary SAH tree into a flat 4-ary CurveNode tree in BFS order
// (so every node's children are stored contiguously in curve order).
inline std::vector<CurveNode> collapse_to_4ary(const std::vector<BinaryNode>& btree, int32_t root) {
    std::vector<CurveNode> out;
    out.reserve(btree.size());
    collapse_to_4ary_append(btree, root, out);
    return out;
}

// Build a bottom-up 4-ary CurveNode tree over a flat array of curve-ordered indices
// (used for per-token posting sub-trees, and also for standard Hilbert/Morton ablations).
inline uint32_t build_bottom_up_4ary(const std::vector<RawPoint>& pts,
                                     const uint32_t* idx_map, // nullptr => identity [base..base+count)
                                     uint32_t base_offset,
                                     uint32_t count,
                                     uint32_t leaf_size,
                                     std::vector<CurveNode>& out_nodes) {
    if (count == 0) return NO_TREE;

    std::vector<CurveNode> level;
    uint32_t num_leaves = (count + leaf_size - 1) / leaf_size;
    level.reserve(num_leaves);

    for (uint32_t off = 0; off < count; off += leaf_size) {
        uint32_t sz = std::min(leaf_size, count - off);
        AABB3f box = AABB3f::empty();
        for (uint32_t j = 0; j < sz; ++j) {
            uint32_t p_idx = idx_map ? idx_map[base_offset + off + j] : (base_offset + off + j);
            box.expand(pts[p_idx].ux, pts[p_idx].uy, pts[p_idx].uz);
        }
        box.pad_outward();
        level.push_back({box, base_offset + off, LEAF_FLAG | sz});
    }

    // Store levels bottom-up: leaves first, then parents pointing to contiguous children.
    while (level.size() > 1) {
        uint32_t child_base = static_cast<uint32_t>(out_nodes.size());
        out_nodes.insert(out_nodes.end(), level.begin(), level.end());

        std::vector<CurveNode> next_level;
        next_level.reserve((level.size() + 3) / 4);
        for (size_t i = 0; i < level.size(); i += 4) {
            uint32_t nkids = static_cast<uint32_t>(std::min<size_t>(4, level.size() - i));
            AABB3f box = AABB3f::empty();
            for (uint32_t k = 0; k < nkids; ++k) {
                box.expand(level[i + k].box);
            }
            next_level.push_back({box, child_base + static_cast<uint32_t>(i), nkids});
        }
        level = std::move(next_level);
    }

    uint32_t root_idx = static_cast<uint32_t>(out_nodes.size());
    out_nodes.push_back(level[0]);
    return root_idx;
}

// Standard S2-style 6-face Hilbert key for ablation benchmarks.
inline uint64_t s2_hilbert_key(const RawPoint& p) noexcept {
    constexpr int64_t M = 1 << 20;  // 20-bit per face axis -> 40 bits + 3 face bits
    int face = 0;
    double u = 0.0, v = 0.0;
    codec_detail::xyz_to_face_uv({p.ux, p.uy, p.uz}, face, u, v);
    double s = 0.5 + (2.0 / PI) * std::atan(u);
    double t = 0.5 + (2.0 / PI) * std::atan(v);
    int64_t ix = std::clamp<int64_t>(static_cast<int64_t>(s * M), 0, M - 1);
    int64_t iy = std::clamp<int64_t>(static_cast<int64_t>(t * M), 0, M - 1);
    uint64_t d = codec_detail::gilbert_xy2d(ix, iy, M);
    return (static_cast<uint64_t>(face) << 40) | d;
}

// Standard 2D lat/lon Morton (Z-order) key for ablation benchmarks.
inline uint64_t morton_key(const RawPoint& p) noexcept {
    auto part1by1 = [](uint32_t x) -> uint64_t {
        uint64_t v = x;
        v = (v | (v << 16)) & 0x0000FFFF0000FFFFULL;
        v = (v | (v << 8)) & 0x00FF00FF00FF00FFULL;
        v = (v | (v << 4)) & 0x0F0F0F0F0F0F0F0FULL;
        v = (v | (v << 2)) & 0x3333333333333333ULL;
        v = (v | (v << 1)) & 0x5555555555555555ULL;
        return v;
    };
    double nlat = std::clamp((p.lat + 90.0) / 180.0, 0.0, 1.0);
    double nlon = std::clamp((p.lon + 180.0) / 360.0, 0.0, 1.0);
    uint32_t x = static_cast<uint32_t>(nlon * 4294967295.0);
    uint32_t y = static_cast<uint32_t>(nlat * 4294967295.0);
    return (part1by1(y) << 1) | part1by1(x);
}

}  // namespace curve_detail

inline void build_index(const std::string& points_path,
                        const std::string& index_path,
                        CurveMode mode = CurveMode::AdaptiveSAHHilbert) {
    // 1. Read POINTS file
    std::ifstream in(points_path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("Cannot open points file: " + points_path);
    }

    // Read entire file into memory for fast parsing
    in.seekg(0, std::ios::end);
    size_t fsize = static_cast<size_t>(in.tellg());
    in.seekg(0, std::ios::beg);
    std::string buf(fsize, '\0');
    if (fsize > 0) {
        in.read(buf.data(), static_cast<std::streamsize>(fsize));
    }
    in.close();

    std::vector<RawPoint> pts;
    pts.reserve(fsize / 32 + 16);

    std::unordered_map<std::string, uint32_t> token_map;
    std::vector<std::string> token_names;

    const char* p = buf.data();
    const char* end = p + fsize;
    while (p < end) {
        // Skip empty lines
        if (*p == '\n' || *p == '\r') {
            ++p;
            continue;
        }
        // Parse ID
        char* next = nullptr;
        uint64_t id = std::strtoull(p, &next, 10);
        if (next == p) break;
        p = next;
        if (p < end && *p == '\t') ++p;

        // Parse lat
        double lat = std::strtod(p, &next);
        p = next;
        if (p < end && *p == '\t') ++p;

        // Parse lon
        double lon = std::strtod(p, &next);
        p = next;
        if (p < end && *p == '\t') ++p;

        // Parse token until \n or \r or end
        const char* tok_start = p;
        while (p < end && *p != '\n' && *p != '\r') ++p;
        const char* tok_end = p;
        while (p < end && (*p == '\n' || *p == '\r')) ++p;

        std::string tok(tok_start, static_cast<size_t>(tok_end - tok_start));
        auto [it, inserted] = token_map.emplace(std::move(tok), static_cast<uint32_t>(token_names.size()));
        if (inserted) {
            token_names.push_back(it->first);
        }
        uint32_t tid = it->second;

        // Canonicalize lon == 180 -> -180 for consistency (exact_distance also canonicalizes)
        if (lon == 180.0) lon = -180.0;
        Vec3f u = latlon_to_unit_f(lat, lon);
        pts.push_back({id, lat, lon, u.x, u.y, u.z, tid});
    }

    const uint64_t N = pts.size();

    // 2. Sort token dictionary lexicographically and remap token_ids
    std::vector<uint32_t> tok_order(token_names.size());
    for (size_t i = 0; i < tok_order.size(); ++i) tok_order[i] = static_cast<uint32_t>(i);
    std::sort(tok_order.begin(), tok_order.end(), [&](uint32_t a, uint32_t b) {
        return token_names[a] < token_names[b];
    });
    std::vector<uint32_t> old_to_new(token_names.size());
    std::vector<std::string> sorted_tokens(token_names.size());
    for (size_t i = 0; i < tok_order.size(); ++i) {
        old_to_new[tok_order[i]] = static_cast<uint32_t>(i);
        sorted_tokens[i] = std::move(token_names[tok_order[i]]);
    }
    for (auto& pt : pts) {
        pt.token_id = old_to_new[pt.token_id];
    }

    // 3. Synthesize the Space-Filling Curve and Global Curve-Interval Tree
    std::vector<CurveNode> global_nodes;
    if (N > 0) {
        if (mode == CurveMode::AdaptiveSAHHilbert) {
            std::vector<curve_detail::BinaryNode> btree;
            btree.reserve(N / 16 + 16);
            // Start entry at (-1, 0, 0) and exit at (+1, 0, 0)
            int32_t root = curve_detail::build_sah_hilbert_rec(
                pts, btree, 0, static_cast<uint32_t>(N),
                {-1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0);
            global_nodes = curve_detail::collapse_to_4ary(btree, root);
        } else {
            // Standard S2-Hilbert or Morton ablation mode
            std::vector<std::pair<uint64_t, uint32_t>> keys(N);
            for (uint64_t i = 0; i < N; ++i) {
                uint64_t k = (mode == CurveMode::StandardS2Hilbert)
                                 ? curve_detail::s2_hilbert_key(pts[i])
                                 : curve_detail::morton_key(pts[i]);
                keys[i] = {k, static_cast<uint32_t>(i)};
            }
            std::sort(keys.begin(), keys.end());
            std::vector<RawPoint> sorted_pts(N);
            for (uint64_t i = 0; i < N; ++i) {
                sorted_pts[i] = pts[keys[i].second];
            }
            pts = std::move(sorted_pts);
            uint32_t root = curve_detail::build_bottom_up_4ary(
                pts, nullptr, 0, static_cast<uint32_t>(N),
                curve_detail::GLOBAL_LEAF_MAX, global_nodes);
            // Move root to index 0 for uniform query entry
            if (root != NO_TREE && root != 0) {
                // Actually let's store root at index 0? In bottom-up, root is at the end.
                // Let's keep a convention: global_nodes[0] is ALWAYS root!
                // Easy: reverse-remap or just swap? Wait: internal nodes reference child indices.
                // Even cleaner: store global_root in header or keep root at back?
                // Let's keep root at index 0 by doing a tiny BFS reorder!
                std::vector<CurveNode> reordered;
                reordered.reserve(global_nodes.size());
                std::queue<std::pair<uint32_t, uint32_t>> q;
                reordered.push_back(global_nodes[root]);
                if (!global_nodes[root].is_leaf()) {
                    q.push({0, root});
                }
                while (!q.empty()) {
                    auto [dst_idx, src_idx] = q.front();
                    q.pop();
                    uint32_t first_child = static_cast<uint32_t>(reordered.size());
                    uint32_t nkids = global_nodes[src_idx].count();
                    reordered[dst_idx].first = first_child;
                    for (uint32_t k = 0; k < nkids; ++k) {
                        uint32_t src_child = global_nodes[src_idx].first + k;
                        uint32_t dst_child = static_cast<uint32_t>(reordered.size());
                        reordered.push_back(global_nodes[src_child]);
                        if (!global_nodes[src_child].is_leaf()) {
                            q.push({dst_child, src_child});
                        }
                    }
                }
                global_nodes = std::move(reordered);
            }
        }
    }

    // Compute average consecutive curve step distance (diagnostic metric)
    double avg_step_m = 0.0;
    if (N > 1) {
        double total_m = 0.0;
        for (uint64_t i = 1; i < N; ++i) {
            total_m += exact_distance(pts[i - 1].lat, pts[i - 1].lon, pts[i].lat, pts[i].lon);
        }
        avg_step_m = total_m / static_cast<double>(N - 1);
    }

    // 4. Build Per-Token Curve-Projected Postings & Sub-Trees
    const uint64_t T = sorted_tokens.size();
    std::vector<uint32_t> tok_counts(T, 0);
    for (const auto& pt : pts) {
        tok_counts[pt.token_id]++;
    }

    std::vector<TokenEntry> token_entries(T);
    std::string token_strs;
    uint32_t cur_post_off = 0;
    for (uint64_t t = 0; t < T; ++t) {
        token_entries[t].str_offset = static_cast<uint32_t>(token_strs.size());
        token_entries[t].str_len = static_cast<uint32_t>(sorted_tokens[t].size());
        token_strs.append(sorted_tokens[t]);
        token_entries[t].posting_offset = cur_post_off;
        token_entries[t].posting_count = tok_counts[t];
        token_entries[t].tree_root = NO_TREE;
        token_entries[t].reserved = 0;
        cur_post_off += tok_counts[t];
    }

    std::vector<uint32_t> postings(N);
    std::vector<uint32_t> write_pos(T);
    for (uint64_t t = 0; t < T; ++t) {
        write_pos[t] = token_entries[t].posting_offset;
    }
    // Single pass in curve order => each token's postings are in exact curve order!
    for (uint64_t i = 0; i < N; ++i) {
        uint32_t tid = pts[i].token_id;
        postings[write_pos[tid]++] = static_cast<uint32_t>(i);
    }

    std::vector<CurveNode> token_nodes;
    token_nodes.reserve(N / 16 + 16);
    std::vector<curve_detail::BinaryNode> tok_btree;
    for (uint64_t t = 0; t < T; ++t) {
        if (token_entries[t].posting_count > DIRECT_SCAN_THRESHOLD) {
            if (mode == CurveMode::AdaptiveSAHHilbert) {
                tok_btree.clear();
                uint32_t lo = token_entries[t].posting_offset;
                uint32_t hi = lo + token_entries[t].posting_count;
                int32_t root = curve_detail::build_token_sah_rec(pts, postings, tok_btree, lo, hi, 0);
                token_entries[t].tree_root = curve_detail::collapse_to_4ary_append(tok_btree, root, token_nodes);
            } else {
                token_entries[t].tree_root = curve_detail::build_bottom_up_4ary(
                    pts,
                    postings.data(),
                    token_entries[t].posting_offset,
                    token_entries[t].posting_count,
                    curve_detail::TOKEN_LEAF_SIZE,
                    token_nodes);
            }
        }
    }

    // 5. Pack SoA arrays and write single-file index
    std::vector<uint64_t> ids(N);
    std::vector<double> lats(N), lons(N);
    std::vector<float> ux(N), uy(N), uz(N);
    for (uint64_t i = 0; i < N; ++i) {
        ids[i] = pts[i].id;
        lats[i] = pts[i].lat;
        lons[i] = pts[i].lon;
        ux[i] = pts[i].ux;
        uy[i] = pts[i].uy;
        uz[i] = pts[i].uz;
    }

    IndexHeader hdr{};
    std::memcpy(hdr.magic, INDEX_MAGIC, 8);
    hdr.version = INDEX_VERSION;
    hdr.curve_mode = static_cast<uint32_t>(mode);
    hdr.num_points = N;
    hdr.num_global_nodes = global_nodes.size();
    hdr.num_tokens = T;
    hdr.num_token_nodes = token_nodes.size();
    hdr.token_str_bytes = token_strs.size();
    hdr.avg_curve_step_m = avg_step_m;
    hdr.reserved = 0;

    uint64_t off = align8(sizeof(IndexHeader));
    hdr.off_ids = off; off = align8(off + N * sizeof(uint64_t));
    hdr.off_lats = off; off = align8(off + N * sizeof(double));
    hdr.off_lons = off; off = align8(off + N * sizeof(double));
    hdr.off_ux = off; off = align8(off + N * sizeof(float));
    hdr.off_uy = off; off = align8(off + N * sizeof(float));
    hdr.off_uz = off; off = align8(off + N * sizeof(float));
    hdr.off_global_nodes = off; off = align8(off + global_nodes.size() * sizeof(CurveNode));
    hdr.off_tokens = off; off = align8(off + T * sizeof(TokenEntry));
    hdr.off_token_strs = off; off = align8(off + token_strs.size());
    hdr.off_postings = off; off = align8(off + N * sizeof(uint32_t));
    hdr.off_token_nodes = off; off = align8(off + token_nodes.size() * sizeof(CurveNode));

    std::ofstream out(index_path, std::ios::binary | std::ios::trunc);
    if (!out) {
        throw std::runtime_error("Cannot open index file for writing: " + index_path);
    }

    auto write_section = [&](uint64_t target_off, const void* data, size_t bytes) {
        uint64_t cur = static_cast<uint64_t>(out.tellp());
        if (cur < target_off) {
            char zeros[8] = {0};
            out.write(zeros, static_cast<std::streamsize>(target_off - cur));
        }
        if (bytes > 0) {
            out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(bytes));
        }
    };

    write_section(0, &hdr, sizeof(hdr));
    write_section(hdr.off_ids, ids.data(), ids.size() * sizeof(uint64_t));
    write_section(hdr.off_lats, lats.data(), lats.size() * sizeof(double));
    write_section(hdr.off_lons, lons.data(), lons.size() * sizeof(double));
    write_section(hdr.off_ux, ux.data(), ux.size() * sizeof(float));
    write_section(hdr.off_uy, uy.data(), uy.size() * sizeof(float));
    write_section(hdr.off_uz, uz.data(), uz.size() * sizeof(float));
    write_section(hdr.off_global_nodes, global_nodes.data(), global_nodes.size() * sizeof(CurveNode));
    write_section(hdr.off_tokens, token_entries.data(), token_entries.size() * sizeof(TokenEntry));
    write_section(hdr.off_token_strs, token_strs.data(), token_strs.size());
    write_section(hdr.off_postings, postings.data(), postings.size() * sizeof(uint32_t));
    write_section(hdr.off_token_nodes, token_nodes.data(), token_nodes.size() * sizeof(CurveNode));

    if (!out.good()) {
        throw std::runtime_error("Failed writing index file: " + index_path);
    }
}

}  // namespace geotrie
