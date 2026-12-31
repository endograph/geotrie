#pragma once

#include "format.hpp"
#include "geo.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace tree_neon {

namespace detail {

struct AABB {
    double min_x, max_x;
    double min_y, max_y;
    double min_z, max_z;

    static AABB empty() {
        constexpr double INF = std::numeric_limits<double>::infinity();
        return {INF, -INF, INF, -INF, INF, -INF};
    }

    void expand(double x, double y, double z) {
        if (x < min_x) min_x = x;
        if (x > max_x) max_x = x;
        if (y < min_y) min_y = y;
        if (y > max_y) max_y = y;
        if (z < min_z) min_z = z;
        if (z > max_z) max_z = z;
    }

    void expand(const AABB& o) {
        if (o.min_x < min_x) min_x = o.min_x;
        if (o.max_x > max_x) max_x = o.max_x;
        if (o.min_y < min_y) min_y = o.min_y;
        if (o.max_y > max_y) max_y = o.max_y;
        if (o.min_z < min_z) min_z = o.min_z;
        if (o.max_z > max_z) max_z = o.max_z;
    }

    double surface_area() const {
        double dx = max_x - min_x;
        double dy = max_y - min_y;
        double dz = max_z - min_z;
        if (dx < 0.0) return 0.0;
        return dx * dy + dy * dz + dz * dx;
    }
};

struct BuildPoint {
    double x, y, z;
    uint32_t ref_idx; // index into raw points (for global) or global_idx (for token)
};

struct BinNode {
    AABB box;
    uint32_t left = 0;   // if count == 0: left child index
    uint32_t right = 0;  // if count == 0: right child index
    uint32_t start = 0;  // if count > 0: start offset in BuildPoint array
    uint32_t count = 0;  // 0 = internal, >0 = leaf
};

static inline float round_down_f32(double v) {
    float f = static_cast<float>(v);
    if (static_cast<double>(f) > v) {
        f = std::nextafter(f, -std::numeric_limits<float>::infinity());
    }
    return f;
}

static inline float round_up_f32(double v) {
    float f = static_cast<float>(v);
    if (static_cast<double>(f) < v) {
        f = std::nextafter(f, std::numeric_limits<float>::infinity());
    }
    return f;
}

static inline double get_axis(const BuildPoint& p, int axis) {
    return axis == 0 ? p.x : (axis == 1 ? p.y : p.z);
}

static uint32_t build_binary_bvh(std::vector<BuildPoint>& pts,
                                 uint32_t begin,
                                 uint32_t end,
                                 std::vector<BinNode>& nodes) {
    uint32_t node_idx = static_cast<uint32_t>(nodes.size());
    nodes.emplace_back();

    AABB box = AABB::empty();
    for (uint32_t i = begin; i < end; ++i) {
        box.expand(pts[i].x, pts[i].y, pts[i].z);
    }
    nodes[node_idx].box = box;

    uint32_t n = end - begin;
    if (n <= LEAF_SIZE) {
        nodes[node_idx].start = begin;
        nodes[node_idx].count = n;
        return node_idx;
    }

    double ex = box.max_x - box.min_x;
    double ey = box.max_y - box.min_y;
    double ez = box.max_z - box.min_z;
    int axis = 0;
    double extent = ex;
    double min_c = box.min_x;
    if (ey > extent) { axis = 1; extent = ey; min_c = box.min_y; }
    if (ez > extent) { axis = 2; extent = ez; min_c = box.min_z; }

    uint32_t mid = begin + (n >> 1);
    if (extent > 1e-15) {
        // 16-bin SAH split along longest axis
        constexpr int NBINS = 16;
        struct Bin {
            AABB box = AABB::empty();
            uint32_t count = 0;
        };
        std::array<Bin, NBINS> bins{};
        double scale = static_cast<double>(NBINS) / extent;

        for (uint32_t i = begin; i < end; ++i) {
            double c = get_axis(pts[i], axis);
            int b = static_cast<int>((c - min_c) * scale);
            if (b < 0) b = 0;
            if (b >= NBINS) b = NBINS - 1;
            bins[b].count++;
            bins[b].box.expand(pts[i].x, pts[i].y, pts[i].z);
        }

        std::array<AABB, NBINS - 1> left_box{};
        std::array<uint32_t, NBINS - 1> left_cnt{};
        AABB acc = AABB::empty();
        uint32_t acc_cnt = 0;
        for (int i = 0; i < NBINS - 1; ++i) {
            if (bins[i].count > 0) acc.expand(bins[i].box);
            acc_cnt += bins[i].count;
            left_box[i] = acc;
            left_cnt[i] = acc_cnt;
        }

        double best_cost = std::numeric_limits<double>::infinity();
        int best_split = -1;
        acc = AABB::empty();
        acc_cnt = 0;
        for (int i = NBINS - 1; i >= 1; --i) {
            if (bins[i].count > 0) acc.expand(bins[i].box);
            acc_cnt += bins[i].count;
            uint32_t lc = left_cnt[i - 1];
            uint32_t rc = acc_cnt;
            if (lc == 0 || rc == 0) continue;
            double cost = left_box[i - 1].surface_area() * static_cast<double>(lc)
                        + acc.surface_area() * static_cast<double>(rc);
            if (cost < best_cost) {
                best_cost = cost;
                best_split = i;
            }
        }

        if (best_split > 0) {
            double split_pos = min_c + (static_cast<double>(best_split) / static_cast<double>(NBINS)) * extent;
            auto it = std::partition(pts.begin() + begin, pts.begin() + end,
                [axis, split_pos](const BuildPoint& p) {
                    return get_axis(p, axis) < split_pos;
                });
            mid = static_cast<uint32_t>(it - pts.begin());
        }

        if (mid == begin || mid == end) {
            mid = begin + (n >> 1);
            std::nth_element(pts.begin() + begin, pts.begin() + mid, pts.begin() + end,
                [axis](const BuildPoint& a, const BuildPoint& b) {
                    return get_axis(a, axis) < get_axis(b, axis);
                });
        }
    }

    uint32_t l = build_binary_bvh(pts, begin, mid, nodes);
    uint32_t r = build_binary_bvh(pts, mid, end, nodes);
    nodes[node_idx].left = l;
    nodes[node_idx].right = r;
    nodes[node_idx].count = 0;
    return node_idx;
}

static uint32_t collapse_to_qbvh(uint32_t bin_idx,
                                 uint32_t base_point_offset,
                                 const std::vector<BinNode>& bnodes,
                                 std::vector<QBVHNode>& qnodes) {
    uint32_t qidx = static_cast<uint32_t>(qnodes.size());
    qnodes.emplace_back();

    // Expand binary node into up to 4 children
    uint32_t children[4];
    int n_children = 0;

    const BinNode& root = bnodes[bin_idx];
    uint32_t init_ch[2] = {root.left, root.right};
    for (int k = 0; k < 2; ++k) {
        uint32_t c = init_ch[k];
        if (bnodes[c].count == 0) {
            // Internal binary child -> lift its 2 children
            children[n_children++] = bnodes[c].left;
            children[n_children++] = bnodes[c].right;
        } else {
            children[n_children++] = c;
        }
    }

    QBVHNode node{};
    for (int i = 0; i < 4; ++i) {
        if (i < n_children) {
            const BinNode& ch = bnodes[children[i]];
            node.min_x[i] = round_down_f32(ch.box.min_x);
            node.max_x[i] = round_up_f32(ch.box.max_x);
            node.min_y[i] = round_down_f32(ch.box.min_y);
            node.max_y[i] = round_up_f32(ch.box.max_y);
            node.min_z[i] = round_down_f32(ch.box.min_z);
            node.max_z[i] = round_up_f32(ch.box.max_z);
            if (ch.count > 0) {
                node.child_ref[i] = base_point_offset + ch.start;
                node.child_count[i] = ch.count;
            } else {
                // Allocate and build child QBVHNode recursively
                uint32_t sub = collapse_to_qbvh(children[i], base_point_offset, bnodes, qnodes);
                node.child_ref[i] = sub;
                node.child_count[i] = CHILD_INTERNAL_BIT;
            }
        } else {
            node.min_x[i] = 1e9f;
            node.max_x[i] = 1e9f;
            node.min_y[i] = 1e9f;
            node.max_y[i] = 1e9f;
            node.min_z[i] = 1e9f;
            node.max_z[i] = 1e9f;
            node.child_ref[i] = 0;
            node.child_count[i] = 0;
        }
    }
    qnodes[qidx] = node;
    return qidx;
}

static bool write_padded(FILE* f, const void* data, size_t bytes) {
    if (bytes > 0) {
        if (std::fwrite(data, 1, bytes, f) != bytes) return false;
    }
    size_t pad = static_cast<size_t>(align64(bytes) - bytes);
    if (pad > 0) {
        static const char zeros[64] = {};
        if (std::fwrite(zeros, 1, pad, f) != pad) return false;
    }
    return true;
}

} // namespace detail

struct RawPoint {
    uint64_t id;
    double lat;
    double lon;
    uint32_t token_id;
};

static inline bool build_index(const char* points_path, const char* index_path) {
    // 1. Read entire POINTS file into memory with trailing NUL
    FILE* fin = std::fopen(points_path, "rb");
    if (!fin) {
        std::fprintf(stderr, "error: cannot open points file: %s\n", points_path);
        return false;
    }
    std::fseek(fin, 0, SEEK_END);
    long fsize_long = std::ftell(fin);
    std::fseek(fin, 0, SEEK_SET);
    size_t fsize = (fsize_long > 0) ? static_cast<size_t>(fsize_long) : 0;

    std::vector<char> buf(fsize + 1, '\0');
    if (fsize > 0 && std::fread(buf.data(), 1, fsize, fin) != fsize) {
        std::fclose(fin);
        std::fprintf(stderr, "error: failed reading points file\n");
        return false;
    }
    std::fclose(fin);

    // 2. Parse TSV lines: ID \t LAT \t LON \t TOKEN
    std::vector<RawPoint> raw_points;
    raw_points.reserve(fsize / 32 + 16);

    std::unordered_map<std::string_view, uint32_t> tok_map;
    std::vector<std::string_view> tok_views;
    uint64_t max_id = 0;

    const char* p = buf.data();
    const char* end = buf.data() + fsize;
    while (p < end) {
        while (p < end && (*p == '\n' || *p == '\r')) ++p;
        if (p >= end) break;

        char* next = nullptr;
        uint64_t id = std::strtoull(p, &next, 10);
        if (next == p) break;
        p = next;
        if (p < end && *p == '\t') ++p;

        double lat = std::strtod(p, &next);
        p = next;
        if (p < end && *p == '\t') ++p;

        double lon = std::strtod(p, &next);
        p = next;
        if (p < end && *p == '\t') ++p;

        const char* tok_start = p;
        while (p < end && *p != '\n' && *p != '\r') ++p;
        const char* tok_end = p;
        while (tok_end > tok_start && (tok_end[-1] == ' ' || tok_end[-1] == '\t')) --tok_end;

        std::string_view tv(tok_start, static_cast<size_t>(tok_end - tok_start));
        auto it = tok_map.find(tv);
        uint32_t tid = 0;
        if (it == tok_map.end()) {
            tid = static_cast<uint32_t>(tok_views.size());
            tok_map.emplace(tv, tid);
            tok_views.push_back(tv);
        } else {
            tid = it->second;
        }

        if (id > max_id) max_id = id;
        raw_points.push_back({id, lat, lon, tid});
    }

    uint32_t num_points = static_cast<uint32_t>(raw_points.size());
    uint32_t num_tokens = static_cast<uint32_t>(tok_views.size());
    bool ids_fit_u32 = (max_id <= 0xFFFFFFFFULL);

    // 3. Build Global 4-ary BVH
    std::vector<detail::BuildPoint> global_pts(num_points);
    for (uint32_t i = 0; i < num_points; ++i) {
        double x, y, z;
        latlon_to_xyz(raw_points[i].lat, raw_points[i].lon, x, y, z);
        global_pts[i] = {x, y, z, i};
    }

    std::vector<QBVHNode> global_nodes;
    uint32_t global_root_is_leaf = 0;
    if (num_points > 0) {
        if (num_points <= LEAF_SIZE) {
            global_root_is_leaf = 1;
        } else {
            std::vector<detail::BinNode> bnodes;
            bnodes.reserve(num_points / (LEAF_SIZE / 2) + 16);
            uint32_t root = detail::build_binary_bvh(global_pts, 0, num_points, bnodes);
            global_nodes.reserve(bnodes.size() / 2 + 16);
            detail::collapse_to_qbvh(root, 0, bnodes, global_nodes);
        }
    }

    // Materialize global spatial-ordered arrays
    std::vector<float> global_x(num_points), global_y(num_points), global_z(num_points);
    std::vector<double> exact_lat(num_points), exact_lon(num_points);
    std::vector<uint32_t> exact_id32;
    std::vector<uint64_t> exact_id64;
    if (ids_fit_u32) exact_id32.resize(num_points);
    else exact_id64.resize(num_points);

    std::vector<uint32_t> tok_counts(num_tokens, 0);
    for (uint32_t gidx = 0; gidx < num_points; ++gidx) {
        const RawPoint& rp = raw_points[global_pts[gidx].ref_idx];
        global_x[gidx] = static_cast<float>(global_pts[gidx].x);
        global_y[gidx] = static_cast<float>(global_pts[gidx].y);
        global_z[gidx] = static_cast<float>(global_pts[gidx].z);
        exact_lat[gidx] = rp.lat;
        exact_lon[gidx] = rp.lon;
        if (ids_fit_u32) exact_id32[gidx] = static_cast<uint32_t>(rp.id);
        else exact_id64[gidx] = rp.id;
        tok_counts[rp.token_id]++;
    }

    // 4. Build Per-Token Adaptive Structures (flat SIMD list or dedicated QBVH)
    uint32_t hash_cap = 16;
    while (hash_cap < num_tokens * 2 + 4) hash_cap <<= 1;
    std::vector<TokenEntry> token_table(hash_cap);
    std::memset(token_table.data(), 0, hash_cap * sizeof(TokenEntry));

    std::string token_strings;
    std::vector<QBVHNode> token_nodes;
    std::vector<float> token_x, token_y, token_z;
    std::vector<uint32_t> token_gidx;

    if (num_tokens == 1 && num_points > 0) {
        // Single token shares the global tree with zero extra storage!
        std::string_view tv = tok_views[0];
        uint64_t h = hash_token(tv.data(), tv.size());
        uint32_t slot = static_cast<uint32_t>(h & (hash_cap - 1));
        TokenEntry& te = token_table[slot];
        te.hash = h;
        te.str_off = 0;
        te.str_len = static_cast<uint32_t>(tv.size());
        te.count = num_points;
        te.data_off = 0;
        te.root_node = 0;
        te.flags = TOKEN_FLAG_SHARES_GLOBAL | (global_root_is_leaf ? 0u : TOKEN_FLAG_HAS_TREE);
        token_strings.append(tv.data(), tv.size());
    } else if (num_tokens > 1) {
        // Bucket global indices by token_id in O(N)
        std::vector<uint32_t> tok_offsets(num_tokens + 1, 0);
        for (uint32_t t = 0; t < num_tokens; ++t) {
            tok_offsets[t + 1] = tok_offsets[t] + tok_counts[t];
        }
        std::vector<detail::BuildPoint> tok_bpts(num_points);
        std::vector<uint32_t> cursor = tok_offsets;
        for (uint32_t gidx = 0; gidx < num_points; ++gidx) {
            uint32_t tid = raw_points[global_pts[gidx].ref_idx].token_id;
            uint32_t dst = cursor[tid]++;
            tok_bpts[dst] = {global_pts[gidx].x, global_pts[gidx].y, global_pts[gidx].z, gidx};
        }

        token_x.resize(num_points);
        token_y.resize(num_points);
        token_z.resize(num_points);
        token_gidx.resize(num_points);

        std::vector<detail::BinNode> bnodes;
        for (uint32_t t = 0; t < num_tokens; ++t) {
            uint32_t off = tok_offsets[t];
            uint32_t cnt = tok_counts[t];
            uint32_t root_node = 0;
            uint32_t flags = 0;

            if (cnt > TOKEN_TREE_THRESHOLD) {
                bnodes.clear();
                bnodes.reserve(cnt / (LEAF_SIZE / 2) + 16);
                uint32_t broot = detail::build_binary_bvh(tok_bpts, off, off + cnt, bnodes);
                root_node = detail::collapse_to_qbvh(broot, 0, bnodes, token_nodes);
                flags |= TOKEN_FLAG_HAS_TREE;
            }

            for (uint32_t i = off; i < off + cnt; ++i) {
                token_x[i] = static_cast<float>(tok_bpts[i].x);
                token_y[i] = static_cast<float>(tok_bpts[i].y);
                token_z[i] = static_cast<float>(tok_bpts[i].z);
                token_gidx[i] = tok_bpts[i].ref_idx;
            }

            std::string_view tv = tok_views[t];
            uint32_t str_off = static_cast<uint32_t>(token_strings.size());
            token_strings.append(tv.data(), tv.size());

            uint64_t h = hash_token(tv.data(), tv.size());
            uint32_t slot = static_cast<uint32_t>(h & (hash_cap - 1));
            while (token_table[slot].hash != 0) {
                slot = (slot + 1) & (hash_cap - 1);
            }
            token_table[slot] = {
                h,
                str_off,
                static_cast<uint32_t>(tv.size()),
                cnt,
                off,
                root_node,
                flags
            };
        }
    }

    // 5. Compute section offsets and write single persistent file
    IndexHeader hdr{};
    std::memcpy(hdr.magic, INDEX_MAGIC, 8);
    hdr.version = INDEX_VERSION;
    hdr.flags = ids_fit_u32 ? FLAG_IDS_U32 : 0u;
    hdr.num_points = num_points;
    hdr.num_tokens = num_tokens;
    hdr.global_node_count = static_cast<uint32_t>(global_nodes.size());
    hdr.global_root_is_leaf = global_root_is_leaf;
    hdr.hash_table_cap = hash_cap;
    hdr.token_node_count = static_cast<uint32_t>(token_nodes.size());
    hdr.token_pts_count = static_cast<uint32_t>(token_gidx.size());
    hdr.token_strings_bytes = static_cast<uint32_t>(token_strings.size());

    uint64_t cur = align64(sizeof(IndexHeader));
    auto alloc_sec = [&](uint64_t bytes) -> uint64_t {
        uint64_t off = cur;
        cur += align64(bytes);
        return off;
    };

    hdr.off_global_nodes  = alloc_sec(global_nodes.size() * sizeof(QBVHNode));
    hdr.off_global_x      = alloc_sec(global_x.size() * sizeof(float));
    hdr.off_global_y      = alloc_sec(global_y.size() * sizeof(float));
    hdr.off_global_z      = alloc_sec(global_z.size() * sizeof(float));
    hdr.off_exact_lat     = alloc_sec(exact_lat.size() * sizeof(double));
    hdr.off_exact_lon     = alloc_sec(exact_lon.size() * sizeof(double));
    hdr.off_exact_id      = alloc_sec(ids_fit_u32 ? (exact_id32.size() * sizeof(uint32_t))
                                                  : (exact_id64.size() * sizeof(uint64_t)));
    hdr.off_token_table   = alloc_sec(token_table.size() * sizeof(TokenEntry));
    hdr.off_token_strings = alloc_sec(token_strings.size());
    hdr.off_token_nodes   = alloc_sec(token_nodes.size() * sizeof(QBVHNode));
    hdr.off_token_x       = alloc_sec(token_x.size() * sizeof(float));
    hdr.off_token_y       = alloc_sec(token_y.size() * sizeof(float));
    hdr.off_token_z       = alloc_sec(token_z.size() * sizeof(float));
    hdr.off_token_gidx    = alloc_sec(token_gidx.size() * sizeof(uint32_t));
    hdr.total_file_bytes  = cur;
    hdr.reserved          = 0;

    FILE* fout = std::fopen(index_path, "wb");
    if (!fout) {
        std::fprintf(stderr, "error: cannot create index file: %s\n", index_path);
        return false;
    }
    static char io_buf[1 << 20];
    std::setvbuf(fout, io_buf, _IOFBF, sizeof(io_buf));

    bool ok = true;
    ok &= detail::write_padded(fout, &hdr, sizeof(IndexHeader));
    ok &= detail::write_padded(fout, global_nodes.data(), global_nodes.size() * sizeof(QBVHNode));
    ok &= detail::write_padded(fout, global_x.data(), global_x.size() * sizeof(float));
    ok &= detail::write_padded(fout, global_y.data(), global_y.size() * sizeof(float));
    ok &= detail::write_padded(fout, global_z.data(), global_z.size() * sizeof(float));
    ok &= detail::write_padded(fout, exact_lat.data(), exact_lat.size() * sizeof(double));
    ok &= detail::write_padded(fout, exact_lon.data(), exact_lon.size() * sizeof(double));
    if (ids_fit_u32) {
        ok &= detail::write_padded(fout, exact_id32.data(), exact_id32.size() * sizeof(uint32_t));
    } else {
        ok &= detail::write_padded(fout, exact_id64.data(), exact_id64.size() * sizeof(uint64_t));
    }
    ok &= detail::write_padded(fout, token_table.data(), token_table.size() * sizeof(TokenEntry));
    ok &= detail::write_padded(fout, token_strings.data(), token_strings.size());
    ok &= detail::write_padded(fout, token_nodes.data(), token_nodes.size() * sizeof(QBVHNode));
    ok &= detail::write_padded(fout, token_x.data(), token_x.size() * sizeof(float));
    ok &= detail::write_padded(fout, token_y.data(), token_y.size() * sizeof(float));
    ok &= detail::write_padded(fout, token_z.data(), token_z.size() * sizeof(float));
    ok &= detail::write_padded(fout, token_gidx.data(), token_gidx.size() * sizeof(uint32_t));

    if (std::fclose(fout) != 0) ok = false;
    if (!ok) {
        std::fprintf(stderr, "error: failed writing index file\n");
    }
    return ok;
}

} // namespace tree_neon
