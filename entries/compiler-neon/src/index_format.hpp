#pragma once

#include "geo.hpp"
#include <cstdint>

namespace gt2 {

constexpr char FILE_MAGIC[8] = {'G', 'T', '2', 'C', '0', '0', '0', '1'};

enum class TokenPlan : uint8_t {
    POSTING_FLAT = 0,
    POSTING_SPATIAL = 1,
    MAIN_FILTERED = 2,
};

enum class LayoutKind : uint8_t {
    FLAT_LEAF = 0,
    GRID_CELLS = 1,
    BVH_TREE = 2,
};

struct alignas(8) FileHeader {
    char magic[8];
    uint64_t num_points;
    uint64_t num_tokens;
    uint64_t main_index_offset;
    uint64_t token_table_offset;
    uint64_t token_strings_offset;
    uint64_t stats_regions_flat;
    uint64_t stats_regions_grid;
    uint64_t stats_regions_bvh;
    uint64_t stats_tokens_flat;
    uint64_t stats_tokens_spatial;
    uint64_t stats_tokens_filtered;
};

struct alignas(8) TokenEntry {
    uint32_t str_offset;
    uint32_t str_len;
    uint32_t token_id;
    uint8_t plan;
    uint8_t mask_bit;
    uint16_t reserved;
    uint64_t count;
    uint64_t payload_offset;
};

struct alignas(8) PointRecord {
    double lat;
    double lon;
    uint64_t id;
    float x;
    float y;
    float z;
    uint32_t token_id;
};
static_assert(sizeof(PointRecord) == 40, "PointRecord must be 40 bytes");

struct alignas(8) SpatialIndexHeader {
    uint64_t num_points;
    uint64_t points_offset;
    uint64_t num_coarse_nodes;
    uint64_t coarse_nodes_offset;
    uint64_t num_regions;
    uint64_t regions_offset;
    uint64_t region_data_offset;
    uint64_t reserved;
};

struct alignas(8) CoarseNode {
    AABB aabb;             // 24 bytes
    uint64_t token_mask;   // 8 bytes
    int32_t left;          // >= 0: child node index; < 0: ~left is RegionDesc index
    int32_t right;         // right child node index if internal
    uint64_t pad;          // align to 48 bytes
};
static_assert(sizeof(CoarseNode) == 48, "CoarseNode must be 48 bytes");

struct alignas(8) RegionDesc {
    AABB aabb;             // 24 bytes
    uint64_t token_mask;   // 8 bytes
    uint32_t point_start;  // 4 bytes
    uint32_t point_count;  // 4 bytes
    uint64_t payload_offset; // 8 bytes (relative to region_data_offset)
    uint8_t layout_kind;   // 1 byte
    uint8_t pad[7];        // 7 bytes
};
static_assert(sizeof(RegionDesc) == 56, "RegionDesc must be 56 bytes");

struct alignas(8) GridHeader {
    uint8_t axis_u;
    uint8_t axis_v;
    uint8_t axis_w;
    uint8_t pad0;
    uint32_t nu;
    uint32_t nv;
    float u_min;
    float v_min;
    float du;
    float dv;
    float inv_du;
    float inv_dv;
    uint32_t pad1;
};
static_assert(sizeof(GridHeader) == 40, "GridHeader must be 40 bytes");

struct alignas(8) GridCell {
    AABB aabb;             // 24 bytes
    uint64_t token_mask;   // 8 bytes
    uint32_t start;        // 4 bytes (offset into SpatialIndex points[])
    uint32_t count;        // 4 bytes
};
static_assert(sizeof(GridCell) == 40, "GridCell must be 40 bytes");

struct alignas(8) BvhHeader {
    uint32_t num_nodes;
    uint32_t pad;
};
static_assert(sizeof(BvhHeader) == 8, "BvhHeader must be 8 bytes");

struct alignas(8) BvhNode {
    AABB aabb;             // 24 bytes
    uint64_t token_mask;   // 8 bytes
    int32_t left;          // >= 0: left child; < 0: leaf (~left = point_start)
    uint32_t right_or_count; // right child if internal; point_count if leaf
    uint64_t pad;          // align to 48 bytes
};
static_assert(sizeof(BvhNode) == 48, "BvhNode must be 48 bytes");

inline uint64_t token_bit(uint32_t token_id) {
    return (token_id < 63) ? (1ULL << token_id) : (1ULL << 63);
}

inline float coord_axis(const PointRecord& p, uint8_t axis) {
    return axis == 0 ? p.x : (axis == 1 ? p.y : p.z);
}

inline double coord_axis_d(double x, double y, double z, uint8_t axis) {
    return axis == 0 ? x : (axis == 1 ? y : z);
}

}  // namespace gt2
