#include "api.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#define GN_NEON 1
#else
#define GN_NEON 0
#endif

namespace {

static constexpr int LEAF_MAX = 32;           // leaves have 16..32 pts (avg ~24)
static constexpr int NBR_GROUPS = 3;          // 3 * 4 = 12 certified 1-hop neighbors
static constexpr int MAX_NBRS = NBR_GROUPS * 4;
static constexpr uint32_t INTERNAL_BIT = 0x80000000u;
static constexpr uint32_t AXIS_BIT     = 0x40000000u;
static constexpr uint32_t SUBGRID_BIT  = 0x40000000u;
static constexpr uint32_t HANDLE_MASK  = 0xBFFFFFFFu;
static constexpr uint32_t INVALID_NODE = 0xFFFFFFFFu;

struct BoxF {
    float minx, miny, minz;
    float maxx, maxy, maxz;
};

static inline float fl_down(double v) {
    float f = static_cast<float>(v);
    if (static_cast<double>(f) > v) f = std::nextafterf(f, -std::numeric_limits<float>::infinity());
    return std::nextafterf(f, -std::numeric_limits<float>::infinity());
}

static inline float fl_up(double v) {
    float f = static_cast<float>(v);
    if (static_cast<double>(f) < v) f = std::nextafterf(f, std::numeric_limits<float>::infinity());
    return std::nextafterf(f, std::numeric_limits<float>::infinity());
}

static inline uint32_t f2u(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

static inline float u2f(uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

// Conservative upper bound on 2 * |d2_f - d2_exact| for local-relative float32 coordinates
// (each axis error <= 2^-23 * (|q-c| + r_scale), with >2x safety factor).
static inline float d2_eps_rel(float d2f, float r_scale) {
    return 1.2e-6f * (d2f + r_scale * r_scale) + 1.0e-23f;
}

static inline BoxF box_union(const BoxF& a, const BoxF& b) {
    return {
        std::min(a.minx, b.minx), std::min(a.miny, b.miny), std::min(a.minz, b.minz),
        std::max(a.maxx, b.maxx), std::max(a.maxy, b.maxy), std::max(a.maxz, b.maxz)
    };
}

static inline double box_dist2_d(const BoxF& b, double qx, double qy, double qz) {
    double dx = 0.0;
    if (qx < static_cast<double>(b.minx)) dx = static_cast<double>(b.minx) - qx;
    else if (qx > static_cast<double>(b.maxx)) dx = qx - static_cast<double>(b.maxx);
    double dy = 0.0;
    if (qy < static_cast<double>(b.miny)) dy = static_cast<double>(b.miny) - qy;
    else if (qy > static_cast<double>(b.maxy)) dy = qy - static_cast<double>(b.maxy);
    double dz = 0.0;
    if (qz < static_cast<double>(b.minz)) dz = static_cast<double>(b.minz) - qz;
    else if (qz > static_cast<double>(b.maxz)) dz = qz - static_cast<double>(b.maxz);
    return (dx * dx + dy * dy) + dz * dz;
}

static inline int project_cube(double x, double y, double z, double& u, double& v) {
    double ax = std::fabs(x), ay = std::fabs(y), az = std::fabs(z);
    if (ax >= ay && ax >= az) {
        double inv = (ax > 0.0) ? (1.0 / ax) : 0.0;
        u = y * inv;
        v = z * inv;
        return x >= 0.0 ? 0 : 1;
    } else if (ay >= az) {
        double inv = (ay > 0.0) ? (1.0 / ay) : 0.0;
        u = x * inv;
        v = z * inv;
        return y >= 0.0 ? 2 : 3;
    } else {
        double inv = (az > 0.0) ? (1.0 / az) : 0.0;
        u = x * inv;
        v = y * inv;
        return z >= 0.0 ? 4 : 5;
    }
}

#if GN_NEON
static inline void sort4_vertical(float32x4_t& a, float32x4_t& b, float32x4_t& c, float32x4_t& d) {
    auto cswap = [](float32x4_t& x, float32x4_t& y) {
        float32x4_t lo = vminq_f32(x, y);
        float32x4_t hi = vmaxq_f32(x, y);
        x = lo; y = hi;
    };
    cswap(a, b); cswap(c, d);
    cswap(a, c); cswap(b, d);
    cswap(b, c);
}

static inline void transpose4x4(float32x4_t& a, float32x4_t& b, float32x4_t& c, float32x4_t& d) {
    float32x4x2_t t0 = vtrnq_f32(a, b);
    float32x4x2_t t1 = vtrnq_f32(c, d);
    a = vcombine_f32(vget_low_f32(t0.val[0]), vget_low_f32(t1.val[0]));
    b = vcombine_f32(vget_low_f32(t0.val[1]), vget_low_f32(t1.val[1]));
    c = vcombine_f32(vget_high_f32(t0.val[0]), vget_high_f32(t1.val[0]));
    d = vcombine_f32(vget_high_f32(t0.val[1]), vget_high_f32(t1.val[1]));
}

static inline float32x4_t rev4(float32x4_t v) {
    v = vrev64q_f32(v);
    return vextq_f32(v, v, 2);
}

static inline void bitonic_merge_8(float32x4_t& a, float32x4_t& b) {
    float32x4_t lo = vminq_f32(a, b);
    float32x4_t hi = vmaxq_f32(a, b);
    a = lo; b = hi;
    auto cswap2 = [](float32x4_t v) {
        float32x4_t s = vextq_f32(v, v, 2);
        float32x4_t l = vminq_f32(v, s);
        float32x4_t h = vmaxq_f32(v, s);
        return vcombine_f32(vget_low_f32(l), vget_high_f32(h));
    };
    a = cswap2(a);
    b = cswap2(b);
    auto cswap1 = [](float32x4_t v) {
        float32x4_t s = vrev64q_f32(v);
        float32x4_t l = vminq_f32(v, s);
        float32x4_t h = vmaxq_f32(v, s);
        return vtrnq_f32(l, h).val[0];
    };
    a = cswap1(a);
    b = cswap1(b);
}

static inline float kth10_and_lo8(float32x4_t a, float32x4_t b, float32x4_t c, float32x4_t d,
                                  float32x4_t& lo0, float32x4_t& lo1) {
    sort4_vertical(a, b, c, d);
    transpose4x4(a, b, c, d);
    b = rev4(b);
    bitonic_merge_8(a, b);
    d = rev4(d);
    bitonic_merge_8(c, d);
    float32x4_t rc = rev4(d);
    float32x4_t rd = rev4(c);
    lo0 = vminq_f32(a, rc);
    lo1 = vminq_f32(b, rd);
    float32x4_t hi0 = vmaxq_f32(a, rc);
    float32x4_t hi1 = vmaxq_f32(b, rd);
    bitonic_merge_8(hi0, hi1);
    return vgetq_lane_f32(hi0, 1);
}

static inline float kth10_of_16(float32x4_t a, float32x4_t b, float32x4_t c, float32x4_t d) {
    float32x4_t lo0, lo1;
    return kth10_and_lo8(a, b, c, d, lo0, lo1);
}

static inline uint32_t movemask_u32x4(uint32x4_t m) {
    static constexpr uint32_t kArr[4] = {1, 2, 4, 8};
    return vaddvq_u32(vandq_u32(m, vld1q_u32(kArr)));
}
#endif

static inline void sort10_u64(uint64_t a[10]) {
    auto cs = [&](int i, int j) {
        uint64_t ai = a[i], aj = a[j];
        a[i] = ai < aj ? ai : aj;
        a[j] = ai < aj ? aj : ai;
    };
    cs(0,5); cs(1,6); cs(2,7); cs(3,8); cs(4,9);
    cs(0,3); cs(5,8); cs(1,4); cs(6,9);
    cs(0,2); cs(3,6); cs(7,9);
    cs(0,1); cs(2,4); cs(5,7); cs(8,9);
    cs(1,2); cs(3,5); cs(4,6); cs(7,8);
    cs(1,3); cs(4,7); cs(2,5); cs(6,8);
    cs(2,3); cs(4,5); cs(6,7);
    cs(3,4); cs(5,6);
}

struct TreeNode {
    double split;
    uint32_t left_axis;
    uint32_t right;

    inline uint8_t axis() const { return (left_axis & AXIS_BIT) ? 1 : 0; }
    inline uint32_t left() const { return left_axis & HANDLE_MASK; }
};

struct alignas(16) NbrBox4 {
    float minx[4], miny[4], minz[4];
    float maxx[4], maxy[4], maxz[4];
    uint32_t leaf[4];
};

// Single co-located 64-byte aligned chunk per leaf:
//   [0 .. 63]   LeafHeader (64B)
//   [64 .. ]    float rx[stride], ry[stride], rz[stride], uint32_t id[stride]
//   [after pts] NbrBox4 nbrs[NBR_GROUPS]
struct alignas(64) LeafHeader {
    double cx, cy, cz;                // 24B
    float r;                          // 4B
    float thresh[NBR_GROUPS + 1];     // 16B
    uint32_t pt_off;                  // 4B
    uint16_t pt_cnt;                  // 2B
    uint16_t stride;                  // 2B
    uint32_t nbr_rel_off;             // 4B
    uint32_t pad[2];                  // 8B
};

struct FaceGrid {
    double u0, v0;
    double scale_u, scale_v;
    int G;
    uint32_t offset;
};

struct SubGrid {
    double u0, v0;
    double scale_u, scale_v;
    uint32_t offset;
};

struct BuildPt {
    double u, v;
    uint32_t orig_idx;
};

struct ExactHit {
    double d2;
    uint32_t id;
    inline bool operator<(const ExactHit& o) const {
        return (d2 != o.d2) ? (d2 < o.d2) : (id < o.id);
    }
};

struct ExactTop10 {
    ExactHit h[10];
    int cnt;

    inline void init() {
        cnt = 0;
        for (int i = 0; i < 10; i++) h[i] = {std::numeric_limits<double>::infinity(), UINT32_MAX};
    }

    inline void insert(double d2, uint32_t id) {
        if (d2 > h[9].d2 || (d2 == h[9].d2 && id >= h[9].id)) return;
        int i = 8;
        while (i >= 0 && (d2 < h[i].d2 || (d2 == h[i].d2 && id < h[i].id))) {
            h[i + 1] = h[i];
            i--;
        }
        h[i + 1] = {d2, id};
        if (cnt < 10) cnt++;
    }
};

struct Index {
    const Point* orig_pts = nullptr;
    size_t n = 0;
    bool small_mode = false;

    std::vector<uint8_t> chunk_blob;
    std::vector<uint32_t> chunk_off;
    std::vector<uint32_t> pt_orig_idx;

    std::vector<BoxF> leaf_pts_box;
    std::vector<TreeNode> nodes;
    std::vector<BoxF> node_pts_box;
    uint32_t face_root[6] = {INVALID_NODE, INVALID_NODE, INVALID_NODE,
                             INVALID_NODE, INVALID_NODE, INVALID_NODE};

    FaceGrid fgrid[6];
    std::vector<uint32_t> grid;
    std::vector<SubGrid> subgrids;
    std::vector<uint32_t> subgrid_data;

    struct NodeUV { double u0, u1, v0, v1; uint32_t leaf_cnt; };

    inline const LeafHeader* leaf_hdr(uint32_t leaf_idx) const {
        return reinterpret_cast<const LeafHeader*>(chunk_blob.data() + chunk_off[leaf_idx]);
    }
    inline LeafHeader* leaf_hdr_mut(uint32_t leaf_idx) {
        return reinterpret_cast<LeafHeader*>(chunk_blob.data() + chunk_off[leaf_idx]);
    }

    uint32_t build_subtree(int face, BuildPt* pts, uint32_t count, const Point* orig,
                           std::vector<NodeUV>& node_uv) {
        if (count <= LEAF_MAX) {
            return make_leaf(pts, count, orig);
        }
        double umin = pts[0].u, umax = pts[0].u;
        double vmin = pts[0].v, vmax = pts[0].v;
        for (uint32_t i = 1; i < count; i++) {
            if (pts[i].u < umin) umin = pts[i].u;
            if (pts[i].u > umax) umax = pts[i].u;
            if (pts[i].v < vmin) vmin = pts[i].v;
            if (pts[i].v > vmax) vmax = pts[i].v;
        }
        if (umax == umin && vmax == vmin) {
            return make_leaf(pts, count, orig);
        }
        uint8_t axis = ((umax - umin) >= (vmax - vmin)) ? 0 : 1;
        uint32_t mid = count / 2;
        double sp;
        if (axis == 0) {
            std::nth_element(pts, pts + mid, pts + count,
                             [](const BuildPt& a, const BuildPt& b) { return a.u < b.u; });
            sp = pts[mid].u;
            if (sp == umin || sp == umax) {
                sp = 0.5 * (umin + umax);
                auto it = std::partition(pts, pts + count,
                                         [sp](const BuildPt& a) { return a.u < sp; });
                mid = static_cast<uint32_t>(it - pts);
                if (mid == 0 || mid == count) return make_leaf(pts, count, orig);
            }
        } else {
            std::nth_element(pts, pts + mid, pts + count,
                             [](const BuildPt& a, const BuildPt& b) { return a.v < b.v; });
            sp = pts[mid].v;
            if (sp == vmin || sp == vmax) {
                sp = 0.5 * (vmin + vmax);
                auto it = std::partition(pts, pts + count,
                                         [sp](const BuildPt& a) { return a.v < sp; });
                mid = static_cast<uint32_t>(it - pts);
                if (mid == 0 || mid == count) return make_leaf(pts, count, orig);
            }
        }
        uint32_t node_idx = static_cast<uint32_t>(nodes.size());
        nodes.push_back({sp, axis ? AXIS_BIT : 0u, 0});
        node_pts_box.push_back({});
        node_uv.push_back({umin, umax, vmin, vmax, 0});
        uint32_t L = build_subtree(face, pts, mid, orig, node_uv);
        uint32_t R = build_subtree(face, pts + mid, count - mid, orig, node_uv);
        nodes[node_idx].left_axis = L | (axis ? AXIS_BIT : 0u);
        nodes[node_idx].right = R;
        const BoxF& lb = (L & INTERNAL_BIT) ? node_pts_box[L & ~INTERNAL_BIT] : leaf_pts_box[L];
        const BoxF& rb = (R & INTERNAL_BIT) ? node_pts_box[R & ~INTERNAL_BIT] : leaf_pts_box[R];
        node_pts_box[node_idx] = box_union(lb, rb);
        uint32_t lc = (L & INTERNAL_BIT) ? node_uv[L & ~INTERNAL_BIT].leaf_cnt : 1u;
        uint32_t rc = (R & INTERNAL_BIT) ? node_uv[R & ~INTERNAL_BIT].leaf_cnt : 1u;
        node_uv[node_idx].leaf_cnt = lc + rc;
        return node_idx | INTERNAL_BIT;
    }

    uint32_t make_leaf(const BuildPt* pts, uint32_t count, const Point* orig) {
        uint32_t leaf_idx = static_cast<uint32_t>(chunk_off.size());
        size_t off = (chunk_blob.size() + 63) & ~size_t(63);
        uint32_t stride = (count + 3u) & ~3u;
        size_t pts_bytes = static_cast<size_t>(stride) * (3 * sizeof(float) + sizeof(uint32_t));
        size_t nbr_rel = (sizeof(LeafHeader) + pts_bytes + 15) & ~size_t(15);
        size_t total_bytes = nbr_rel + NBR_GROUPS * sizeof(NbrBox4);
        chunk_blob.resize(off + total_bytes);
        chunk_off.push_back(static_cast<uint32_t>(off));

        uint8_t* base = chunk_blob.data() + off;
        LeafHeader* hdr = reinterpret_cast<LeafHeader*>(base);
        float* xs = reinterpret_cast<float*>(base + sizeof(LeafHeader));
        float* ys = xs + stride;
        float* zs = ys + stride;
        uint32_t* ids = reinterpret_cast<uint32_t*>(zs + stride);
        uint32_t pt_off = static_cast<uint32_t>(pt_orig_idx.size());

        double mnx = 2.0, mny = 2.0, mnz = 2.0;
        double mxx = -2.0, mxy = -2.0, mxz = -2.0;
        for (uint32_t i = 0; i < count; i++) {
            const Point& p = orig[pts[i].orig_idx];
            if (p.x < mnx) mnx = p.x;
            if (p.x > mxx) mxx = p.x;
            if (p.y < mny) mny = p.y;
            if (p.y > mxy) mxy = p.y;
            if (p.z < mnz) mnz = p.z;
            if (p.z > mxz) mxz = p.z;
        }
        double cx = 0.5 * (mnx + mxx);
        double cy = 0.5 * (mny + mxy);
        double cz = 0.5 * (mnz + mxz);

        double max_r2 = 0.0;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t oi = pts[i].orig_idx;
            const Point& p = orig[oi];
            pt_orig_idx.push_back(oi);
            double dx = p.x - cx;
            double dy = p.y - cy;
            double dz = p.z - cz;
            xs[i] = static_cast<float>(dx);
            ys[i] = static_cast<float>(dy);
            zs[i] = static_cast<float>(dz);
            ids[i] = p.id;
            double d2 = (dx * dx + dy * dy) + dz * dz;
            if (d2 > max_r2) max_r2 = d2;
        }
        for (uint32_t i = count; i < stride; i++) {
            xs[i] = 1e9f; ys[i] = 1e9f; zs[i] = 1e9f; ids[i] = UINT32_MAX;
        }

        hdr->cx = cx; hdr->cy = cy; hdr->cz = cz;
        hdr->r = fl_up(std::sqrt(max_r2) + 1e-12);
        hdr->pt_off = pt_off;
        hdr->pt_cnt = static_cast<uint16_t>(count);
        hdr->stride = static_cast<uint16_t>(stride);
        hdr->nbr_rel_off = static_cast<uint32_t>(nbr_rel);

        leaf_pts_box.push_back({fl_down(mnx), fl_down(mny), fl_down(mnz),
                                fl_up(mxx),   fl_up(mxy),   fl_up(mxz)});
        return leaf_idx;
    }

    inline const BoxF& handle_pts_box(uint32_t h) const {
        return (h & INTERNAL_BIT) ? node_pts_box[h & ~INTERNAL_BIT] : leaf_pts_box[h];
    }

    void build_block_graph() {
        uint32_t M = static_cast<uint32_t>(chunk_off.size());
        constexpr int K = MAX_NBRS + 1;
        struct Cand { double d2; uint32_t leaf; };
        uint32_t stk[128];

        for (uint32_t b = 0; b < M; b++) {
            LeafHeader* hdr = leaf_hdr_mut(b);
            double cx = hdr->cx, cy = hdr->cy, cz = hdr->cz;

            Cand top[K];
            for (int i = 0; i < K; i++) top[i] = {std::numeric_limits<double>::infinity(), INVALID_NODE};
            int found = 0;

            auto consider_leaf = [&](uint32_t l) {
                if (l == b) return;
                double d2 = box_dist2_d(leaf_pts_box[l], cx, cy, cz);
                if (d2 >= top[K - 1].d2) return;
                int i = K - 2;
                while (i >= 0 && d2 < top[i].d2) {
                    top[i + 1] = top[i];
                    i--;
                }
                top[i + 1] = {d2, l};
                if (found < K) found++;
            };

            std::pair<double, uint32_t> roots[6];
            int nr = 0;
            for (int f = 0; f < 6; f++) {
                if (face_root[f] != INVALID_NODE) {
                    roots[nr++] = {box_dist2_d(handle_pts_box(face_root[f]), cx, cy, cz), face_root[f]};
                }
            }
            std::sort(roots, roots + nr);

            for (int r = 0; r < nr; r++) {
                if (roots[r].first >= top[K - 1].d2) break;
                int sp = 0;
                stk[sp++] = roots[r].second;
                while (sp > 0) {
                    uint32_t h = stk[--sp];
                    if (!(h & INTERNAL_BIT)) {
                        consider_leaf(h);
                        continue;
                    }
                    uint32_t ni = h & ~INTERNAL_BIT;
                    if (box_dist2_d(node_pts_box[ni], cx, cy, cz) >= top[K - 1].d2) continue;
                    const TreeNode& tn = nodes[ni];
                    uint32_t L = tn.left();
                    double dL = box_dist2_d(handle_pts_box(L), cx, cy, cz);
                    double dR = box_dist2_d(handle_pts_box(tn.right), cx, cy, cz);
                    if (dL <= dR) {
                        if (dR < top[K - 1].d2) stk[sp++] = tn.right;
                        if (dL < top[K - 1].d2) stk[sp++] = L;
                    } else {
                        if (dL < top[K - 1].d2) stk[sp++] = L;
                        if (dR < top[K - 1].d2) stk[sp++] = tn.right;
                    }
                }
            }

            int n_nbr = std::min(found, MAX_NBRS);
            for (int g = 0; g < NBR_GROUPS; g++) {
                int idx = g * 4;
                if (idx < found) {
                    double d = std::sqrt(top[idx].d2);
                    hdr->thresh[g] = std::max(0.0f, fl_down(d * 0.999999 - 1e-11));
                } else {
                    hdr->thresh[g] = std::numeric_limits<float>::infinity();
                }
            }
            if (found >= K) {
                double d = std::sqrt(top[MAX_NBRS].d2);
                hdr->thresh[NBR_GROUPS] = std::max(0.0f, fl_down(d * 0.999999 - 1e-11));
            } else {
                hdr->thresh[NBR_GROUPS] = std::numeric_limits<float>::infinity();
            }

            NbrBox4* grps = reinterpret_cast<NbrBox4*>(
                reinterpret_cast<uint8_t*>(hdr) + hdr->nbr_rel_off);
            for (int g = 0; g < NBR_GROUPS; g++) {
                for (int j = 0; j < 4; j++) {
                    int k = g * 4 + j;
                    if (k < n_nbr) {
                        uint32_t nl = top[k].leaf;
                        const BoxF& bx = leaf_pts_box[nl];
                        grps[g].minx[j] = bx.minx; grps[g].miny[j] = bx.miny; grps[g].minz[j] = bx.minz;
                        grps[g].maxx[j] = bx.maxx; grps[g].maxy[j] = bx.maxy; grps[g].maxz[j] = bx.maxz;
                        grps[g].leaf[j] = nl;
                    } else {
                        grps[g].minx[j] = 1e9f; grps[g].miny[j] = 1e9f; grps[g].minz[j] = 1e9f;
                        grps[g].maxx[j] = 1e9f; grps[g].maxy[j] = 1e9f; grps[g].maxz[j] = 1e9f;
                        grps[g].leaf[j] = INVALID_NODE;
                    }
                }
            }
        }
    }

    uint32_t descend_box(uint32_t cur, double gu0, double gu1, double gv0, double gv1) const {
        while (cur & INTERNAL_BIT) {
            const TreeNode& tn = nodes[cur & ~INTERNAL_BIT];
            double sp = tn.split;
            if (tn.axis() == 0) {
                if (gu1 < sp) cur = tn.left();
                else if (gu0 > sp) cur = tn.right;
                else break;
            } else {
                if (gv1 < sp) cur = tn.left();
                else if (gv0 > sp) cur = tn.right;
                else break;
            }
        }
        return cur;
    }

    void build_entry_grids(const double f_umin[6], const double f_umax[6],
                           const double f_vmin[6], const double f_vmax[6],
                           const size_t f_cnt[6], const std::vector<NodeUV>& node_uv) {
        grid.clear();
        subgrids.clear();
        subgrid_data.clear();

        for (int f = 0; f < 6; f++) {
            uint32_t root = face_root[f];
            if (root == INVALID_NODE) {
                fgrid[f] = {0, 0, 0, 0, 0, 0};
                continue;
            }
            double face_leaves = static_cast<double>(f_cnt[f]) / (LEAF_MAX * 0.75);
            int G = std::clamp(static_cast<int>(std::round(std::sqrt(face_leaves * 4.0))), 8, 128);
            double u0 = f_umin[f], u1 = f_umax[f];
            double v0 = f_vmin[f], v1 = f_vmax[f];
            if (u1 <= u0) { u0 -= 1e-6; u1 += 1e-6; }
            if (v1 <= v0) { v0 -= 1e-6; v1 += 1e-6; }
            uint32_t off = static_cast<uint32_t>(grid.size());
            grid.resize(off + static_cast<size_t>(G) * G);
            fgrid[f] = {u0, v0, G / (u1 - u0), G / (v1 - v0), G, off};

            double du = (u1 - u0) / G;
            double dv = (v1 - v0) / G;
            for (int gy = 0; gy < G; gy++) {
                double gv0 = v0 + gy * dv;
                double gv1 = v0 + (gy + 1) * dv;
                double gvm = 0.5 * (gv0 + gv1);
                for (int gx = 0; gx < G; gx++) {
                    double gu0 = u0 + gx * du;
                    double gu1 = u0 + (gx + 1) * du;
                    double gum = 0.5 * (gu0 + gu1);
                    uint32_t cur = descend_box(root, gu0, gu1, gv0, gv1);

                    if (cur & INTERNAL_BIT) {
                        uint32_t ni = cur & ~INTERNAL_BIT;
                        bool compact = (node_uv[ni].u1 - node_uv[ni].u0 <= 3.0 * du) &&
                                       (node_uv[ni].v1 - node_uv[ni].v0 <= 3.0 * dv);
                        if (compact && node_uv[ni].leaf_cnt <= 4) {
                            uint32_t c2 = cur;
                            while (c2 & INTERNAL_BIT) {
                                const TreeNode& tn = nodes[c2 & ~INTERNAL_BIT];
                                c2 = (((tn.axis() == 0) ? gum : gvm) < tn.split) ? tn.left() : tn.right;
                            }
                            cur = c2;
                        } else if (subgrids.size() < 256 &&
                                   node_uv[ni].u0 >= gu0 - du && node_uv[ni].u1 <= gu1 + du &&
                                   node_uv[ni].v0 >= gv0 - dv && node_uv[ni].v1 <= gv1 + dv &&
                                   node_uv[ni].leaf_cnt >= 16) {
                            uint32_t sg_id = static_cast<uint32_t>(subgrids.size());
                            double su0 = node_uv[ni].u0, su1 = node_uv[ni].u1;
                            double sv0 = node_uv[ni].v0, sv1 = node_uv[ni].v1;
                            if (su1 <= su0) { su0 -= 1e-9; su1 += 1e-9; }
                            if (sv1 <= sv0) { sv0 -= 1e-9; sv1 += 1e-9; }
                            uint32_t soff = static_cast<uint32_t>(subgrid_data.size());
                            subgrid_data.resize(soff + 256);
                            subgrids.push_back({su0, sv0, 16.0 / (su1 - su0), 16.0 / (sv1 - sv0), soff});
                            double sdu = (su1 - su0) / 16.0;
                            double sdv = (sv1 - sv0) / 16.0;
                            for (int sy = 0; sy < 16; sy++) {
                                double y0 = sv0 + sy * sdv, y1 = sv0 + (sy + 1) * sdv;
                                for (int sx = 0; sx < 16; sx++) {
                                    double x0 = su0 + sx * sdu, x1 = su0 + (sx + 1) * sdu;
                                    subgrid_data[soff + sy * 16 + sx] = descend_box(cur, x0, x1, y0, y1);
                                }
                            }
                            cur = SUBGRID_BIT | sg_id;
                        }
                    }
                    grid[off + static_cast<size_t>(gy) * G + gx] = cur;
                }
            }
        }
    }

    inline uint32_t locate_leaf(int face, double u, double v) const {
        const FaceGrid& fg = fgrid[face];
        if (fg.G == 0) return INVALID_NODE;
        int gx = static_cast<int>((u - fg.u0) * fg.scale_u);
        int gy = static_cast<int>((v - fg.v0) * fg.scale_v);
        if (gx < 0) gx = 0; else if (gx >= fg.G) gx = fg.G - 1;
        if (gy < 0) gy = 0; else if (gy >= fg.G) gy = fg.G - 1;
        uint32_t cur = grid[fg.offset + static_cast<size_t>(gy) * fg.G + gx];
        if (__builtin_expect((cur & SUBGRID_BIT) != 0, 0)) {
            const SubGrid& sg = subgrids[cur & ~SUBGRID_BIT];
            int sx = static_cast<int>((u - sg.u0) * sg.scale_u);
            int sy = static_cast<int>((v - sg.v0) * sg.scale_v);
            if (sx < 0) sx = 0; else if (sx >= 16) sx = 15;
            if (sy < 0) sy = 0; else if (sy >= 16) sy = 15;
            cur = subgrid_data[sg.offset + sy * 16 + sx];
        }
        while (__builtin_expect((cur & INTERNAL_BIT) != 0, 0)) {
            const TreeNode& tn = nodes[cur & ~INTERNAL_BIT];
            double coord = (tn.axis() == 0) ? u : v;
            cur = (coord < tn.split) ? tn.left() : tn.right;
        }
        return cur;
    }

    struct Collector {
        static constexpr int CAP = 128;
        uint64_t packed[CAP + 4];
        uint32_t pt_idx[CAP + 4];
        int ncands;
        float tau_f;
        float tau_hi;
        float rtau;
        float r_scale;
        bool exact_mode;
        ExactTop10 exact;

        inline void init(float rs) {
            ncands = 0;
            tau_f = std::numeric_limits<float>::infinity();
            tau_hi = std::numeric_limits<float>::infinity();
            rtau = std::numeric_limits<float>::infinity();
            r_scale = rs;
            exact_mode = false;
        }

        inline void set_tau_f(float tf) {
            tau_f = tf;
            tau_hi = tf + d2_eps_rel(tf, r_scale);
            rtau = std::sqrt(tau_hi) + 1e-11f;
        }

        inline void flush_to_exact(const uint32_t* p_oidx, const Point* orig, const Point& q) {
            exact.init();
            uint32_t th_u = f2u(tau_hi);
            for (int i = 0; i < ncands; i++) {
                if (static_cast<uint32_t>(packed[i] >> 32) <= th_u) {
                    const Point& p = orig[p_oidx[pt_idx[i]]];
                    exact.insert(dist2(q, p), p.id);
                }
            }
            ncands = 0;
            exact_mode = true;
            if (exact.cnt == 10) {
                float tf = static_cast<float>(exact.h[9].d2);
                tau_f = tf;
                tau_hi = tf + d2_eps_rel(tf, r_scale);
                rtau = static_cast<float>(std::sqrt(exact.h[9].d2) * 1.000001 + 1e-11);
            }
        }

        inline void add_exact(uint32_t pidx, const uint32_t* p_oidx, const Point* orig, const Point& q) {
            const Point& p = orig[p_oidx[pidx]];
            double d = dist2(q, p);
            if (d <= exact.h[9].d2) {
                exact.insert(d, p.id);
                if (exact.cnt == 10) {
                    float tf = static_cast<float>(exact.h[9].d2);
                    tau_f = tf;
                    tau_hi = tf + d2_eps_rel(tf, r_scale);
                    rtau = static_cast<float>(std::sqrt(exact.h[9].d2) * 1.000001 + 1e-11);
                }
            }
        }

        inline void extract_top10_and_tighten(uint64_t top[10], float& d11_out) {
            const uint32_t th_u = f2u(tau_hi);
            int t = 0;
            int i = 0;
            for (; i < ncands && t < 10; i++) {
                if (static_cast<uint32_t>(packed[i] >> 32) <= th_u) {
                    top[t++] = packed[i];
                }
            }
            sort10_u64(top);
            float d11 = std::numeric_limits<float>::infinity();
            for (; i < ncands; i++) {
                uint64_t v = packed[i];
                if (static_cast<uint32_t>(v >> 32) <= th_u) {
                    if (v < top[9]) {
                        float old9 = u2f(static_cast<uint32_t>(top[9] >> 32));
                        if (old9 < d11) d11 = old9;
                        top[9] = v;
                        for (int j = 8; j >= 0; j--) {
                            uint64_t a = top[j], b = top[j + 1];
                            top[j]     = a < b ? a : b;
                            top[j + 1] = a < b ? b : a;
                        }
                    } else {
                        float df = u2f(static_cast<uint32_t>(v >> 32));
                        if (df < d11) d11 = df;
                    }
                }
            }
            d11_out = d11;
            float d9 = u2f(static_cast<uint32_t>(top[9] >> 32));
            if (d9 < tau_f) set_tau_f(d9);
        }

        inline void finalize_from_top10(const uint64_t top[10], float d11,
                                        const uint32_t* p_oidx, const Point* orig,
                                        const Point& q, uint32_t out[10]) {
            float d9 = u2f(static_cast<uint32_t>(top[9] >> 32));
            float eps = d2_eps_rel(d9, r_scale);
            bool ambiguous = (d11 - d9) < eps;
            float prev = u2f(static_cast<uint32_t>(top[0] >> 32));
            for (int k = 1; k < 10; k++) {
                float cur = u2f(static_cast<uint32_t>(top[k] >> 32));
                ambiguous |= ((cur - prev) < eps);
                prev = cur;
            }
            if (__builtin_expect(!ambiguous, 1)) {
                for (int k = 0; k < 10; k++) out[k] = static_cast<uint32_t>(top[k]);
                return;
            }
            const uint32_t th_u = f2u(tau_hi);
            ExactTop10 ex;
            ex.init();
            for (int k = 0; k < ncands; k++) {
                if (static_cast<uint32_t>(packed[k] >> 32) <= th_u) {
                    const Point& p = orig[p_oidx[pt_idx[k]]];
                    ex.insert(dist2(q, p), p.id);
                }
            }
            for (int k = 0; k < 10; k++) out[k] = ex.h[k].id;
        }

        inline void finalize(const uint32_t* p_oidx, const Point* orig, const Point& q, uint32_t out[10]) {
            if (__builtin_expect(exact_mode, 0)) {
                for (int k = 0; k < 10; k++) out[k] = exact.h[k].id;
                return;
            }
            uint64_t top[10];
            float d11;
            extract_top10_and_tighten(top, d11);
            finalize_from_top10(top, d11, p_oidx, orig, q, out);
        }
    };

    inline void scan_leaf_first(const LeafHeader* hdr, const Point& q, Collector& col) const {
        const float* __restrict__ xs = reinterpret_cast<const float*>(
            reinterpret_cast<const uint8_t*>(hdr) + sizeof(LeafHeader));
        const uint32_t stride = hdr->stride;
        const float* __restrict__ ys = xs + stride;
        const float* __restrict__ zs = ys + stride;
        const uint32_t* __restrict__ ids = reinterpret_cast<const uint32_t*>(zs + stride);
        const uint32_t pt_off = hdr->pt_off;
        const uint32_t cnt = hdr->pt_cnt;

        if (__builtin_expect(cnt < 10 || cnt > LEAF_MAX, 0)) {
            col.flush_to_exact(pt_orig_idx.data(), orig_pts, q);
            for (uint32_t i = 0; i < cnt; i++) col.add_exact(pt_off + i, pt_orig_idx.data(), orig_pts, q);
            return;
        }

        float qrx = static_cast<float>(q.x - hdr->cx);
        float qry = static_cast<float>(q.y - hdr->cy);
        float qrz = static_cast<float>(q.z - hdr->cz);

#if GN_NEON
        float32x4_t vqx = vdupq_n_f32(qrx);
        float32x4_t vqy = vdupq_n_f32(qry);
        float32x4_t vqz = vdupq_n_f32(qrz);
        auto dist4 = [&](uint32_t i) -> float32x4_t {
            float32x4_t dx = vsubq_f32(vqx, vld1q_f32(xs + i));
            float32x4_t dy = vsubq_f32(vqy, vld1q_f32(ys + i));
            float32x4_t dz = vsubq_f32(vqz, vld1q_f32(zs + i));
            return vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
        };
        float32x4_t vinf = vdupq_n_f32(std::numeric_limits<float>::infinity());
        float32x4_t d0 = dist4(0);
        float32x4_t d1 = dist4(4);
        float32x4_t d2 = dist4(8);
        float32x4_t d3 = (stride >= 16) ? dist4(12) : vinf;

        float k10;
        float32x4_t d4 = vinf, d5 = vinf, d6 = vinf, d7 = vinf;
        if (stride <= 16) {
            k10 = kth10_of_16(d0, d1, d2, d3);
        } else {
            d4 = dist4(16);
            d5 = (stride >= 24) ? dist4(20) : vinf;
            d6 = (stride >= 28) ? dist4(24) : vinf;
            d7 = (stride >= 32) ? dist4(28) : vinf;
            float32x4_t a0, a1, b0, b1;
            float k10a = kth10_and_lo8(d0, d1, d2, d3, a0, a1);
            float k10b = kth10_and_lo8(d4, d5, d6, d7, b0, b1);
            float k10m = kth10_of_16(a0, a1, b0, b1);
            k10 = std::min(k10m, std::min(k10a, k10b));
        }
        col.set_tau_f(k10);

        float32x4_t vtau = vdupq_n_f32(col.tau_hi);
        int n = 0;
        auto compact4 = [&](float32x4_t dv, uint32_t base) {
            uint32x4_t m = vcleq_f32(dv, vtau);
            uint32x4_t du = vreinterpretq_u32_f32(dv);
            int b0 = static_cast<int>(vgetq_lane_u32(m, 0) & 1u);
            int b1 = static_cast<int>(vgetq_lane_u32(m, 1) & 1u);
            int b2 = static_cast<int>(vgetq_lane_u32(m, 2) & 1u);
            int b3 = static_cast<int>(vgetq_lane_u32(m, 3) & 1u);
            int n0 = n, n1 = n0 + b0, n2 = n1 + b1, n3 = n2 + b2;
            col.packed[n0] = (static_cast<uint64_t>(vgetq_lane_u32(du, 0)) << 32) | ids[base + 0];
            col.pt_idx[n0] = pt_off + base + 0;
            col.packed[n1] = (static_cast<uint64_t>(vgetq_lane_u32(du, 1)) << 32) | ids[base + 1];
            col.pt_idx[n1] = pt_off + base + 1;
            col.packed[n2] = (static_cast<uint64_t>(vgetq_lane_u32(du, 2)) << 32) | ids[base + 2];
            col.pt_idx[n2] = pt_off + base + 2;
            col.packed[n3] = (static_cast<uint64_t>(vgetq_lane_u32(du, 3)) << 32) | ids[base + 3];
            col.pt_idx[n3] = pt_off + base + 3;
            n = n3 + b3;
        };
        compact4(d0, 0);
        compact4(d1, 4);
        compact4(d2, 8);
        if (stride >= 16) compact4(d3, 12);
        if (stride >= 20) compact4(d4, 16);
        if (stride >= 24) compact4(d5, 20);
        if (stride >= 28) compact4(d6, 24);
        if (stride >= 32) compact4(d7, 28);
        col.ncands = n;
#else
        alignas(16) float darr[LEAF_MAX + 4];
        for (uint32_t i = 0; i < cnt; i++) {
            float dx = qrx - xs[i], dy = qry - ys[i], dz = qrz - zs[i];
            darr[i] = (dx * dx + dy * dy) + dz * dz;
        }
        float tmp[LEAF_MAX + 4];
        std::memcpy(tmp, darr, cnt * sizeof(float));
        std::nth_element(tmp, tmp + 9, tmp + cnt);
        col.set_tau_f(tmp[9]);
        for (uint32_t i = 0; i < cnt; i++) {
            if (darr[i] <= col.tau_hi) {
                col.packed[col.ncands] = (static_cast<uint64_t>(f2u(darr[i])) << 32) | ids[i];
                col.pt_idx[col.ncands] = pt_off + i;
                col.ncands++;
            }
        }
#endif
    }

    inline void scan_leaf(uint32_t leaf_idx, const Point& q, Collector& col) const {
        const LeafHeader* hdr = leaf_hdr(leaf_idx);
        const float* __restrict__ xs = reinterpret_cast<const float*>(
            reinterpret_cast<const uint8_t*>(hdr) + sizeof(LeafHeader));
        const uint32_t stride = hdr->stride;
        const float* __restrict__ ys = xs + stride;
        const float* __restrict__ zs = ys + stride;
        const uint32_t* __restrict__ ids = reinterpret_cast<const uint32_t*>(zs + stride);
        const uint32_t pt_off = hdr->pt_off;

        float qrx = static_cast<float>(q.x - hdr->cx);
        float qry = static_cast<float>(q.y - hdr->cy);
        float qrz = static_cast<float>(q.z - hdr->cz);

        float leaf_tau_hi = col.tau_hi;
        if (hdr->r > col.r_scale) {
            leaf_tau_hi = col.tau_f + d2_eps_rel(col.tau_f, hdr->r);
        }

#if GN_NEON
        float32x4_t vqx = vdupq_n_f32(qrx);
        float32x4_t vqy = vdupq_n_f32(qry);
        float32x4_t vqz = vdupq_n_f32(qrz);
        float32x4_t vtau = vdupq_n_f32(leaf_tau_hi);

        if (__builtin_expect(!col.exact_mode && col.ncands + stride <= Collector::CAP, 1)) {
            int n = col.ncands;
            for (uint32_t i = 0; i < stride; i += 4) {
                float32x4_t dx = vsubq_f32(vqx, vld1q_f32(xs + i));
                float32x4_t dy = vsubq_f32(vqy, vld1q_f32(ys + i));
                float32x4_t dz = vsubq_f32(vqz, vld1q_f32(zs + i));
                float32x4_t dv = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
                uint32x4_t m = vcleq_f32(dv, vtau);
                if (__builtin_expect(vmaxvq_u32(m) != 0, 0)) {
                    uint32x4_t du = vreinterpretq_u32_f32(dv);
                    int b0 = static_cast<int>(vgetq_lane_u32(m, 0) & 1u);
                    int b1 = static_cast<int>(vgetq_lane_u32(m, 1) & 1u);
                    int b2 = static_cast<int>(vgetq_lane_u32(m, 2) & 1u);
                    int b3 = static_cast<int>(vgetq_lane_u32(m, 3) & 1u);
                    int n0 = n, n1 = n0 + b0, n2 = n1 + b1, n3 = n2 + b2;
                    col.packed[n0] = (static_cast<uint64_t>(vgetq_lane_u32(du, 0)) << 32) | ids[i + 0];
                    col.pt_idx[n0] = pt_off + i + 0;
                    col.packed[n1] = (static_cast<uint64_t>(vgetq_lane_u32(du, 1)) << 32) | ids[i + 1];
                    col.pt_idx[n1] = pt_off + i + 1;
                    col.packed[n2] = (static_cast<uint64_t>(vgetq_lane_u32(du, 2)) << 32) | ids[i + 2];
                    col.pt_idx[n2] = pt_off + i + 2;
                    col.packed[n3] = (static_cast<uint64_t>(vgetq_lane_u32(du, 3)) << 32) | ids[i + 3];
                    col.pt_idx[n3] = pt_off + i + 3;
                    n = n3 + b3;
                }
            }
            if (n > col.ncands && hdr->r > col.r_scale) {
                col.r_scale = hdr->r;
                col.set_tau_f(col.tau_f);
            }
            col.ncands = n;
            return;
        }

        for (uint32_t i = 0; i < stride; i += 4) {
            float32x4_t dx = vsubq_f32(vqx, vld1q_f32(xs + i));
            float32x4_t dy = vsubq_f32(vqy, vld1q_f32(ys + i));
            float32x4_t dz = vsubq_f32(vqz, vld1q_f32(zs + i));
            float32x4_t dv = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
            uint32x4_t m = vcleq_f32(dv, vtau);
            uint32_t bits = movemask_u32x4(m);
            if (bits) {
                if (!col.exact_mode) col.flush_to_exact(pt_orig_idx.data(), orig_pts, q);
                while (bits) {
                    int k = __builtin_ctz(bits);
                    bits &= bits - 1;
                    if (i + k < hdr->pt_cnt) col.add_exact(pt_off + i + k, pt_orig_idx.data(), orig_pts, q);
                }
                vtau = vdupq_n_f32(col.tau_hi);
            }
        }
#else
        for (uint32_t i = 0; i < hdr->pt_cnt; i++) {
            float dx = qrx - xs[i], dy = qry - ys[i], dz = qrz - zs[i];
            float d2 = (dx * dx + dy * dy) + dz * dz;
            if (d2 <= leaf_tau_hi) {
                if (!col.exact_mode && col.ncands < Collector::CAP) {
                    col.packed[col.ncands] = (static_cast<uint64_t>(f2u(d2)) << 32) | ids[i];
                    col.pt_idx[col.ncands] = pt_off + i;
                    col.ncands++;
                    if (hdr->r > col.r_scale) { col.r_scale = hdr->r; col.set_tau_f(col.tau_f); }
                } else {
                    if (!col.exact_mode) col.flush_to_exact(pt_orig_idx.data(), orig_pts, q);
                    col.add_exact(pt_off + i, pt_orig_idx.data(), orig_pts, q);
                }
            }
        }
#endif
    }

    void fallback_tree_search(const Point& q, Collector& col, const uint32_t* scanned, int n_scanned) const {
        auto already_scanned = [&](uint32_t l) -> bool {
            for (int i = 0; i < n_scanned; i++) {
                if (scanned[i] == l) return true;
            }
            return false;
        };

        auto cur_bound = [&]() -> double {
            return col.exact_mode ? col.exact.h[9].d2 : static_cast<double>(col.tau_hi);
        };

        double qx = q.x, qy = q.y, qz = q.z;
        std::pair<double, uint32_t> roots[6];
        int nr = 0;
        for (int f = 0; f < 6; f++) {
            if (face_root[f] != INVALID_NODE) {
                roots[nr++] = {box_dist2_d(handle_pts_box(face_root[f]), qx, qy, qz), face_root[f]};
            }
        }
        std::sort(roots, roots + nr);

        uint32_t stk[128];
        for (int r = 0; r < nr; r++) {
            if (roots[r].first > cur_bound()) break;
            int sp = 0;
            stk[sp++] = roots[r].second;
            while (sp > 0) {
                uint32_t h = stk[--sp];
                double bd = cur_bound();
                if (!(h & INTERNAL_BIT)) {
                    if (!already_scanned(h) && box_dist2_d(leaf_pts_box[h], qx, qy, qz) <= bd) {
                        int prev_nc = col.ncands;
                        scan_leaf(h, q, col);
                        if (!col.exact_mode && col.ncands > prev_nc && col.ncands >= 10) {
                            uint64_t tmp[10]; float d11;
                            col.extract_top10_and_tighten(tmp, d11);
                        }
                    }
                    continue;
                }
                uint32_t ni = h & ~INTERNAL_BIT;
                if (box_dist2_d(node_pts_box[ni], qx, qy, qz) > bd) continue;
                const TreeNode& tn = nodes[ni];
                uint32_t L = tn.left();
                double dL = box_dist2_d(handle_pts_box(L), qx, qy, qz);
                double dR = box_dist2_d(handle_pts_box(tn.right), qx, qy, qz);
                if (dL <= dR) {
                    if (dR <= bd) stk[sp++] = tn.right;
                    if (dL <= bd) stk[sp++] = L;
                } else {
                    if (dL <= bd) stk[sp++] = L;
                    if (dR <= bd) stk[sp++] = tn.right;
                }
            }
        }
    }

    void query(const Point& q, uint32_t out[10]) const {
        if (__builtin_expect(small_mode, 0)) {
            ExactTop10 exact;
            exact.init();
            for (size_t i = 0; i < n; i++) exact.insert(dist2(q, orig_pts[i]), orig_pts[i].id);
            for (int i = 0; i < 10; i++) out[i] = exact.h[i].id;
            return;
        }

        double qx = q.x, qy = q.y, qz = q.z;
        double u, v;
        int face = project_cube(qx, qy, qz, u, v);
        uint32_t start = locate_leaf(face, u, v);

        Collector col;
        if (__builtin_expect(start == INVALID_NODE, 0)) {
            col.init(2.0f);
            col.flush_to_exact(pt_orig_idx.data(), orig_pts, q);
            fallback_tree_search(q, col, nullptr, 0);
            col.finalize(pt_orig_idx.data(), orig_pts, q, out);
            return;
        }

        const LeafHeader* hdr = leaf_hdr(start);
        col.init(hdr->r);
        scan_leaf_first(hdr, q, col);

        double dcx = qx - hdr->cx, dcy = qy - hdr->cy, dcz = qz - hdr->cz;
        float dq = static_cast<float>(std::sqrt((dcx * dcx + dcy * dcy) + dcz * dcz) * 1.000001 + 1e-11);

        if (dq + col.rtau < hdr->thresh[0]) {
            col.finalize(pt_orig_idx.data(), orig_pts, q, out);
            return;
        }

        uint32_t scanned[MAX_NBRS + 1];
        int n_scanned = 1;
        scanned[0] = start;

        const NbrBox4* grps = reinterpret_cast<const NbrBox4*>(
            reinterpret_cast<const uint8_t*>(hdr) + hdr->nbr_rel_off);

        float qxf = static_cast<float>(qx);
        float qyf = static_cast<float>(qy);
        float qzf = static_cast<float>(qz);

#if GN_NEON
        float32x4_t vqx_lo = vdupq_n_f32(qxf - 2e-7f);
        float32x4_t vqx_hi = vdupq_n_f32(qxf + 2e-7f);
        float32x4_t vqy_lo = vdupq_n_f32(qyf - 2e-7f);
        float32x4_t vqy_hi = vdupq_n_f32(qyf + 2e-7f);
        float32x4_t vqz_lo = vdupq_n_f32(qzf - 2e-7f);
        float32x4_t vqz_hi = vdupq_n_f32(qzf + 2e-7f);
        float32x4_t vzero  = vdupq_n_f32(0.0f);
#endif

        for (int g = 0; g < NBR_GROUPS; g++) {
            const NbrBox4& grp = grps[g];
#if GN_NEON
            float32x4_t dx = vmaxq_f32(vzero, vmaxq_f32(vsubq_f32(vld1q_f32(grp.minx), vqx_hi),
                                                        vsubq_f32(vqx_lo, vld1q_f32(grp.maxx))));
            float32x4_t dy = vmaxq_f32(vzero, vmaxq_f32(vsubq_f32(vld1q_f32(grp.miny), vqy_hi),
                                                        vsubq_f32(vqy_lo, vld1q_f32(grp.maxy))));
            float32x4_t dz = vmaxq_f32(vzero, vmaxq_f32(vsubq_f32(vld1q_f32(grp.minz), vqz_hi),
                                                        vsubq_f32(vqz_lo, vld1q_f32(grp.maxz))));
            float32x4_t d2 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
            uint32_t bits = movemask_u32x4(vcleq_f32(d2, vdupq_n_f32(col.tau_hi)));
            if (bits) {
                uint32_t pbits = bits;
                while (pbits) {
                    int j = __builtin_ctz(pbits);
                    pbits &= pbits - 1;
                    uint32_t nl = grp.leaf[j];
                    if (nl != INVALID_NODE) {
                        __builtin_prefetch(chunk_blob.data() + chunk_off[nl], 0, 1);
                    }
                }
                while (bits) {
                    int j = __builtin_ctz(bits);
                    bits &= bits - 1;
                    uint32_t nl = grp.leaf[j];
                    if (nl != INVALID_NODE) {
                        scanned[n_scanned++] = nl;
                        scan_leaf(nl, q, col);
                    }
                }
            }
#else
            for (int j = 0; j < 4; j++) {
                if (grp.leaf[j] == INVALID_NODE) continue;
                float dx = std::max(0.0f, std::max(grp.minx[j] - (qxf + 2e-7f), (qxf - 2e-7f) - grp.maxx[j]));
                float dy = std::max(0.0f, std::max(grp.miny[j] - (qyf + 2e-7f), (qyf - 2e-7f) - grp.maxy[j]));
                float dz = std::max(0.0f, std::max(grp.minz[j] - (qzf + 2e-7f), (qzf - 2e-7f) - grp.maxz[j]));
                if ((dx * dx + dy * dy) + dz * dz <= col.tau_hi) {
                    uint32_t nl = grp.leaf[j];
                    scanned[n_scanned++] = nl;
                    scan_leaf(nl, q, col);
                }
            }
#endif
            if (dq + col.rtau < hdr->thresh[g + 1]) {
                col.finalize(pt_orig_idx.data(), orig_pts, q, out);
                return;
            }
            if (!col.exact_mode && col.ncands > 10) {
                uint64_t top[10];
                float d11;
                col.extract_top10_and_tighten(top, d11);
                if (dq + col.rtau < hdr->thresh[g + 1]) {
                    col.finalize_from_top10(top, d11, pt_orig_idx.data(), orig_pts, q, out);
                    return;
                }
            }
        }

        fallback_tree_search(q, col, scanned, n_scanned);
        col.finalize(pt_orig_idx.data(), orig_pts, q, out);
    }
};

} // namespace

extern "C" void* build(const Point* points, size_t n) {
    auto* idx = new Index();
    idx->orig_pts = points;
    idx->n = n;

    if (n <= 64) {
        idx->small_mode = true;
        return idx;
    }

    idx->chunk_blob.reserve(n * 38 + 4096);
    idx->chunk_off.reserve(n / (LEAF_MAX / 2) + 16);
    idx->pt_orig_idx.reserve(n);

    std::vector<BuildPt> face_pts[6];
    double f_umin[6], f_umax[6], f_vmin[6], f_vmax[6];
    size_t f_cnt[6] = {0, 0, 0, 0, 0, 0};
    for (int f = 0; f < 6; f++) {
        face_pts[f].reserve(n / 5);
        f_umin[f] = f_vmin[f] =  2.0;
        f_umax[f] = f_vmax[f] = -2.0;
    }
    for (size_t i = 0; i < n; i++) {
        double u, v;
        int f = project_cube(points[i].x, points[i].y, points[i].z, u, v);
        face_pts[f].push_back({u, v, static_cast<uint32_t>(i)});
        if (u < f_umin[f]) f_umin[f] = u;
        if (u > f_umax[f]) f_umax[f] = u;
        if (v < f_vmin[f]) f_vmin[f] = v;
        if (v > f_vmax[f]) f_vmax[f] = v;
    }

    idx->leaf_pts_box.reserve(n / (LEAF_MAX / 2) + 16);
    idx->nodes.reserve(n / (LEAF_MAX / 2) + 16);
    idx->node_pts_box.reserve(n / (LEAF_MAX / 2) + 16);

    std::vector<Index::NodeUV> node_uv;
    node_uv.reserve(n / (LEAF_MAX / 2) + 16);

    for (int f = 0; f < 6; f++) {
        f_cnt[f] = face_pts[f].size();
        if (!face_pts[f].empty()) {
            idx->face_root[f] = idx->build_subtree(
                f, face_pts[f].data(), static_cast<uint32_t>(face_pts[f].size()), points, node_uv);
        }
        std::vector<BuildPt>().swap(face_pts[f]);
    }

    idx->build_block_graph();
    idx->build_entry_grids(f_umin, f_umax, f_vmin, f_vmax, f_cnt, node_uv);
    return idx;
}

extern "C" void nearest(void* index, const Point& q, uint32_t out[10]) {
    static_cast<const Index*>(index)->query(q, out);
}

extern "C" void destroy(void* index) {
    delete static_cast<Index*>(index);
}
