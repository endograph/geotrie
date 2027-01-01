#include "api.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#define ABL_NEON 1
#else
#define ABL_NEON 0
#endif

// ============================================================================
// Alternative Design B: Single Packed SIMD BVH4 with 64-bit Per-Child Bloom
// Masks + Flat Posting Lists for Rare Terms (df <= 512), NO Atlas, NO Per-Term BVH4s
// ============================================================================
namespace g4_bloom {

static constexpr uint32_t EMPTY_CHILD = 0xFFFFFFFFu;
static constexpr uint32_t LEAF_FLAG   = 0x80000000u;
static constexpr uint32_t LEAF_MASK   = 0x7FFFFFFFu;
static constexpr uint32_t LEAF_SIZE   = 24;
static constexpr uint32_t RARE_MAX    = 512;

static inline float f32_down(double v) {
    float f = static_cast<float>(v);
    if (static_cast<double>(f) > v) {
        if (f == 0.0f) return -std::numeric_limits<float>::denorm_min();
        uint32_t u; std::memcpy(&u, &f, 4);
        u = (f > 0.0f) ? (u - 1u) : (u + 1u);
        std::memcpy(&f, &u, 4);
    }
    return f;
}
static inline float f32_up(double v) {
    float f = static_cast<float>(v);
    if (static_cast<double>(f) < v) {
        if (f == 0.0f) return std::numeric_limits<float>::denorm_min();
        uint32_t u; std::memcpy(&u, &f, 4);
        u = (f >= 0.0f) ? (u + 1u) : (u - 1u);
        std::memcpy(&f, &u, 4);
    }
    return f;
}
static inline uint64_t hash_token(std::string_view s) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned char c : s) { h ^= c; h *= 0x100000001b3ull; }
    h ^= h >> 33; h *= 0xff51afd7ed558ccdull; h ^= h >> 33;
    return h ? h : 1ull;
}
static inline uint64_t bloom_sig(uint32_t term_id) {
    uint64_t x = static_cast<uint64_t>(term_id) * 0x9e3779b97f4a7c15ull;
    uint32_t b1 = static_cast<uint32_t>(x >> 58);
    uint32_t b2 = static_cast<uint32_t>((x >> 52) & 63u);
    return (1ull << b1) | (1ull << b2);
}

struct alignas(128) Node {
    float minx[4], maxx[4], miny[4], maxy[4], minz[4], maxz[4];
    uint32_t child[4];
    uint32_t pad[4];
    uint64_t bloom[4];
};

struct Leaf {
    uint32_t start;
    uint32_t count;
};

struct TermSlot {
    uint64_t hash;
    const char* ptr;
    uint32_t len;
    uint32_t term_id;
};

struct BBox {
    double minx, maxx, miny, maxy, minz, maxz;
    static BBox empty() {
        double inf = std::numeric_limits<double>::infinity();
        return {inf, -inf, inf, -inf, inf, -inf};
    }
    void expand(const Point& p) {
        if (p.x < minx) minx = p.x; if (p.x > maxx) maxx = p.x;
        if (p.y < miny) miny = p.y; if (p.y > maxy) maxy = p.y;
        if (p.z < minz) minz = p.z; if (p.z > maxz) maxz = p.z;
    }
};

struct Engine {
    const Point* pts = nullptr;
    size_t n = 0;
    std::vector<Node> nodes;
    std::vector<Leaf> leaves;
    std::vector<uint32_t> pt_order;      // orig_idx in leaf order
    std::vector<uint32_t> pt_tids;       // 3 term_ids per point in leaf order (12 B/pt)
    uint32_t root = EMPTY_CHILD;

    std::vector<TermSlot> table;
    uint32_t mask = 0;
    std::vector<uint32_t> rare_off;      // UINT32_MAX if not rare
    std::vector<uint32_t> rare_cnt;
    std::vector<uint32_t> rare_postings; // orig_idx for rare terms (df <= RARE_MAX)

    size_t extra_bytes() const {
        return sizeof(Engine)
             + nodes.capacity() * sizeof(Node)
             + leaves.capacity() * sizeof(Leaf)
             + pt_order.capacity() * sizeof(uint32_t)
             + pt_tids.capacity() * sizeof(uint32_t)
             + table.capacity() * sizeof(TermSlot)
             + rare_off.capacity() * sizeof(uint32_t)
             + rare_cnt.capacity() * sizeof(uint32_t)
             + rare_postings.capacity() * sizeof(uint32_t);
    }
};

static BBox cbox(const Point* pts, const uint32_t* ord, uint32_t lo, uint32_t hi) {
    BBox b = BBox::empty();
    for (uint32_t i = lo; i < hi; ++i) b.expand(pts[ord[i]]);
    return b;
}

static uint32_t split_r(const Point* pts, uint32_t* ord, uint32_t lo, uint32_t hi, const BBox& b) {
    double ex = b.maxx - b.minx, ey = b.maxy - b.miny, ez = b.maxz - b.minz;
    int ax = (ey > ex && ey >= ez) ? 1 : (ez > ex ? 2 : 0);
    uint32_t mid = lo + (hi - lo) / 2;
    double sv = ax == 0 ? 0.5 * (b.minx + b.maxx) : (ax == 1 ? 0.5 * (b.miny + b.maxy) : 0.5 * (b.minz + b.maxz));
    auto gc = [pts, ax](uint32_t id) { return ax == 0 ? pts[id].x : (ax == 1 ? pts[id].y : pts[id].z); };
    uint32_t i = lo, j = hi;
    while (i < j) {
        while (i < j && gc(ord[i]) < sv) ++i;
        while (i < j && gc(ord[j - 1]) >= sv) --j;
        if (i < j) { std::swap(ord[i], ord[j - 1]); ++i; --j; }
    }
    if (i == lo || i == hi) {
        std::nth_element(ord + lo, ord + mid, ord + hi, [&](uint32_t a, uint32_t c) { return gc(a) < gc(c); });
        return mid;
    }
    return i;
}

static std::pair<uint32_t, uint64_t> build_rec(Engine& eng, const std::vector<uint32_t>& raw_tids,
                                               uint32_t lo, uint32_t hi, const BBox& box) {
    if (hi - lo <= LEAF_SIZE) {
        uint32_t lid = static_cast<uint32_t>(eng.leaves.size());
        eng.leaves.push_back({lo, hi - lo});
        uint64_t bm = 0;
        for (uint32_t i = lo; i < hi; ++i) {
            uint32_t orig = eng.pt_order[i];
            for (int j = 0; j < 3; ++j) {
                uint32_t tid = raw_tids[orig * 3 + j];
                eng.pt_tids[i * 3 + j] = tid;
                bm |= bloom_sig(tid);
            }
        }
        return {LEAF_FLAG | lid, bm};
    }
    struct R { uint32_t lo, hi; BBox box; };
    R kids[4]; int nk = 1; kids[0] = {lo, hi, box};
    while (nk < 4) {
        int best = -1; uint32_t bc = LEAF_SIZE;
        for (int i = 0; i < nk; ++i) if (kids[i].hi - kids[i].lo > bc) { bc = kids[i].hi - kids[i].lo; best = i; }
        if (best < 0) break;
        R cur = kids[best];
        uint32_t mid = split_r(eng.pts, eng.pt_order.data(), cur.lo, cur.hi, cur.box);
        kids[best] = {cur.lo, mid, cbox(eng.pts, eng.pt_order.data(), cur.lo, mid)};
        kids[nk++] = {mid, cur.hi, cbox(eng.pts, eng.pt_order.data(), mid, cur.hi)};
    }
    uint32_t nid = static_cast<uint32_t>(eng.nodes.size());
    eng.nodes.emplace_back();
    uint32_t cids[4] = {EMPTY_CHILD, EMPTY_CHILD, EMPTY_CHILD, EMPTY_CHILD};
    uint64_t cbms[4] = {0, 0, 0, 0};
    uint64_t my_bm = 0;
    for (int i = 0; i < nk; ++i) {
        auto [cid, bm] = build_rec(eng, raw_tids, kids[i].lo, kids[i].hi, kids[i].box);
        cids[i] = cid; cbms[i] = bm; my_bm |= bm;
    }
    Node& nd = eng.nodes[nid];
    for (int i = 0; i < nk; ++i) {
        nd.minx[i] = f32_down(kids[i].box.minx); nd.maxx[i] = f32_up(kids[i].box.maxx);
        nd.miny[i] = f32_down(kids[i].box.miny); nd.maxy[i] = f32_up(kids[i].box.maxy);
        nd.minz[i] = f32_down(kids[i].box.minz); nd.maxz[i] = f32_up(kids[i].box.maxz);
        nd.child[i] = cids[i]; nd.bloom[i] = cbms[i];
    }
    for (int i = nk; i < 4; ++i) {
        nd.minx[i] = nd.maxx[i] = nd.miny[i] = nd.maxy[i] = nd.minz[i] = nd.maxz[i] = 0.0f;
        nd.child[i] = EMPTY_CHILD; nd.bloom[i] = 0;
    }
    return {nid, my_bm};
}

static Engine* create(const Point* pts, const g4::Tags* tags, size_t n) {
    auto* eng = new Engine();
    eng->pts = pts; eng->n = n;
    uint32_t cap = 1024;
    eng->table.assign(cap, {0, nullptr, 0, 0});
    eng->mask = cap - 1;
    uint32_t n_terms = 0;
    std::vector<uint32_t> df;
    std::vector<uint32_t> raw_tids(n * 3);

    auto intern = [&](std::string_view tok) -> uint32_t {
        if ((n_terms + 1u) * 2u >= cap) {
            uint32_t nc = cap * 2u, nm = nc - 1u;
            std::vector<TermSlot> nt(nc, {0, nullptr, 0, 0});
            for (const auto& s : eng->table) if (s.hash) {
                uint32_t p = static_cast<uint32_t>(s.hash) & nm;
                while (nt[p].hash) p = (p + 1u) & nm;
                nt[p] = s;
            }
            eng->table.swap(nt); cap = nc; eng->mask = nm;
        }
        uint64_t h = hash_token(tok);
        uint32_t p = static_cast<uint32_t>(h) & eng->mask;
        for (;;) {
            auto& s = eng->table[p];
            if (!s.hash) {
                uint32_t id = n_terms++;
                s = {h, tok.data(), static_cast<uint32_t>(tok.size()), id};
                df.push_back(0);
                return id;
            }
            if (s.hash == h && s.len == tok.size() && std::memcmp(s.ptr, tok.data(), s.len) == 0)
                return s.term_id;
            p = (p + 1u) & eng->mask;
        }
    };

    for (size_t i = 0; i < n; ++i) {
        const auto& w = tags[i].words;
        for (int j = 0; j < 3; ++j) {
            uint32_t tid = intern(w[j]);
            raw_tids[i * 3 + j] = tid;
            bool dup = false;
            for (int k = 0; k < j; ++k) if (raw_tids[i * 3 + k] == tid) dup = true;
            if (!dup) ++df[tid];
        }
    }

    // Build flat rare postings for df <= RARE_MAX
    eng->rare_off.assign(n_terms, EMPTY_CHILD);
    eng->rare_cnt.assign(n_terms, 0);
    uint32_t tot_rare = 0;
    for (uint32_t t = 0; t < n_terms; ++t) {
        if (df[t] <= RARE_MAX) {
            eng->rare_off[t] = tot_rare;
            eng->rare_cnt[t] = df[t];
            tot_rare += df[t];
        }
    }
    eng->rare_postings.resize(tot_rare);
    std::vector<uint32_t> cur = eng->rare_off;
    for (size_t i = 0; i < n; ++i) {
        for (int j = 0; j < 3; ++j) {
            uint32_t tid = raw_tids[i * 3 + j];
            if (eng->rare_off[tid] == EMPTY_CHILD) continue;
            bool dup = false;
            for (int k = 0; k < j; ++k) if (raw_tids[i * 3 + k] == tid) dup = true;
            if (!dup) eng->rare_postings[cur[tid]++] = static_cast<uint32_t>(i);
        }
    }

    eng->pt_order.resize(n);
    for (size_t i = 0; i < n; ++i) eng->pt_order[i] = static_cast<uint32_t>(i);
    eng->pt_tids.resize(n * 3);
    BBox rbox = cbox(pts, eng->pt_order.data(), 0, static_cast<uint32_t>(n));
    eng->root = build_rec(*eng, raw_tids, 0, static_cast<uint32_t>(n), rbox).first;

    eng->nodes.shrink_to_fit(); eng->leaves.shrink_to_fit();
    eng->pt_order.shrink_to_fit(); eng->pt_tids.shrink_to_fit();
    eng->table.shrink_to_fit(); eng->rare_off.shrink_to_fit();
    eng->rare_cnt.shrink_to_fit(); eng->rare_postings.shrink_to_fit();
    return eng;
}

static size_t search(const Engine* eng, const g4::Query& q, uint32_t out[10]) {
    if (q.radius2 < 0.0 || std::isnan(q.radius2)) return 0;
    bool has_term = !q.term.empty();
    uint32_t qtid = 0;
    uint64_t qsig = 0;
    if (has_term) {
        uint64_t h = hash_token(q.term);
        uint32_t p = static_cast<uint32_t>(h) & eng->mask;
        bool found = false;
        for (;;) {
            const auto& s = eng->table[p];
            if (!s.hash) break;
            if (s.hash == h && s.len == q.term.size() && std::memcmp(s.ptr, q.term.data(), s.len) == 0) {
                qtid = s.term_id; found = true; break;
            }
            p = (p + 1u) & eng->mask;
        }
        if (!found) return 0;
        if (eng->rare_off[qtid] != EMPTY_CHILD) {
            struct Hit { double d2; uint32_t id; };
            Hit best[10]; int cnt = 0; double tau = q.radius2;
            uint32_t off = eng->rare_off[qtid], len = eng->rare_cnt[qtid];
            for (uint32_t i = 0; i < len; ++i) {
                const Point& pt = eng->pts[eng->rare_postings[off + i]];
                double d2 = dist2(q.center, pt);
                if (d2 > tau) continue;
                if (cnt < 10) {
                    int pos = cnt++;
                    while (pos > 0 && (d2 < best[pos-1].d2 || (d2 == best[pos-1].d2 && pt.id < best[pos-1].id))) {
                        best[pos] = best[pos-1]; --pos;
                    }
                    best[pos] = {d2, pt.id};
                    if (cnt == 10 && best[9].d2 < tau) tau = best[9].d2;
                } else if (d2 < best[9].d2 || (d2 == best[9].d2 && pt.id < best[9].id)) {
                    int pos = 9;
                    while (pos > 0 && (d2 < best[pos-1].d2 || (d2 == best[pos-1].d2 && pt.id < best[pos-1].id))) {
                        best[pos] = best[pos-1]; --pos;
                    }
                    best[pos] = {d2, pt.id};
                    if (best[9].d2 < tau) tau = best[9].d2;
                }
            }
            for (int i = 0; i < cnt; ++i) out[i] = best[i].id;
            return static_cast<size_t>(cnt);
        }
        qsig = bloom_sig(qtid);
    }

    struct Hit { double d2; uint32_t id; };
    Hit best[10]; int count = 0; double tau = q.radius2;
    auto to_bp = [](double t) {
        if (t == 0.0) return 0.0f;
        if (std::isinf(t)) return std::numeric_limits<float>::infinity();
        return static_cast<float>(t) * (1.0f + 2e-5f) + 1e-30f;
    };
    float bp = to_bp(tau);
    float qx_lo = f32_down(q.center.x), qx_hi = f32_up(q.center.x);
    float qy_lo = f32_down(q.center.y), qy_hi = f32_up(q.center.y);
    float qz_lo = f32_down(q.center.z), qz_hi = f32_up(q.center.z);
#if ABL_NEON
    float32x4_t vqx_lo = vdupq_n_f32(qx_lo), vqx_hi = vdupq_n_f32(qx_hi);
    float32x4_t vqy_lo = vdupq_n_f32(qy_lo), vqy_hi = vdupq_n_f32(qy_hi);
    float32x4_t vqz_lo = vdupq_n_f32(qz_lo), vqz_hi = vdupq_n_f32(qz_hi);
    float32x4_t vzero = vdupq_n_f32(0.0f);
#endif
    struct SI { uint32_t node; float d2; };
    SI stk[256]; int sp = 0; uint32_t cur = eng->root;
    for (;;) {
        if (cur & LEAF_FLAG) {
            const Leaf& lf = eng->leaves[cur & LEAF_MASK];
            for (uint32_t i = lf.start; i < lf.start + lf.count; ++i) {
                if (has_term) {
                    const uint32_t* t = eng->pt_tids.data() + i * 3;
                    if (t[0] != qtid && t[1] != qtid && t[2] != qtid) continue;
                }
                const Point& p = eng->pts[eng->pt_order[i]];
                double d2 = dist2(q.center, p);
                if (d2 > tau) continue;
                if (count < 10) {
                    int pos = count++;
                    while (pos > 0 && (d2 < best[pos-1].d2 || (d2 == best[pos-1].d2 && p.id < best[pos-1].id))) {
                        best[pos] = best[pos-1]; --pos;
                    }
                    best[pos] = {d2, p.id};
                    if (count == 10 && best[9].d2 < tau) { tau = best[9].d2; bp = to_bp(tau); }
                } else if (d2 < best[9].d2 || (d2 == best[9].d2 && p.id < best[9].id)) {
                    int pos = 9;
                    while (pos > 0 && (d2 < best[pos-1].d2 || (d2 == best[pos-1].d2 && p.id < best[pos-1].id))) {
                        best[pos] = best[pos-1]; --pos;
                    }
                    best[pos] = {d2, p.id};
                    if (best[9].d2 < tau) { tau = best[9].d2; bp = to_bp(tau); }
                }
            }
        } else {
            const Node& nd = eng->nodes[cur];
            float d2s[4];
#if ABL_NEON
            float32x4_t dx = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(nd.minx), vqx_hi), vsubq_f32(vqx_lo, vld1q_f32(nd.maxx))), vzero);
            float32x4_t dy = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(nd.miny), vqy_hi), vsubq_f32(vqy_lo, vld1q_f32(nd.maxy))), vzero);
            float32x4_t dz = vmaxq_f32(vmaxq_f32(vsubq_f32(vld1q_f32(nd.minz), vqz_hi), vsubq_f32(vqz_lo, vld1q_f32(nd.maxz))), vzero);
            vst1q_f32(d2s, vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz));
#else
            for (int c = 0; c < 4; ++c) {
                float dx = std::max(0.0f, std::max(nd.minx[c] - qx_hi, qx_lo - nd.maxx[c]));
                float dy = std::max(0.0f, std::max(nd.miny[c] - qy_hi, qy_lo - nd.maxy[c]));
                float dz = std::max(0.0f, std::max(nd.minz[c] - qz_hi, qz_lo - nd.maxz[c]));
                d2s[c] = (dx*dx + dy*dy) + dz*dz;
            }
#endif
            SI kids[4]; int nk = 0;
            for (int c = 0; c < 4; ++c) {
                if (nd.child[c] == EMPTY_CHILD || d2s[c] > bp) continue;
                if (has_term && (nd.bloom[c] & qsig) != qsig) continue;
                kids[nk++] = {nd.child[c], d2s[c]};
            }
            if (nk > 0) {
                for (int i = 1; i < nk; ++i) {
                    SI k = kids[i]; int j = i - 1;
                    while (j >= 0 && kids[j].d2 > k.d2) { kids[j+1] = kids[j]; --j; }
                    kids[j+1] = k;
                }
                for (int i = nk - 1; i >= 1; --i) stk[sp++] = kids[i];
                cur = kids[0].node;
                continue;
            }
        }
        bool found = false;
        while (sp > 0) { SI it = stk[--sp]; if (it.d2 <= bp) { cur = it.node; found = true; break; } }
        if (!found) break;
    }
    for (int i = 0; i < count; ++i) out[i] = best[i].id;
    return static_cast<size_t>(count);
}

} // namespace g4_bloom

// ============================================================================
// Paired Head-to-Head Ablation Driver: Design A (Neon) vs Design B (Bloom-BVH4)
// ============================================================================
using namespace std;
using namespace g4;
using Clock = chrono::steady_clock;

static Point origin4(mt19937_64& rng, int mode, uint32_t id) {
    auto u = [&]() { return generate_canonical<double, 53>(rng); };
    normal_distribution<double> gauss;
    double a = asin(2 * u() - 1), b = 6.283185307179586 * u();
    if (mode == 1 && u() < .9) {
        int city = int(u() * 24);
        a = .9 * sin(4.7 * city) + .001 * gauss(rng);
        b = 3.141592653589793 + city * 2.4 + .001 * gauss(rng);
    } else if (mode == 2) {
        a = (int(u() * 20) - 10) * .03 + .000003 * gauss(rng);
        b = 3.1 + .4 * u();
    }
    return {cos(a) * cos(b), cos(a) * sin(b), sin(a), id};
}

int main(int argc, char** argv) {
    size_t n = (argc > 1) ? stoull(argv[1]) : 100000;
    uint64_t seed = (argc > 2) ? stoull(argv[2]) : 42;
    const char* shapes[] = {"sphere", "urban", "roads"};
    const char* labels[] = {"nearest", "radius", "common", "local", "rare", "absent", "offroad"};

    cout << "shape,n,design,query,build_ms,extra_bytes,p50_ns,p99_ns\n";

    for (int mode = 0; mode < 3; ++mode) {
        mt19937_64 rng(seed + mode * 17);
        vector<string> dict(4352);
        for (size_t i = 0; i < dict.size(); ++i) dict[i] = "place" + to_string(i);
        auto local = [&](Point x) {
            return clamp(int((atan2(x.y, x.x) + M_PI) * 256 / (2 * M_PI)), 0, 255);
        };
        vector<Point> pts; vector<Tags> tags;
        pts.reserve(n); tags.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            auto p = origin4(rng, mode, uint32_t(i * 2654435761u));
            pts.push_back(p);
            tags.push_back({{rng() % 4 ? "shop" : "cafe", dict[local(p)], dict[256 + rng() % 4096]}});
        }

        int kinds = (mode == 2) ? 7 : 6;
        struct Req { Query q; int kind; };
        vector<Req> reqs;
        for (int i = 0; i < 6000; ++i) for (int k = 0; k < kinds; ++k) {
            Point p = origin4(rng, mode, 0);
            if (k == 6) {
                double lat = asin(p.z) + .00025, lon = atan2(p.y, p.x);
                p = {cos(lat) * cos(lon), cos(lat) * sin(lon), sin(lat), 0};
            }
            double r = pow(10., -6. + (rng() % 601) * .01);
            Query q{p, (k == 0 || k == 6) ? double(INFINITY) : r * r, {}};
            if (k == 2) q.term = "cafe";
            if (k == 3) q.term = dict[local(p)];
            if (k == 4) q.term = dict[256 + rng() % 4096];
            if (k == 5) q.term = "unknown";
            reqs.push_back({q, k});
        }
        shuffle(reqs.begin(), reqs.end(), rng);

        // Build & run Design A (Full Neon)
        auto t0 = Clock::now();
        void* engA = g4::create(pts.data(), tags.data(), n);
        double msA = chrono::duration<double, milli>(Clock::now() - t0).count();
        size_t memA = g4::bytes(engA);

        // Build & run Design B (Bloom-BVH4)
        t0 = Clock::now();
        auto* engB = g4_bloom::create(pts.data(), tags.data(), n);
        double msB = chrono::duration<double, milli>(Clock::now() - t0).count();
        size_t memB = engB->extra_bytes();

        vector<long long> timesA[7], timesB[7];
        int seen[7] = {};
        for (const auto& req : reqs) {
            uint32_t outA[10], outB[10];
            auto bA = Clock::now();
            size_t cA = g4::search(engA, req.q, outA);
            auto nsA = chrono::duration_cast<chrono::nanoseconds>(Clock::now() - bA).count();

            auto bB = Clock::now();
            size_t cB = g4_bloom::search(engB, req.q, outB);
            auto nsB = chrono::duration_cast<chrono::nanoseconds>(Clock::now() - bB).count();

            if (cA != cB || !equal(outA, outA + cA, outB)) {
                throw runtime_error("Ablation mismatch between Design A and Design B!");
            }
            if (++seen[req.kind] > 1000) {
                timesA[req.kind].push_back(nsA);
                timesB[req.kind].push_back(nsB);
            }
        }

        for (int k = 0; k < kinds; ++k) {
            sort(timesA[k].begin(), timesA[k].end());
            sort(timesB[k].begin(), timesB[k].end());
            size_t p50 = timesA[k].size() / 2;
            size_t p99 = (timesA[k].size() * 99) / 100;
            cout << shapes[mode] << ',' << n << ",neon_atlas_routed," << labels[k] << ','
                 << msA << ',' << memA << ',' << timesA[k][p50] << ',' << timesA[k][p99] << "\n";
            cout << shapes[mode] << ',' << n << ",bloom_bvh4," << labels[k] << ','
                 << msB << ',' << memB << ',' << timesB[k][p50] << ',' << timesB[k][p99] << "\n";
        }
        g4::release(engA);
        delete engB;
    }
    return 0;
}
