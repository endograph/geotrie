#pragma once

#include "geo.hpp"
#include "index_format.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace gt2 {

struct CompilerStats {
    uint64_t regions_flat = 0;
    uint64_t regions_grid = 0;
    uint64_t regions_bvh = 0;
    uint64_t tokens_flat = 0;
    uint64_t tokens_spatial = 0;
    uint64_t tokens_filtered = 0;
};

enum class ForceMode {
    AUTO = 0,
    FORCE_BVH = 1,
    FORCE_GRID = 2,
    FORCE_FLAT = 3,
    NO_TOKEN_INDEX = 4,
};

inline ForceMode get_force_mode() {
    const char* env = std::getenv("GEOTRIE_FORCE_LAYOUT");
    if (!env || !*env || std::strcmp(env, "auto") == 0) return ForceMode::AUTO;
    if (std::strcmp(env, "bvh") == 0) return ForceMode::FORCE_BVH;
    if (std::strcmp(env, "grid") == 0) return ForceMode::FORCE_GRID;
    if (std::strcmp(env, "flat") == 0) return ForceMode::FORCE_FLAT;
    if (std::strcmp(env, "no_token_index") == 0) return ForceMode::NO_TOKEN_INDEX;
    return ForceMode::AUTO;
}

inline AABB compute_aabb(const PointRecord* pts, size_t start, size_t count, uint64_t& mask) {
    AABB box = AABB::empty();
    uint64_t m = 0;
    constexpr float PAD = 5e-7f;
    for (size_t i = start; i < start + count; ++i) {
        const auto& p = pts[i];
        if (p.x - PAD < box.min_x) box.min_x = p.x - PAD;
        if (p.y - PAD < box.min_y) box.min_y = p.y - PAD;
        if (p.z - PAD < box.min_z) box.min_z = p.z - PAD;
        if (p.x + PAD > box.max_x) box.max_x = p.x + PAD;
        if (p.y + PAD > box.max_y) box.max_y = p.y + PAD;
        if (p.z + PAD > box.max_z) box.max_z = p.z + PAD;
        m |= token_bit(p.token_id);
    }
    mask = m;
    return box;
}

inline uint8_t longest_axis(const AABB& box, float& max_extent) {
    float ex = box.max_x - box.min_x;
    float ey = box.max_y - box.min_y;
    float ez = box.max_z - box.min_z;
    if (ex >= ey && ex >= ez) {
        max_extent = ex;
        return 0;
    } else if (ey >= ez) {
        max_extent = ey;
        return 1;
    } else {
        max_extent = ez;
        return 2;
    }
}

struct CompiledSpatialIndex {
    std::vector<PointRecord> points;
    std::vector<CoarseNode> coarse_nodes;
    std::vector<RegionDesc> regions;
    std::vector<uint8_t> region_data;
};

namespace detail {

inline void append_bytes(std::vector<uint8_t>& buf, const void* data, size_t n) {
    size_t old = buf.size();
    buf.resize(old + n);
    std::memcpy(buf.data() + old, data, n);
}

inline int32_t build_bvh_recursive(std::vector<PointRecord>& pts,
                                   uint32_t start,
                                   uint32_t count,
                                   std::vector<BvhNode>& nodes) {
    int32_t node_idx = static_cast<int32_t>(nodes.size());
    nodes.emplace_back();

    uint64_t mask = 0;
    AABB box = compute_aabb(pts.data(), start, count, mask);
    float max_ext = 0.0f;
    uint8_t axis = longest_axis(box, max_ext);

    constexpr uint32_t BVH_LEAF_SIZE = 24;
    if (count <= BVH_LEAF_SIZE || max_ext < 2e-6f) {
        nodes[node_idx].aabb = box;
        nodes[node_idx].token_mask = mask;
        nodes[node_idx].left = ~static_cast<int32_t>(start);
        nodes[node_idx].right_or_count = count;
        nodes[node_idx].pad = 0;
        return node_idx;
    }

    uint32_t mid = count / 2;
    std::nth_element(pts.begin() + start,
                     pts.begin() + start + mid,
                     pts.begin() + start + count,
                     [axis](const PointRecord& a, const PointRecord& b) {
                         return coord_axis(a, axis) < coord_axis(b, axis);
                     });

    int32_t lchild = build_bvh_recursive(pts, start, mid, nodes);
    int32_t rchild = build_bvh_recursive(pts, start + mid, count - mid, nodes);

    nodes[node_idx].aabb = box;
    nodes[node_idx].token_mask = mask;
    nodes[node_idx].left = lchild;
    nodes[node_idx].right_or_count = static_cast<uint32_t>(rchild);
    nodes[node_idx].pad = 0;
    return node_idx;
}

inline void compile_region(std::vector<PointRecord>& pts,
                           uint32_t start,
                           uint32_t count,
                           const AABB& box,
                           uint64_t mask,
                           ForceMode mode,
                           RegionDesc& desc,
                           std::vector<uint8_t>& region_data,
                           CompilerStats& stats) {
    desc.aabb = box;
    desc.token_mask = mask;
    desc.point_start = start;
    desc.point_count = count;
    desc.payload_offset = region_data.size();
    std::memset(desc.pad, 0, sizeof(desc.pad));

    float ex = box.max_x - box.min_x;
    float ey = box.max_y - box.min_y;
    float ez = box.max_z - box.min_z;

    // Sort axes by descending extent
    uint8_t axes[3] = {0, 1, 2};
    float exts[3] = {ex, ey, ez};
    if (exts[0] < exts[1]) { std::swap(exts[0], exts[1]); std::swap(axes[0], axes[1]); }
    if (exts[1] < exts[2]) { std::swap(exts[1], exts[2]); std::swap(axes[1], axes[2]); }
    if (exts[0] < exts[1]) { std::swap(exts[0], exts[1]); std::swap(axes[0], axes[1]); }

    float eu = exts[0], ev = exts[1], ew = exts[2];

    // Degenerate or tiny region -> always FLAT_LEAF
    if (count <= 64 || eu < 2e-6f || mode == ForceMode::FORCE_FLAT) {
        desc.layout_kind = static_cast<uint8_t>(LayoutKind::FLAT_LEAF);
        stats.regions_flat++;
        return;
    }

    // Evaluate GRID_CELLS candidate if ev is non-degenerate
    bool choose_grid = false;
    uint32_t nu = 2, nv = 2;
    float u_min = 0.0f, v_min = 0.0f, du = 1.0f, dv = 1.0f, inv_du = 1.0f, inv_dv = 1.0f;

    if (mode != ForceMode::FORCE_BVH && ev >= 2e-6f) {
        double target_cells = std::clamp(static_cast<double>(count) / 16.0, 4.0, 1024.0);
        double aspect = std::clamp(static_cast<double>(eu) / std::max(static_cast<double>(ev), 1e-9), 0.125, 8.0);
        nu = static_cast<uint32_t>(std::clamp(std::lround(std::sqrt(target_cells * aspect)), 2L, 64L));
        nv = static_cast<uint32_t>(std::clamp(std::lround(std::sqrt(target_cells / aspect)), 2L, 64L));

        u_min = (axes[0] == 0) ? box.min_x : (axes[0] == 1 ? box.min_y : box.min_z);
        v_min = (axes[1] == 0) ? box.min_x : (axes[1] == 1 ? box.min_y : box.min_z);
        du = eu / static_cast<float>(nu);
        dv = ev / static_cast<float>(nv);
        inv_du = 1.0f / du;
        inv_dv = 1.0f / dv;

        if (mode == ForceMode::FORCE_GRID) {
            choose_grid = true;
        } else {
            // Data-driven cost model: measure occupancy fill ratio, peak load imbalance, and 3D flatness
            std::vector<uint32_t> counts(static_cast<size_t>(nu) * nv, 0);
            for (uint32_t i = start; i < start + count; ++i) {
                float u = coord_axis(pts[i], axes[0]);
                float v = coord_axis(pts[i], axes[1]);
                int cu = static_cast<int>((u - u_min) * inv_du);
                int cv = static_cast<int>((v - v_min) * inv_dv);
                cu = std::clamp(cu, 0, static_cast<int>(nu) - 1);
                cv = std::clamp(cv, 0, static_cast<int>(nv) - 1);
                counts[static_cast<size_t>(cu) * nv + cv]++;
            }
            uint32_t non_empty = 0;
            uint32_t max_cell = 0;
            for (uint32_t c : counts) {
                if (c > 0) {
                    non_empty++;
                    if (c > max_cell) max_cell = c;
                }
            }
            double fill_ratio = static_cast<double>(non_empty) / static_cast<double>(nu * nv);
            double mean_non_empty = non_empty > 0 ? static_cast<double>(count) / static_cast<double>(non_empty) : count;
            double diag = std::sqrt(static_cast<double>(eu) * eu +
                                    static_cast<double>(ev) * ev +
                                    static_cast<double>(ew) * ew);

            if (fill_ratio >= 0.45 &&
                max_cell <= std::max<uint32_t>(64, static_cast<uint32_t>(4.0 * mean_non_empty)) &&
                diag <= 1.2) {
                choose_grid = true;
            }
        }
    }

    if (choose_grid) {
        desc.layout_kind = static_cast<uint8_t>(LayoutKind::GRID_CELLS);
        stats.regions_grid++;

        size_t ncells = static_cast<size_t>(nu) * nv;
        std::vector<uint32_t> counts(ncells, 0);
        for (uint32_t i = start; i < start + count; ++i) {
            int cu = std::clamp(static_cast<int>((coord_axis(pts[i], axes[0]) - u_min) * inv_du), 0, static_cast<int>(nu) - 1);
            int cv = std::clamp(static_cast<int>((coord_axis(pts[i], axes[1]) - v_min) * inv_dv), 0, static_cast<int>(nv) - 1);
            counts[static_cast<size_t>(cu) * nv + cv]++;
        }

        std::vector<uint32_t> offsets(ncells, 0);
        uint32_t cur = start;
        for (size_t c = 0; c < ncells; ++c) {
            offsets[c] = cur;
            cur += counts[c];
        }

        std::vector<uint32_t> write_pos = offsets;
        std::vector<PointRecord> tmp(count);
        for (uint32_t i = start; i < start + count; ++i) {
            int cu = std::clamp(static_cast<int>((coord_axis(pts[i], axes[0]) - u_min) * inv_du), 0, static_cast<int>(nu) - 1);
            int cv = std::clamp(static_cast<int>((coord_axis(pts[i], axes[1]) - v_min) * inv_dv), 0, static_cast<int>(nv) - 1);
            size_t cell = static_cast<size_t>(cu) * nv + cv;
            tmp[write_pos[cell] - start] = pts[i];
            write_pos[cell]++;
        }
        std::memcpy(&pts[start], tmp.data(), count * sizeof(PointRecord));

        GridHeader gh{};
        gh.axis_u = axes[0];
        gh.axis_v = axes[1];
        gh.axis_w = axes[2];
        gh.pad0 = 0;
        gh.nu = nu;
        gh.nv = nv;
        gh.u_min = u_min;
        gh.v_min = v_min;
        gh.du = du;
        gh.dv = dv;
        gh.inv_du = inv_du;
        gh.inv_dv = inv_dv;
        gh.pad1 = 0;

        std::vector<GridCell> cells(ncells);
        for (size_t c = 0; c < ncells; ++c) {
            cells[c].start = offsets[c];
            cells[c].count = counts[c];
            if (counts[c] > 0) {
                uint64_t cmask = 0;
                cells[c].aabb = compute_aabb(pts.data(), offsets[c], counts[c], cmask);
                cells[c].token_mask = cmask;
            } else {
                cells[c].aabb = AABB::empty();
                cells[c].token_mask = 0;
            }
        }

        append_bytes(region_data, &gh, sizeof(GridHeader));
        append_bytes(region_data, cells.data(), cells.size() * sizeof(GridCell));
    } else {
        desc.layout_kind = static_cast<uint8_t>(LayoutKind::BVH_TREE);
        stats.regions_bvh++;

        std::vector<BvhNode> nodes;
        nodes.reserve(std::max<size_t>(4, count / 12));
        build_bvh_recursive(pts, start, count, nodes);

        BvhHeader bh{static_cast<uint32_t>(nodes.size()), 0};
        append_bytes(region_data, &bh, sizeof(BvhHeader));
        append_bytes(region_data, nodes.data(), nodes.size() * sizeof(BvhNode));
    }
}

inline int32_t build_coarse_recursive(CompiledSpatialIndex& idx,
                                      uint32_t start,
                                      uint32_t count,
                                      uint32_t region_max,
                                      ForceMode mode,
                                      CompilerStats& stats) {
    int32_t node_idx = static_cast<int32_t>(idx.coarse_nodes.size());
    idx.coarse_nodes.emplace_back();

    uint64_t mask = 0;
    AABB box = compute_aabb(idx.points.data(), start, count, mask);
    float max_ext = 0.0f;
    uint8_t axis = longest_axis(box, max_ext);

    if (count <= region_max || max_ext < 2e-6f) {
        int32_t reg_idx = static_cast<int32_t>(idx.regions.size());
        idx.regions.emplace_back();
        compile_region(idx.points, start, count, box, mask, mode,
                       idx.regions[reg_idx], idx.region_data, stats);

        idx.coarse_nodes[node_idx].aabb = box;
        idx.coarse_nodes[node_idx].token_mask = mask;
        idx.coarse_nodes[node_idx].left = ~reg_idx;
        idx.coarse_nodes[node_idx].right = 0;
        idx.coarse_nodes[node_idx].pad = 0;
        return node_idx;
    }

    uint32_t mid = count / 2;
    std::nth_element(idx.points.begin() + start,
                     idx.points.begin() + start + mid,
                     idx.points.begin() + start + count,
                     [axis](const PointRecord& a, const PointRecord& b) {
                         return coord_axis(a, axis) < coord_axis(b, axis);
                     });

    int32_t lchild = build_coarse_recursive(idx, start, mid, region_max, mode, stats);
    int32_t rchild = build_coarse_recursive(idx, start + mid, count - mid, region_max, mode, stats);

    idx.coarse_nodes[node_idx].aabb = box;
    idx.coarse_nodes[node_idx].token_mask = mask;
    idx.coarse_nodes[node_idx].left = lchild;
    idx.coarse_nodes[node_idx].right = rchild;
    idx.coarse_nodes[node_idx].pad = 0;
    return node_idx;
}

}  // namespace detail

inline CompiledSpatialIndex compile_spatial_index(std::vector<PointRecord> pts,
                                                  ForceMode mode,
                                                  CompilerStats& stats) {
    CompiledSpatialIndex idx;
    idx.points = std::move(pts);
    if (idx.points.empty()) return idx;

    uint32_t region_max = static_cast<uint32_t>(
        std::clamp<size_t>(idx.points.size() / 16, 256, 4096));
    detail::build_coarse_recursive(idx, 0, static_cast<uint32_t>(idx.points.size()),
                                   region_max, mode, stats);
    return idx;
}

inline uint64_t write_spatial_index(std::ofstream& out, const CompiledSpatialIndex& idx) {
    uint64_t header_pos = static_cast<uint64_t>(out.tellp());
    SpatialIndexHeader sh{};
    sh.num_points = idx.points.size();
    sh.num_coarse_nodes = idx.coarse_nodes.size();
    sh.num_regions = idx.regions.size();
    sh.reserved = 0;

    // Reserve header space
    out.write(reinterpret_cast<const char*>(&sh), sizeof(SpatialIndexHeader));

    sh.points_offset = static_cast<uint64_t>(out.tellp());
    if (!idx.points.empty()) {
        out.write(reinterpret_cast<const char*>(idx.points.data()),
                  idx.points.size() * sizeof(PointRecord));
    }

    sh.coarse_nodes_offset = static_cast<uint64_t>(out.tellp());
    if (!idx.coarse_nodes.empty()) {
        out.write(reinterpret_cast<const char*>(idx.coarse_nodes.data()),
                  idx.coarse_nodes.size() * sizeof(CoarseNode));
    }

    sh.regions_offset = static_cast<uint64_t>(out.tellp());
    if (!idx.regions.empty()) {
        out.write(reinterpret_cast<const char*>(idx.regions.data()),
                  idx.regions.size() * sizeof(RegionDesc));
    }

    sh.region_data_offset = static_cast<uint64_t>(out.tellp());
    if (!idx.region_data.empty()) {
        out.write(reinterpret_cast<const char*>(idx.region_data.data()),
                  idx.region_data.size());
    }

    uint64_t end_pos = static_cast<uint64_t>(out.tellp());
    // Pad to 8-byte boundary
    uint64_t pad = (8 - (end_pos % 8)) % 8;
    if (pad > 0) {
        char zeros[8] = {0};
        out.write(zeros, pad);
        end_pos += pad;
    }

    out.seekp(static_cast<std::streamoff>(header_pos));
    out.write(reinterpret_cast<const char*>(&sh), sizeof(SpatialIndexHeader));
    out.seekp(static_cast<std::streamoff>(end_pos));
    return header_pos;
}

inline void build_index_file(const std::string& points_path, const std::string& index_path) {
    ForceMode mode = get_force_mode();

    FILE* fp = std::fopen(points_path.c_str(), "rb");
    if (!fp) {
        throw std::runtime_error("Cannot open points file: " + points_path);
    }

    // Read entire file into memory for fast parsing
    std::fseek(fp, 0, SEEK_END);
    long fsize = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);
    std::string content;
    if (fsize > 0) {
        content.resize(static_cast<size_t>(fsize));
        size_t nread = std::fread(content.data(), 1, static_cast<size_t>(fsize), fp);
        content.resize(nread);
    }
    std::fclose(fp);

    // Parse rows
    std::vector<PointRecord> raw_points;
    raw_points.reserve(std::max<size_t>(1024, content.size() / 36));
    std::unordered_map<std::string, uint32_t> temp_tok_map;
    std::vector<std::string> temp_tok_names;
    std::vector<uint64_t> temp_tok_counts;

    const char* p = content.data();
    const char* end = p + content.size();
    while (p < end) {
        while (p < end && (*p == '\n' || *p == '\r')) ++p;
        if (p >= end) break;

        char* next = nullptr;
        uint64_t id = std::strtoull(p, &next, 10);
        if (next == p) break;
        p = next;
        while (p < end && *p == '\t') ++p;

        double lat = std::strtod(p, &next);
        p = next;
        while (p < end && *p == '\t') ++p;

        double lon = std::strtod(p, &next);
        p = next;
        while (p < end && *p == '\t') ++p;

        const char* tok_start = p;
        while (p < end && *p != '\n' && *p != '\r' && *p != '\t') ++p;
        std::string tok(tok_start, static_cast<size_t>(p - tok_start));

        canonicalize_latlon(lat, lon);
        double xd, yd, zd;
        latlon_to_unit_double(lat, lon, xd, yd, zd);

        auto it = temp_tok_map.find(tok);
        uint32_t tid;
        if (it == temp_tok_map.end()) {
            tid = static_cast<uint32_t>(temp_tok_names.size());
            temp_tok_map.emplace(tok, tid);
            temp_tok_names.push_back(std::move(tok));
            temp_tok_counts.push_back(1);
        } else {
            tid = it->second;
            temp_tok_counts[tid]++;
        }

        PointRecord rec{};
        rec.lat = lat;
        rec.lon = lon;
        rec.id = id;
        rec.x = static_cast<float>(xd);
        rec.y = static_cast<float>(yd);
        rec.z = static_cast<float>(zd);
        rec.token_id = tid;
        raw_points.push_back(rec);
    }

    uint64_t N = raw_points.size();
    uint64_t T = temp_tok_names.size();

    // Reassign token_ids in descending order of frequency so top-63 get dedicated bitmask bits
    std::vector<uint32_t> freq_order(T);
    for (uint32_t i = 0; i < T; ++i) freq_order[i] = i;
    std::sort(freq_order.begin(), freq_order.end(), [&](uint32_t a, uint32_t b) {
        if (temp_tok_counts[a] != temp_tok_counts[b]) return temp_tok_counts[a] > temp_tok_counts[b];
        return temp_tok_names[a] < temp_tok_names[b];
    });

    std::vector<uint32_t> old_to_new(T);
    std::vector<std::string> tok_names(T);
    std::vector<uint64_t> tok_counts(T);
    for (uint32_t new_id = 0; new_id < T; ++new_id) {
        uint32_t old_id = freq_order[new_id];
        old_to_new[old_id] = new_id;
        tok_names[new_id] = std::move(temp_tok_names[old_id]);
        tok_counts[new_id] = temp_tok_counts[old_id];
    }

    for (auto& rec : raw_points) {
        rec.token_id = old_to_new[rec.token_id];
    }

    // Decide per-token access path
    CompilerStats stats{};
    std::vector<TokenPlan> tok_plans(T, TokenPlan::MAIN_FILTERED);
    constexpr uint64_t FLAT_POSTING_THRESHOLD = 256;
    uint64_t dedicated_max = static_cast<uint64_t>(static_cast<double>(N) * 0.35);

    if (mode != ForceMode::NO_TOKEN_INDEX) {
        for (uint32_t tid = 0; tid < T; ++tid) {
            uint64_t c = tok_counts[tid];
            if (c <= FLAT_POSTING_THRESHOLD) {
                tok_plans[tid] = TokenPlan::POSTING_FLAT;
                stats.tokens_flat++;
            } else if (c <= dedicated_max) {
                tok_plans[tid] = TokenPlan::POSTING_SPATIAL;
                stats.tokens_spatial++;
            } else {
                tok_plans[tid] = TokenPlan::MAIN_FILTERED;
                stats.tokens_filtered++;
            }
        }
    } else {
        stats.tokens_filtered = T;
    }

    // Group points for tokens that get dedicated postings or dedicated spatial indexes
    std::vector<std::vector<PointRecord>> tok_buckets(T);
    for (uint32_t tid = 0; tid < T; ++tid) {
        if (tok_plans[tid] != TokenPlan::MAIN_FILTERED) {
            tok_buckets[tid].reserve(tok_counts[tid]);
        }
    }
    for (const auto& rec : raw_points) {
        if (tok_plans[rec.token_id] != TokenPlan::MAIN_FILTERED) {
            tok_buckets[rec.token_id].push_back(rec);
        }
    }

    // Compile main spatial index
    CompiledSpatialIndex main_index = compile_spatial_index(std::move(raw_points), mode, stats);

    // Build lexicographically sorted TokenEntry table
    std::vector<uint32_t> lex_order(T);
    for (uint32_t i = 0; i < T; ++i) lex_order[i] = i;
    std::sort(lex_order.begin(), lex_order.end(), [&](uint32_t a, uint32_t b) {
        return tok_names[a] < tok_names[b];
    });

    std::string packed_strings;
    std::vector<TokenEntry> token_entries(T);
    std::vector<uint32_t> tid_to_entry_idx(T);
    for (uint32_t i = 0; i < T; ++i) {
        uint32_t tid = lex_order[i];
        tid_to_entry_idx[tid] = i;
        TokenEntry& te = token_entries[i];
        te.str_offset = static_cast<uint32_t>(packed_strings.size());
        te.str_len = static_cast<uint32_t>(tok_names[tid].size());
        te.token_id = tid;
        te.plan = static_cast<uint8_t>(tok_plans[tid]);
        te.mask_bit = static_cast<uint8_t>(tid < 63 ? tid : 63);
        te.reserved = 0;
        te.count = tok_counts[tid];
        te.payload_offset = 0;
        packed_strings.append(tok_names[tid]);
        packed_strings.push_back('\0');
    }

    // Write single-file index
    std::ofstream out(index_path, std::ios::binary | std::ios::trunc);
    if (!out) {
        throw std::runtime_error("Cannot open output index file: " + index_path);
    }

    FileHeader fh{};
    std::memcpy(fh.magic, FILE_MAGIC, 8);
    fh.num_points = N;
    fh.num_tokens = T;
    out.write(reinterpret_cast<const char*>(&fh), sizeof(FileHeader));

    // Write main spatial index
    fh.main_index_offset = write_spatial_index(out, main_index);

    // Write dedicated token payloads
    for (uint32_t tid = 0; tid < T; ++tid) {
        uint32_t eidx = tid_to_entry_idx[tid];
        if (tok_plans[tid] == TokenPlan::POSTING_FLAT) {
            uint64_t pos = static_cast<uint64_t>(out.tellp());
            token_entries[eidx].payload_offset = pos;
            if (!tok_buckets[tid].empty()) {
                out.write(reinterpret_cast<const char*>(tok_buckets[tid].data()),
                          tok_buckets[tid].size() * sizeof(PointRecord));
            }
            tok_buckets[tid].clear();
            tok_buckets[tid].shrink_to_fit();
        } else if (tok_plans[tid] == TokenPlan::POSTING_SPATIAL) {
            CompiledSpatialIndex sub = compile_spatial_index(std::move(tok_buckets[tid]), mode, stats);
            token_entries[eidx].payload_offset = write_spatial_index(out, sub);
        }
    }

    // Pad to 8-byte boundary before token table
    uint64_t pos = static_cast<uint64_t>(out.tellp());
    uint64_t pad = (8 - (pos % 8)) % 8;
    if (pad > 0) {
        char zeros[8] = {0};
        out.write(zeros, pad);
    }

    fh.token_table_offset = static_cast<uint64_t>(out.tellp());
    if (!token_entries.empty()) {
        out.write(reinterpret_cast<const char*>(token_entries.data()),
                  token_entries.size() * sizeof(TokenEntry));
    }

    fh.token_strings_offset = static_cast<uint64_t>(out.tellp());
    if (!packed_strings.empty()) {
        out.write(packed_strings.data(), packed_strings.size());
    }

    fh.stats_regions_flat = stats.regions_flat;
    fh.stats_regions_grid = stats.regions_grid;
    fh.stats_regions_bvh = stats.regions_bvh;
    fh.stats_tokens_flat = stats.tokens_flat;
    fh.stats_tokens_spatial = stats.tokens_spatial;
    fh.stats_tokens_filtered = stats.tokens_filtered;

    out.seekp(0);
    out.write(reinterpret_cast<const char*>(&fh), sizeof(FileHeader));
    out.flush();
    if (!out) {
        throw std::runtime_error("Failed writing index file: " + index_path);
    }
}

}  // namespace gt2
