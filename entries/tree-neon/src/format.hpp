#pragma once

#include <cstdint>
#include <cstring>

namespace tree_neon {

constexpr char INDEX_MAGIC[8] = {'G', 'T', '2', 'T', 'R', 'E', 'E', '1'};
constexpr uint32_t INDEX_VERSION = 1;
constexpr uint32_t FLAG_IDS_U32 = 1u << 0;
constexpr uint32_t LEAF_SIZE = 32;
constexpr uint32_t TOKEN_TREE_THRESHOLD = 128;

// 128-byte cache-line-aligned 4-ary BVH node in SoA layout for SIMD evaluation.
// child_count[i] == 0: empty child slot
// (child_count[i] & 0x80000000u) != 0: internal child, child_ref[i] is node index
// else: leaf child, points are in [child_ref[i], child_ref[i] + child_count[i])
struct alignas(64) QBVHNode {
    float min_x[4];
    float max_x[4];
    float min_y[4];
    float max_y[4];
    float min_z[4];
    float max_z[4];
    uint32_t child_ref[4];
    uint32_t child_count[4];
};
static_assert(sizeof(QBVHNode) == 128, "QBVHNode must be 128 bytes");

constexpr uint32_t CHILD_INTERNAL_BIT = 0x80000000u;

// 32-byte open-addressing hash table entry for token lookup.
struct TokenEntry {
    uint64_t hash;      // 0 = empty slot; real hashes are forced non-zero
    uint32_t str_off;   // byte offset into token_strings
    uint32_t str_len;   // length of token string
    uint32_t count;     // number of points with this token
    uint32_t data_off;  // start offset in token_x/y/z/gidx (unused if shares_global)
    uint32_t root_node; // root node index in token_nodes (unused if !has_tree || shares_global)
    uint32_t flags;     // bit 0: has_tree, bit 1: shares_global
};
static_assert(sizeof(TokenEntry) == 32, "TokenEntry must be 32 bytes");

constexpr uint32_t TOKEN_FLAG_HAS_TREE = 1u << 0;
constexpr uint32_t TOKEN_FLAG_SHARES_GLOBAL = 1u << 1;

// 192-byte file header (aligned to 64 bytes).
struct alignas(64) IndexHeader {
    char magic[8];
    uint32_t version;
    uint32_t flags;
    uint32_t num_points;
    uint32_t num_tokens;
    uint32_t global_node_count;
    uint32_t global_root_is_leaf; // 1 if num_points <= LEAF_SIZE (and > 0)
    uint32_t hash_table_cap;      // power of 2
    uint32_t token_node_count;
    uint32_t token_pts_count;
    uint32_t token_strings_bytes;

    uint64_t off_global_nodes;
    uint64_t off_global_x;
    uint64_t off_global_y;
    uint64_t off_global_z;
    uint64_t off_exact_lat;
    uint64_t off_exact_lon;
    uint64_t off_exact_id;
    uint64_t off_token_table;
    uint64_t off_token_strings;
    uint64_t off_token_nodes;
    uint64_t off_token_x;
    uint64_t off_token_y;
    uint64_t off_token_z;
    uint64_t off_token_gidx;
    uint64_t total_file_bytes;
    uint64_t reserved;
};
static_assert(sizeof(IndexHeader) == 192, "IndexHeader must be 192 bytes");

static inline uint64_t hash_token(const char* s, size_t len) {
    // FNV-1a 64-bit, forced non-zero
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<unsigned char>(s[i]);
        h *= 1099511628211ULL;
    }
    return h == 0 ? 1ULL : h;
}

static inline uint64_t align64(uint64_t v) {
    return (v + 63ULL) & ~63ULL;
}

} // namespace tree_neon
