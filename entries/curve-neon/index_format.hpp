#pragma once

#include "geo.hpp"

#include <cstdint>
#include <cstring>

namespace geotrie {

constexpr char INDEX_MAGIC[8] = {'G', 'T', 'C', 'V', 'N', '0', '0', '1'};
constexpr uint32_t INDEX_VERSION = 1;
constexpr uint32_t LEAF_FLAG = 0x80000000u;
constexpr uint32_t NO_TREE = 0xFFFFFFFFu;
constexpr uint32_t DIRECT_SCAN_THRESHOLD = 64;

enum class CurveMode : uint32_t {
    AdaptiveSAHHilbert = 0,
    StandardS2Hilbert = 1,
    StandardMorton = 2,
};

struct alignas(8) IndexHeader {
    char magic[8];
    uint32_t version;
    uint32_t curve_mode;
    uint64_t num_points;
    uint64_t num_global_nodes;
    uint64_t num_tokens;
    uint64_t num_token_nodes;
    uint64_t token_str_bytes;

    uint64_t off_ids;
    uint64_t off_lats;
    uint64_t off_lons;
    uint64_t off_ux;
    uint64_t off_uy;
    uint64_t off_uz;
    uint64_t off_global_nodes;
    uint64_t off_tokens;
    uint64_t off_token_strs;
    uint64_t off_postings;
    uint64_t off_token_nodes;

    double avg_curve_step_m;
    uint64_t reserved;
};

static_assert(sizeof(IndexHeader) == 160, "IndexHeader size check");

struct CurveNode {
    AABB3f box;                 // 24 bytes
    uint32_t first;             // 4 bytes: child start (internal) or point/posting start (leaf)
    uint32_t count_or_children; // 4 bytes: MSB=1 => leaf (low 31 bits = count), MSB=0 => internal (low 31 bits = child count)

    inline bool is_leaf() const noexcept {
        return (count_or_children & LEAF_FLAG) != 0;
    }

    inline uint32_t count() const noexcept {
        return count_or_children & ~LEAF_FLAG;
    }
};

static_assert(sizeof(CurveNode) == 32, "CurveNode must be 32 bytes (2 per cache line)");

struct TokenEntry {
    uint32_t str_offset;
    uint32_t str_len;
    uint32_t posting_offset;
    uint32_t posting_count;
    uint32_t tree_root;
    uint32_t reserved;
};

static_assert(sizeof(TokenEntry) == 24, "TokenEntry size check");

inline uint64_t align8(uint64_t x) noexcept {
    return (x + 7ULL) & ~7ULL;
}

}  // namespace geotrie
