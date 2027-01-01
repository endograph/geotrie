#include "api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <queue>
#include <vector>

namespace curve {
namespace {

// ============================================================================
// Compile-time 4-state Hilbert LUTs (1-level and 4-level, zero mutable globals)
// ============================================================================
struct HilbertTables {
    uint8_t dec1_xy[4][4]{
        {0, 1, 3, 2}, // state 0: (0,0),(0,1),(1,1),(1,0)  [BL -> BR]
        {0, 2, 3, 1}, // state 1: (0,0),(1,0),(1,1),(0,1)  [BL -> TL]
        {3, 2, 0, 1}, // state 2: (1,1),(1,0),(0,0),(0,1)  [TR -> TL]
        {3, 1, 0, 2}, // state 3: (1,1),(0,1),(0,0),(1,0)  [TR -> BR]
    };
    uint8_t dec1_ns[4][4]{
        {1, 0, 0, 3},
        {0, 1, 1, 2},
        {3, 2, 2, 1},
        {2, 3, 3, 0},
    };
    uint8_t enc1[4][4]{};
    uint8_t dec1[4][4]{};
    uint16_t enc4[4][256]{};
    uint16_t dec4[4][256]{};

    constexpr HilbertTables() {
        for (uint8_t s = 0; s < 4; ++s) {
            for (uint8_t q = 0; q < 4; ++q) {
                uint8_t xy = dec1_xy[s][q];
                uint8_t ns = dec1_ns[s][q];
                dec1[s][q] = static_cast<uint8_t>((ns << 2) | xy);
                enc1[s][xy] = static_cast<uint8_t>((ns << 2) | q);
            }
        }
        for (uint8_t s0 = 0; s0 < 4; ++s0) {
            for (uint32_t x4 = 0; x4 < 16; ++x4) {
                for (uint32_t y4 = 0; y4 < 16; ++y4) {
                    uint8_t s = s0;
                    uint8_t h8 = 0;
                    for (int b = 3; b >= 0; --b) {
                        uint8_t xy = static_cast<uint8_t>((((x4 >> b) & 1u) << 1) | ((y4 >> b) & 1u));
                        uint8_t v = enc1[s][xy];
                        h8 = static_cast<uint8_t>((h8 << 2) | (v & 3u));
                        s = v >> 2;
                    }
                    uint32_t idx = (x4 << 4) | y4;
                    enc4[s0][idx] = static_cast<uint16_t>((uint16_t(s) << 8) | h8);
                    dec4[s0][h8] = static_cast<uint16_t>((uint16_t(s) << 8) | idx);
                }
            }
        }
    }
};

constexpr HilbertTables kHilbert{};

// ============================================================================
// Constants & Compact Node Layout
// ============================================================================
// Binary BSP node (4 bytes):
//   bit 31 == 1: square Hilbert leaf, bits 0..2 = orient ((h_state << 1) | h_rev)
//   bit 31 == 0: internal node
//     bit 30: axis (0 = X, 1 = Y)
//     bit 29: polarity (0 or 1)
//     bits 0..28: child0_idx (children live at child0_idx and child0_idx + 1)

constexpr uint32_t kLeafBit = 1u << 31;
constexpr uint32_t kAxisBit = 1u << 30;
constexpr uint32_t kPolBit = 1u << 29;
constexpr uint32_t kChildMask = (1u << 29) - 1u;

// L1-resident Pre-Folded Encode Prefix Table:
// 64 x 64 = 4096 entries x 4 bytes = 16 KiB!
// Every entry ALWAYS resolves exactly 6 levels of X and 6 levels of Y (depth 12):
//   bit 31 == 1 (direct Hilbert leaf hit — ZERO node array loads!):
//     bits  0..11: top 12 key bits
//     bits 12..14: Hilbert leaf orient at depth 12
//   bit 31 == 0 (internal square node at depth 12):
//     bits  0..11: top 12 key bits
//     bits 12..25: node_idx (up to 16383)
constexpr unsigned kEncGridBits = 6;
constexpr size_t kEncLutSize = 1u << (2 * kEncGridBits); // 4096

// L1-resident Pre-Folded Decode / Bounds Prefix Table:
// Top 12 key bits -> 4096 entries x 4 bytes = 16 KiB!
// Every entry ALWAYS resolves exact 6 X bits and 6 Y bits (depth 12):
//   bit 31 == 1 (direct Hilbert leaf hit — ZERO node array loads!):
//     bits  0.. 5: x_top6
//     bits  6..11: y_top6
//     bits 12..14: Hilbert leaf orient at depth 12
//   bit 31 == 0 (internal square node at depth 12):
//     bits  0.. 5: x_top6
//     bits  6..11: y_top6
//     bits 12..25: node_idx (up to 16383)
constexpr unsigned kDecLutBits = 12;
constexpr size_t kDecLutSize = 1u << kDecLutBits; // 4096

constexpr uint32_t kMaxQuadNodes = 4096; // <= 12288 binary nodes (< 16383)
constexpr uint32_t kMinQuadPoints = 64;

// ============================================================================
// Fast 4-Level Hilbert Square Codec (Exact for s in 0..32, depth 0..64)
// ============================================================================
inline uint64_t mask_bits(unsigned n) {
    return (n >= 64) ? ~uint64_t(0) : ((uint64_t(1) << n) - 1u);
}

// Fast specialized 26-bit Hilbert tail (for depth-12 direct leaf hits: 26 = 2 + 6*4)
inline uint64_t encode_hilbert_26(uint32_t x, uint32_t y, uint8_t state, uint8_t rev) {
    uint64_t h = 0;
    // Top 2 bits (bits 25, 24)
    {
        uint32_t xy = (((x >> 25) & 1u) << 1) | ((y >> 25) & 1u);
        uint8_t v = kHilbert.enc1[state][xy];
        h = v & 3u;
        state = v >> 2;
    }
    {
        uint32_t xy = (((x >> 24) & 1u) << 1) | ((y >> 24) & 1u);
        uint8_t v = kHilbert.enc1[state][xy];
        h = (h << 2) | (v & 3u);
        state = v >> 2;
    }
    // Remaining 24 bits = 6 unrolled 4-level LUT steps
    for (int shift = 20; shift >= 0; shift -= 4) {
        uint32_t idx = (((x >> shift) & 0xFu) << 4) | ((y >> shift) & 0xFu);
        uint16_t v = kHilbert.enc4[state][idx];
        h = (h << 8) | (v & 0xFFu);
        state = static_cast<uint8_t>(v >> 8);
    }
    if (rev) h ^= ((uint64_t(1) << 52) - 1u);
    return h;
}

inline void decode_hilbert_26(uint64_t h, uint8_t state, uint8_t rev,
                              uint32_t& x_out, uint32_t& y_out) {
    if (rev) h ^= ((uint64_t(1) << 52) - 1u);
    uint32_t x = 0, y = 0;
    {
        uint8_t v = kHilbert.dec1[state][(h >> 50) & 3u];
        x = (v >> 1) & 1u;
        y = v & 1u;
        state = v >> 2;
    }
    {
        uint8_t v = kHilbert.dec1[state][(h >> 48) & 3u];
        x = (x << 1) | ((v >> 1) & 1u);
        y = (y << 1) | (v & 1u);
        state = v >> 2;
    }
    for (int shift = 40; shift >= 0; shift -= 8) {
        uint16_t v = kHilbert.dec4[state][(h >> shift) & 0xFFu];
        x = (x << 4) | ((v >> 4) & 0xFu);
        y = (y << 4) | (v & 0xFu);
        state = static_cast<uint8_t>(v >> 8);
    }
    x_out = x;
    y_out = y;
}

inline uint64_t encode_hilbert_square(uint32_t x, uint32_t y, unsigned s, uint8_t state, uint8_t rev) {
    uint64_t h = 0;
    unsigned rem = s;
    while (rem >= 4) {
        rem -= 4;
        uint32_t idx = (((x >> rem) & 0xFu) << 4) | ((y >> rem) & 0xFu);
        uint16_t v = kHilbert.enc4[state][idx];
        h = (h << 8) | (v & 0xFFu);
        state = static_cast<uint8_t>(v >> 8);
    }
    while (rem > 0) {
        --rem;
        uint32_t xy = (((x >> rem) & 1u) << 1) | ((y >> rem) & 1u);
        uint8_t v = kHilbert.enc1[state][xy];
        h = (h << 2) | (v & 3u);
        state = v >> 2;
    }
    if (rev) {
        h ^= mask_bits(2 * s);
    }
    return h;
}

inline void decode_hilbert_square(uint64_t h, unsigned s, uint8_t state, uint8_t rev,
                                  uint32_t& x_out, uint32_t& y_out) {
    if (rev) {
        h ^= mask_bits(2 * s);
    }
    uint32_t x = 0, y = 0;
    unsigned rem = s;
    while (rem >= 4) {
        rem -= 4;
        uint32_t h8 = static_cast<uint32_t>((h >> (2 * rem)) & 0xFFu);
        uint16_t v = kHilbert.dec4[state][h8];
        x = (x << 4) | ((v >> 4) & 0xFu);
        y = (y << 4) | (v & 0xFu);
        state = static_cast<uint8_t>(v >> 8);
    }
    while (rem > 0) {
        --rem;
        uint32_t q = static_cast<uint32_t>((h >> (2 * rem)) & 3u);
        uint8_t v = kHilbert.dec1[state][q];
        x = (x << 1) | ((v >> 1) & 1u);
        y = (y << 1) | (v & 1u);
        state = v >> 2;
    }
    x_out = x;
    y_out = y;
}

inline void bounds_hilbert_tail(uint64_t key, unsigned leaf_depth, unsigned target_depth,
                                unsigned& cx, unsigned& cy,
                                uint32_t& x_lo, uint32_t& y_lo, uint8_t orient) {
    unsigned rem_d = target_depth - leaf_depth;
    if (rem_d == 0) return;

    unsigned bit_pos = 64 - leaf_depth;
    uint8_t state = orient >> 1;
    uint8_t h_rev = orient & 1u;

    while (rem_d >= 8) {
        bit_pos -= 8;
        rem_d -= 8;
        uint32_t h8 = static_cast<uint32_t>((key >> bit_pos) & 0xFFu);
        if (h_rev) h8 ^= 0xFFu;
        uint16_t v = kHilbert.dec4[state][h8];
        x_lo |= static_cast<uint32_t>((v >> 4) & 0xFu) << (28 - cx);
        y_lo |= static_cast<uint32_t>(v & 0xFu) << (28 - cy);
        cx += 4;
        cy += 4;
        state = static_cast<uint8_t>(v >> 8);
    }
    while (rem_d >= 2) {
        bit_pos -= 2;
        rem_d -= 2;
        uint32_t q = static_cast<uint32_t>((key >> bit_pos) & 3u);
        if (h_rev) q ^= 3u;
        uint8_t v = kHilbert.dec1[state][q];
        x_lo |= static_cast<uint32_t>((v >> 1) & 1u) << (31 - cx);
        y_lo |= static_cast<uint32_t>(v & 1u) << (31 - cy);
        cx += 1;
        cy += 1;
        state = v >> 2;
    }
    if (rem_d == 1) {
        bit_pos -= 1;
        uint32_t b = static_cast<uint32_t>((key >> bit_pos) & 1u) ^ h_rev;
        uint32_t cbit = b ^ (state >> 1);
        if ((state & 1u) == 0) {
            x_lo |= cbit << (31 - cx);
            cx += 1;
        } else {
            y_lo |= cbit << (31 - cy);
            cy += 1;
        }
    }
}

// ============================================================================
// Exact Seam-Weighted Quad-DP Compiler
// ============================================================================

struct BuildBox {
    uint32_t x0, x1, y0, y1;
};

inline bool disk_intersects_box(const Window& w, const BuildBox& b) {
    uint64_t dx = 0;
    if (w.center.x < b.x0) dx = uint64_t(b.x0) - w.center.x;
    else if (w.center.x > b.x1) dx = uint64_t(w.center.x) - b.x1;

    uint64_t dy = 0;
    if (w.center.y < b.y0) dy = uint64_t(b.y0) - w.center.y;
    else if (w.center.y > b.y1) dy = uint64_t(w.center.y) - b.y1;

    uint64_t r = w.radius;
    __uint128_t d2 = __uint128_t(dx) * dx + __uint128_t(dy) * dy;
    __uint128_t r2 = __uint128_t(r) * r;
    return d2 <= r2;
}

struct QuadNode {
    uint32_t x0 = 0, y0 = 0;
    uint8_t level = 0;
    bool is_leaf = true;
    uint32_t child[4]{0, 0, 0, 0}; // 0=BL, 1=TL, 2=BR, 3=TR
    uint32_t pt_begin = 0, pt_end = 0;
    BuildBox data_box{0, 0, 0, 0};
    double seam_w[4]{0.0, 0.0, 0.0, 0.0}; // 0=bottom, 1=top, 2=left, 3=right
    uint8_t chosen_orient = 0;
};

struct UShape {
    uint8_t q[4];
    uint8_t broken_seam;
    uint8_t step_seam[3];
    uint8_t axis;
    uint8_t pol_root;
    uint8_t pol_k0;
    uint8_t pol_k1;
    uint8_t hilbert_child[4];
};

constexpr UShape kUShapes[8] = {
    {{0, 1, 3, 2}, 0, {2, 1, 3}, 0, 0, 0, 1, {2, 0, 0, 6}},
    {{2, 3, 1, 0}, 0, {3, 1, 2}, 0, 1, 0, 1, {7, 1, 1, 3}},
    {{0, 2, 3, 1}, 2, {0, 3, 1}, 1, 0, 0, 1, {0, 2, 2, 4}},
    {{1, 3, 2, 0}, 2, {1, 3, 0}, 1, 1, 0, 1, {5, 3, 3, 1}},
    {{3, 2, 0, 1}, 1, {3, 0, 2}, 0, 1, 1, 0, {6, 4, 4, 2}},
    {{1, 0, 2, 3}, 1, {2, 0, 3}, 0, 0, 1, 0, {3, 5, 5, 7}},
    {{3, 1, 0, 2}, 3, {1, 2, 0}, 1, 1, 1, 0, {4, 6, 6, 0}},
    {{2, 0, 1, 3}, 3, {0, 2, 1}, 1, 0, 1, 0, {1, 7, 7, 5}},
};

constexpr uint8_t kStateIn[8] = {0, 2, 0, 1, 3, 1, 3, 2};
constexpr uint8_t kStateOut[8] = {2, 0, 1, 0, 1, 3, 2, 3};

constexpr double corner_step_penalty(uint8_t qa, uint8_t out_c, uint8_t qb, uint8_t in_c) {
    int ax = ((qa >> 1) * 2) + (out_c >> 1);
    int ay = ((qa & 1) * 2) + (out_c & 1);
    int bx = ((qb >> 1) * 2) + (in_c >> 1);
    int by = ((qb & 1) * 2) + (in_c & 1);
    int d1 = (ax > bx ? ax - bx : bx - ax) + (ay > by ? ay - by : by - ay);
    if (d1 == 1) return 0.0; // exact edge-adjacent Hilbert touch
    if (d1 == 2) return 2.5; // discontinuous jump: only worth taking across empty/sparse seams
    return 5.0;
}

struct QuadDp {
    double cost[8];
    uint8_t child_st[8][4];
};

void run_quad_dp(std::vector<QuadNode>& qnodes) {
    const size_t N = qnodes.size();
    std::vector<QuadDp> dp(N);

    for (size_t idx = N; idx-- > 0;) {
        const QuadNode& nd = qnodes[idx];
        if (nd.is_leaf) {
            for (int st = 0; st < 8; ++st) dp[idx].cost[st] = 0.0;
            continue;
        }

        for (int st = 0; st < 8; ++st) {
            const UShape& u = kUShapes[st];
            double broken_cost = nd.seam_w[u.broken_seam];

            const double* c0 = dp[nd.child[u.q[0]]].cost;
            const double* c1 = dp[nd.child[u.q[1]]].cost;
            const double* c2 = dp[nd.child[u.q[2]]].cost;
            const double* c3 = dp[nd.child[u.q[3]]].cost;

            double best1[8];
            uint8_t prev1[8];
            double w01 = nd.seam_w[u.step_seam[0]];
            for (int s1 = 0; s1 < 8; ++s1) {
                double b = std::numeric_limits<double>::infinity();
                uint8_t p = 0;
                for (int s0 = 0; s0 < 8; ++s0) {
                    if (kStateIn[s0] != kStateIn[st]) continue;
                    double pen = corner_step_penalty(u.q[0], kStateOut[s0], u.q[1], kStateIn[s1]);
                    double tie = (s0 == u.hilbert_child[0]) ? 0.0 : 1e-6;
                    double v = c0[s0] + c1[s1] + pen * (w01 + 1e-3) + tie;
                    if (v < b) {
                        b = v;
                        p = static_cast<uint8_t>(s0);
                    }
                }
                best1[s1] = b;
                prev1[s1] = p;
            }

            double best2[8];
            uint8_t prev2[8];
            double w12 = nd.seam_w[u.step_seam[1]];
            for (int s2 = 0; s2 < 8; ++s2) {
                double b = std::numeric_limits<double>::infinity();
                uint8_t p = 0;
                for (int s1 = 0; s1 < 8; ++s1) {
                    double pen = corner_step_penalty(u.q[1], kStateOut[s1], u.q[2], kStateIn[s2]);
                    double tie = (s1 == u.hilbert_child[1]) ? 0.0 : 1e-6;
                    double v = best1[s1] + c2[s2] + pen * (w12 + 1e-3) + tie;
                    if (v < b) {
                        b = v;
                        p = static_cast<uint8_t>(s1);
                    }
                }
                best2[s2] = b;
                prev2[s2] = p;
            }

            double best_total = std::numeric_limits<double>::infinity();
            uint8_t best_s3 = 0, best_s2 = 0;
            double w23 = nd.seam_w[u.step_seam[2]];
            for (int s3 = 0; s3 < 8; ++s3) {
                if (kStateOut[s3] != kStateOut[st]) continue;
                double tie3 = (s3 == u.hilbert_child[3]) ? 0.0 : 1e-6;
                for (int s2 = 0; s2 < 8; ++s2) {
                    double pen = corner_step_penalty(u.q[2], kStateOut[s2], u.q[3], kStateIn[s3]);
                    double tie2 = (s2 == u.hilbert_child[2]) ? 0.0 : 1e-6;
                    double v = best2[s2] + c3[s3] + pen * (w23 + 1e-3) + tie2 + tie3;
                    if (v < best_total) {
                        best_total = v;
                        best_s3 = static_cast<uint8_t>(s3);
                        best_s2 = static_cast<uint8_t>(s2);
                    }
                }
            }

            dp[idx].cost[st] = broken_cost + best_total;
            uint8_t best_s1 = prev2[best_s2];
            uint8_t best_s0 = prev1[best_s1];
            dp[idx].child_st[st][0] = best_s0;
            dp[idx].child_st[st][1] = best_s1;
            dp[idx].child_st[st][2] = best_s2;
            dp[idx].child_st[st][3] = best_s3;
        }
    }

    uint8_t best_root = 0;
    double best_cost = std::numeric_limits<double>::infinity();
    for (uint8_t st = 0; st < 8; ++st) {
        if (dp[0].cost[st] < best_cost) {
            best_cost = dp[0].cost[st];
            best_root = st;
        }
    }

    struct StackItem {
        uint32_t idx;
        uint8_t st;
    };
    std::vector<StackItem> stack;
    stack.reserve(N);
    stack.push_back({0, best_root});
    while (!stack.empty()) {
        StackItem it = stack.back();
        stack.pop_back();
        QuadNode& nd = qnodes[it.idx];
        nd.chosen_orient = it.st;
        if (!nd.is_leaf) {
            const UShape& u = kUShapes[it.st];
            for (int k = 0; k < 4; ++k) {
                stack.push_back({nd.child[u.q[k]], dp[it.idx].child_st[it.st][k]});
            }
        }
    }

    // Peephole pass: collapse any quad node whose 4 children are leaves with
    // exact standard Hilbert child orientations into a single fast LUT leaf.
    for (size_t idx = N; idx-- > 0;) {
        QuadNode& nd = qnodes[idx];
        if (nd.is_leaf) continue;
        const UShape& u = kUShapes[nd.chosen_orient];
        bool all_hilbert = true;
        for (int k = 0; k < 4; ++k) {
            const QuadNode& ch = qnodes[nd.child[u.q[k]]];
            if (!ch.is_leaf || ch.chosen_orient != u.hilbert_child[k]) {
                all_hilbert = false;
                break;
            }
        }
        if (all_hilbert) {
            nd.is_leaf = true;
        }
    }
}

} // namespace

// ============================================================================
// Model Definition & Public API
// ============================================================================

struct Model {
    std::vector<uint32_t> nodes;
    std::array<uint32_t, kEncLutSize> enc_lut{};
    std::array<uint32_t, kDecLutSize> dec_lut{};
};

static void compile_prefix_tables(Model* m) {
    // 1. Pre-folded 16 KiB Encode Prefix Table (64 x 64 -> exact depth 12)
    const uint32_t grid_n = 1u << kEncGridBits;
    for (uint32_t gx = 0; gx < grid_n; ++gx) {
        for (uint32_t gy = 0; gy < grid_n; ++gy) {
            uint32_t node = 0;
            unsigned cx = 0, cy = 0;
            uint32_t prefix = 0;
            while (cx < kEncGridBits || cy < kEncGridBits) {
                uint32_t w = m->nodes[node];
                if (w & kLeafBit) {
                    // Square leaf reached at level cx == cy < 6: pre-fold remaining Hilbert levels!
                    uint8_t state = static_cast<uint8_t>((w >> 1) & 3u);
                    uint8_t rev = static_cast<uint8_t>(w & 1u);
                    unsigned rem = kEncGridBits - cx;
                    for (unsigned r = rem; r-- > 0;) {
                        uint32_t xy = (((gx >> r) & 1u) << 1) | ((gy >> r) & 1u);
                        uint8_t v = kHilbert.enc1[state][xy];
                        uint32_t q = (v & 3u) ^ (3u * rev);
                        prefix = (prefix << 2) | q;
                        state = v >> 2;
                    }
                    uint32_t orient_at_12 = (uint32_t(state) << 1) | rev;
                    m->enc_lut[(gx << kEncGridBits) | gy] =
                        kLeafBit | (orient_at_12 << 12) | (prefix & 0xFFFu);
                    goto next_enc;
                }
                uint32_t axis = (w >> 30) & 1u;
                uint32_t pol = (w >> 29) & 1u;
                uint32_t base = w & kChildMask;
                uint32_t cbit = axis ? ((gy >> (kEncGridBits - 1 - cy)) & 1u)
                                     : ((gx >> (kEncGridBits - 1 - cx)) & 1u);
                uint32_t kbit = cbit ^ pol;
                prefix = (prefix << 1) | kbit;
                cx += (axis ^ 1u);
                cy += axis;
                node = base + kbit;
            }
            {
                uint32_t w = m->nodes[node];
                if (w & kLeafBit) {
                    m->enc_lut[(gx << kEncGridBits) | gy] =
                        kLeafBit | ((w & 7u) << 12) | (prefix & 0xFFFu);
                } else {
                    m->enc_lut[(gx << kEncGridBits) | gy] =
                        ((node & 0x3FFFu) << 12) | (prefix & 0xFFFu);
                }
            }
        next_enc:;
        }
    }

    // 2. Pre-folded 16 KiB Decode / Bounds Prefix Table (top 12 key bits -> exact depth 12)
    for (uint32_t p = 0; p < kDecLutSize; ++p) {
        uint32_t node = 0;
        uint32_t xb = 0, yb = 0;
        unsigned d = 0;
        while (d < kDecLutBits) {
            uint32_t w = m->nodes[node];
            if (w & kLeafBit) {
                uint8_t state = static_cast<uint8_t>((w >> 1) & 3u);
                uint8_t rev = static_cast<uint8_t>(w & 1u);
                while (d < kDecLutBits) {
                    uint32_t q = ((p >> (kDecLutBits - 2 - d)) & 3u) ^ (3u * rev);
                    uint8_t v = kHilbert.dec1[state][q];
                    xb = (xb << 1) | ((v >> 1) & 1u);
                    yb = (yb << 1) | (v & 1u);
                    state = v >> 2;
                    d += 2;
                }
                uint32_t orient_at_12 = (uint32_t(state) << 1) | rev;
                m->dec_lut[p] = kLeafBit | (orient_at_12 << 12) | ((yb & 0x3Fu) << 6) | (xb & 0x3Fu);
                goto next_dec;
            }
            uint32_t axis = (w >> 30) & 1u;
            uint32_t pol = (w >> 29) & 1u;
            uint32_t base = w & kChildMask;
            uint32_t kbit = (p >> (kDecLutBits - 1 - d)) & 1u;
            uint32_t cbit = kbit ^ pol;
            if (axis) {
                yb = (yb << 1) | cbit;
            } else {
                xb = (xb << 1) | cbit;
            }
            node = base + kbit;
            ++d;
        }
        {
            uint32_t w = m->nodes[node];
            if (w & kLeafBit) {
                m->dec_lut[p] = kLeafBit | ((w & 7u) << 12) | ((yb & 0x3Fu) << 6) | (xb & 0x3Fu);
            } else {
                m->dec_lut[p] = ((node & 0x3FFFu) << 12) | ((yb & 0x3Fu) << 6) | (xb & 0x3Fu);
            }
        }
    next_dec:;
    }
}

Model* compile(const XY* points, size_t n, const Window* training, size_t count) {
    Model* m = new Model();

    if (points == nullptr || n == 0) {
        m->nodes.push_back(kLeafBit | 0u);
        compile_prefix_tables(m);
        return m;
    }

    std::vector<XY> pts(points, points + n);

    std::vector<Window> wins;
    double median_radius = 0.0;
    if (training != nullptr && count > 0) {
        constexpr size_t kMaxTrain = 4096;
        if (count <= kMaxTrain) {
            wins.assign(training, training + count);
        } else {
            wins.reserve(kMaxTrain);
            for (size_t i = 0; i < kMaxTrain; ++i) {
                wins.push_back(training[(i * count) / kMaxTrain]);
            }
        }
        std::vector<uint32_t> radii;
        radii.reserve(wins.size());
        for (const auto& w : wins) radii.push_back(w.radius);
        std::nth_element(radii.begin(), radii.begin() + radii.size() / 2, radii.end());
        median_radius = double(radii[radii.size() / 2]);
    }

    BuildBox root_box{UINT32_MAX, 0, UINT32_MAX, 0};
    for (const auto& p : pts) {
        if (p.x < root_box.x0) root_box.x0 = p.x;
        if (p.x > root_box.x1) root_box.x1 = p.x;
        if (p.y < root_box.y0) root_box.y0 = p.y;
        if (p.y > root_box.y1) root_box.y1 = p.y;
    }

    if (median_radius <= 0.0) {
        double dw = std::max(1.0, double(root_box.x1) - double(root_box.x0));
        double dh = std::max(1.0, double(root_box.y1) - double(root_box.y0));
        double pages = std::max(1.0, double(n) / 64.0);
        median_radius = 0.5 * std::sqrt((dw * dh) / pages);
    }

    const uint32_t max_splits = (kMaxQuadNodes - 1) / 4;
    const uint32_t leaf_min = std::max<uint32_t>(kMinQuadPoints, static_cast<uint32_t>(n / 1500));

    std::vector<QuadNode> qnodes;
    qnodes.reserve(std::min<size_t>(kMaxQuadNodes, (n / leaf_min) * 2 + 64));

    QuadNode root;
    root.x0 = 0;
    root.y0 = 0;
    root.level = 0;
    root.is_leaf = true;
    root.pt_begin = 0;
    root.pt_end = static_cast<uint32_t>(n);
    root.data_box = root_box;
    qnodes.push_back(root);

    std::vector<std::vector<uint32_t>> node_wins;
    node_wins.reserve(1024);
    {
        std::vector<uint32_t> root_w;
        root_w.reserve(wins.size());
        for (uint32_t i = 0; i < wins.size(); ++i) {
            if (disk_intersects_box(wins[i], root_box)) {
                root_w.push_back(i);
            }
        }
        node_wins.push_back(std::move(root_w));
    }

    struct HeapItem {
        uint32_t count;
        uint32_t idx;
        bool operator<(const HeapItem& o) const {
            if (count != o.count) return count < o.count;
            return idx > o.idx;
        }
    };
    std::priority_queue<HeapItem> pq;
    if (n > leaf_min) pq.push({static_cast<uint32_t>(n), 0});

    uint32_t splits = 0;
    std::vector<XY> tmp_pts;
    while (!pq.empty() && splits < max_splits) {
        uint32_t u = pq.top().idx;
        pq.pop();

        const uint8_t lvl = qnodes[u].level;
        const uint32_t pt_b = qnodes[u].pt_begin;
        const uint32_t pt_e = qnodes[u].pt_end;
        const uint32_t nu = pt_e - pt_b;
        if (nu <= leaf_min || lvl >= 20) continue;
        if (qnodes[u].data_box.x0 == qnodes[u].data_box.x1 &&
            qnodes[u].data_box.y0 == qnodes[u].data_box.y1) continue;

        const uint8_t shift = uint8_t(31 - lvl);
        const uint32_t half = uint32_t(1u) << shift;
        const uint32_t mid_x = qnodes[u].x0 + half;
        const uint32_t mid_y = qnodes[u].y0 + half;

        uint32_t cnt[4]{0, 0, 0, 0};
        BuildBox qbox[4];
        for (int q = 0; q < 4; ++q) qbox[q] = {UINT32_MAX, 0, UINT32_MAX, 0};

        const double r_band = std::max(1.0, std::min(median_radius, 0.5 * double(half)));
        double data_seam[4]{0.0, 0.0, 0.0, 0.0};

        for (uint32_t i = pt_b; i < pt_e; ++i) {
            const XY& p = pts[i];
            uint32_t bx = (p.x >> shift) & 1u;
            uint32_t by = (p.y >> shift) & 1u;
            uint32_t q = (bx << 1) | by;
            ++cnt[q];
            if (p.x < qbox[q].x0) qbox[q].x0 = p.x;
            if (p.x > qbox[q].x1) qbox[q].x1 = p.x;
            if (p.y < qbox[q].y0) qbox[q].y0 = p.y;
            if (p.y > qbox[q].y1) qbox[q].y1 = p.y;

            if (std::abs(double(p.x) - double(mid_x)) <= r_band) data_seam[by] += 1.0;
            if (std::abs(double(p.y) - double(mid_y)) <= r_band) data_seam[2 + bx] += 1.0;
        }

        uint32_t off[4] = {0, cnt[0], cnt[0] + cnt[1], cnt[0] + cnt[1] + cnt[2]};
        uint32_t cur[4] = {off[0], off[1], off[2], off[3]};
        tmp_pts.resize(nu);
        for (uint32_t i = pt_b; i < pt_e; ++i) {
            const XY& p = pts[i];
            uint32_t q = (((p.x >> shift) & 1u) << 1) | ((p.y >> shift) & 1u);
            tmp_pts[cur[q]++] = p;
        }
        std::memcpy(pts.data() + pt_b, tmp_pts.data(), nu * sizeof(XY));

        double q_seam[4]{0.0, 0.0, 0.0, 0.0};
        if (u < node_wins.size() && !node_wins[u].empty()) {
            for (uint32_t wi : node_wins[u]) {
                const Window& w = wins[wi];
                bool h0 = (cnt[0] > 0) && disk_intersects_box(w, qbox[0]);
                bool h1 = (cnt[1] > 0) && disk_intersects_box(w, qbox[1]);
                bool h2 = (cnt[2] > 0) && disk_intersects_box(w, qbox[2]);
                bool h3 = (cnt[3] > 0) && disk_intersects_box(w, qbox[3]);
                if (h0 && h2) q_seam[0] += 1.0;
                if (h1 && h3) q_seam[1] += 1.0;
                if (h0 && h1) q_seam[2] += 1.0;
                if (h2 && h3) q_seam[3] += 1.0;
            }
        }

        double data_scale = double(nu) / std::max(1.0, double(wins.size()));
        for (int e = 0; e < 4; ++e) {
            static constexpr uint8_t kSeamA[4] = {0, 1, 0, 2};
            static constexpr uint8_t kSeamB[4] = {2, 3, 1, 3};
            if (cnt[kSeamA[e]] == 0 || cnt[kSeamB[e]] == 0) {
                qnodes[u].seam_w[e] = 0.0;
            } else {
                qnodes[u].seam_w[e] = q_seam[e] * std::max(1.0, data_scale) + 0.35 * data_seam[e];
            }
        }

        uint32_t base_c = static_cast<uint32_t>(qnodes.size());
        uint32_t ux0 = qnodes[u].x0;
        uint32_t uy0 = qnodes[u].y0;
        qnodes[u].is_leaf = false;
        for (int q = 0; q < 4; ++q) {
            qnodes[u].child[q] = base_c + uint32_t(q);
            QuadNode ch;
            ch.x0 = ux0 + ((q >> 1) ? half : 0u);
            ch.y0 = uy0 + ((q & 1) ? half : 0u);
            ch.level = lvl + 1;
            ch.is_leaf = true;
            ch.pt_begin = pt_b + off[q];
            ch.pt_end = pt_b + off[q] + cnt[q];
            ch.data_box = qbox[q];
            qnodes.push_back(ch);
        }
        ++splits;

        if (node_wins.size() < qnodes.size()) node_wins.resize(qnodes.size());
        if (!node_wins[u].empty()) {
            auto pw = std::move(node_wins[u]);
            node_wins[u].clear();
            node_wins[u].shrink_to_fit();
            for (int q = 0; q < 4; ++q) {
                if (cnt[q] > leaf_min) {
                    for (uint32_t wi : pw) {
                        if (disk_intersects_box(wins[wi], qbox[q])) {
                            node_wins[base_c + uint32_t(q)].push_back(wi);
                        }
                    }
                }
            }
        }
        for (int q = 0; q < 4; ++q) {
            if (cnt[q] > leaf_min) pq.push({cnt[q], base_c + uint32_t(q)});
        }
    }

    run_quad_dp(qnodes);

    // Emit compact 4-byte binary BSP nodes
    std::vector<uint32_t> packed_nodes;
    packed_nodes.reserve(qnodes.size() * 3 + 4);
    packed_nodes.push_back(0);

    struct EmitItem {
        uint32_t q_idx;
        uint32_t b_idx;
    };
    std::vector<EmitItem> bfs;
    bfs.reserve(qnodes.size());
    bfs.push_back({0, 0});

    for (size_t head = 0; head < bfs.size(); ++head) {
        uint32_t qi = bfs[head].q_idx;
        uint32_t bi = bfs[head].b_idx;
        const QuadNode& qn = qnodes[qi];
        if (qn.is_leaf) {
            packed_nodes[bi] = kLeafBit | uint32_t(qn.chosen_orient & 7u);
        } else {
            const UShape& u = kUShapes[qn.chosen_orient];
            uint32_t half_base = static_cast<uint32_t>(packed_nodes.size());
            packed_nodes.push_back(0);
            packed_nodes.push_back(0);

            packed_nodes[bi] = (half_base & kChildMask) |
                               (u.axis ? kAxisBit : 0u) |
                               (u.pol_root ? kPolBit : 0u);

            uint32_t c0_base = static_cast<uint32_t>(packed_nodes.size());
            packed_nodes.push_back(0);
            packed_nodes.push_back(0);
            uint32_t c1_base = static_cast<uint32_t>(packed_nodes.size());
            packed_nodes.push_back(0);
            packed_nodes.push_back(0);

            uint32_t perp_axis = (u.axis ^ 1u) ? kAxisBit : 0u;
            packed_nodes[half_base] = (c0_base & kChildMask) | perp_axis |
                                      (u.pol_k0 ? kPolBit : 0u);
            packed_nodes[half_base + 1] = (c1_base & kChildMask) | perp_axis |
                                          (u.pol_k1 ? kPolBit : 0u);

            bfs.push_back({qn.child[u.q[0]], c0_base});
            bfs.push_back({qn.child[u.q[1]], c0_base + 1});
            bfs.push_back({qn.child[u.q[2]], c1_base});
            bfs.push_back({qn.child[u.q[3]], c1_base + 1});
        }
    }
    packed_nodes.shrink_to_fit();
    m->nodes = std::move(packed_nodes);

    compile_prefix_tables(m);
    return m;
}

uint64_t encode(const Model* m, XY p) {
    const uint32_t x = p.x;
    const uint32_t y = p.y;

    const uint32_t e = m->enc_lut[((x >> 26) << 6) | (y >> 26)];
    uint64_t key = e & 0xFFFu;
    if (e & kLeafBit) {
        uint8_t orient = static_cast<uint8_t>((e >> 12) & 7u);
        return (key << 52) | encode_hilbert_26(x, y, orient >> 1, orient & 1u);
    }

    uint32_t node = (e >> 12) & 0x3FFFu;
    unsigned cx = 6, cy = 6;
    const uint32_t* nodes = m->nodes.data();
    uint32_t w = nodes[node];
    while ((w & kLeafBit) == 0) {
        uint32_t axis = (w >> 30) & 1u;
        uint32_t pol = (w >> 29) & 1u;
        uint32_t base = w & kChildMask;
        uint32_t cbit = axis ? ((y >> (31 - cy)) & 1u) : ((x >> (31 - cx)) & 1u);
        uint32_t kbit = cbit ^ pol;
        key = (key << 1) | kbit;
        cx += (axis ^ 1u);
        cy += axis;
        node = base + kbit;
        w = nodes[node];
    }

    unsigned s = 32 - cx;
    if (s == 0) return key;
    uint8_t orient = static_cast<uint8_t>(w & 7u);
    return (key << (2 * s)) | encode_hilbert_square(x, y, s, orient >> 1, orient & 1u);
}

XY decode(const Model* m, uint64_t key) {
    const uint32_t e = m->dec_lut[key >> 52];
    uint32_t x = (e & 0x3Fu) << 26;
    uint32_t y = ((e >> 6) & 0x3Fu) << 26;
    if (e & kLeafBit) {
        uint8_t orient = static_cast<uint8_t>((e >> 12) & 7u);
        uint32_t xl = 0, yl = 0;
        decode_hilbert_26(key & ((uint64_t(1) << 52) - 1u), orient >> 1, orient & 1u, xl, yl);
        return {x | xl, y | yl};
    }

    uint32_t node = (e >> 12) & 0x3FFFu;
    unsigned cx = 6, cy = 6;
    const uint32_t* nodes = m->nodes.data();
    uint32_t w = nodes[node];
    while ((w & kLeafBit) == 0) {
        unsigned depth = cx + cy;
        uint32_t axis = (w >> 30) & 1u;
        uint32_t pol = (w >> 29) & 1u;
        uint32_t base = w & kChildMask;
        uint32_t kbit = static_cast<uint32_t>((key >> (63 - depth)) & 1u);
        uint32_t cbit = kbit ^ pol;
        if (axis) {
            y |= cbit << (31 - cy);
            ++cy;
        } else {
            x |= cbit << (31 - cx);
            ++cx;
        }
        node = base + kbit;
        w = nodes[node];
    }

    unsigned s = 32 - cx;
    if (s > 0) {
        uint32_t xl = 0, yl = 0;
        uint8_t orient = static_cast<uint8_t>(w & 7u);
        decode_hilbert_square(key & mask_bits(2 * s), s, orient >> 1, orient & 1u, xl, yl);
        x |= xl;
        y |= yl;
    }
    return {x, y};
}

Box bounds(const Model* m, uint64_t key, unsigned depth) {
    if (depth == 0) {
        return {{0u, 0u}, {0xFFFFFFFFu, 0xFFFFFFFFu}};
    }
    if (depth > 64) depth = 64;

    uint32_t node = 0;
    unsigned cx = 0, cy = 0;
    uint32_t x_lo = 0, y_lo = 0;

    if (depth >= kDecLutBits) {
        const uint32_t e = m->dec_lut[key >> 52];
        x_lo = (e & 0x3Fu) << 26;
        y_lo = ((e >> 6) & 0x3Fu) << 26;
        cx = 6;
        cy = 6;
        if (e & kLeafBit) {
            if (depth > 12) {
                bounds_hilbert_tail(key, 12, depth, cx, cy, x_lo, y_lo,
                                    static_cast<uint8_t>((e >> 12) & 7u));
            }
            uint32_t x_hi = x_lo + static_cast<uint32_t>(mask_bits(32 - cx));
            uint32_t y_hi = y_lo + static_cast<uint32_t>(mask_bits(32 - cy));
            return {{x_lo, y_lo}, {x_hi, y_hi}};
        }
        node = (e >> 12) & 0x3FFFu;
    }

    const uint32_t* nodes = m->nodes.data();
    uint32_t w = nodes[node];
    while ((cx + cy) < depth && (w & kLeafBit) == 0) {
        unsigned cur_d = cx + cy;
        uint32_t axis = (w >> 30) & 1u;
        uint32_t pol = (w >> 29) & 1u;
        uint32_t base = w & kChildMask;
        uint32_t kbit = static_cast<uint32_t>((key >> (63 - cur_d)) & 1u);
        uint32_t cbit = kbit ^ pol;
        if (axis) {
            y_lo |= cbit << (31 - cy);
            ++cy;
        } else {
            x_lo |= cbit << (31 - cx);
            ++cx;
        }
        node = base + kbit;
        w = nodes[node];
    }

    if ((cx + cy) < depth) {
        bounds_hilbert_tail(key, cx + cy, depth, cx, cy, x_lo, y_lo, static_cast<uint8_t>(w & 7u));
    }

    uint32_t x_hi = x_lo + static_cast<uint32_t>(mask_bits(32 - cx));
    uint32_t y_hi = y_lo + static_cast<uint32_t>(mask_bits(32 - cy));
    return {{x_lo, y_lo}, {x_hi, y_hi}};
}

size_t bytes(const Model* m) {
    if (!m) return 0;
    return sizeof(Model) + m->nodes.capacity() * sizeof(uint32_t);
}

void release(Model* m) {
    delete m;
}

} // namespace curve
