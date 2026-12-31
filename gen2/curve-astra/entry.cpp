#include "api.h"
#include <algorithm>
#include <arm_neon.h>
#include <bit>
#include <cmath>
#include <numeric>
#include <vector>

namespace {
using U = uint32_t;
double axis(const Point &p, U a) { return a == 0 ? p.x : a == 1 ? p.y : p.z; }
struct Box {
    Point lo, hi;
    double bound(const Point &q) const {
        return dist2(q, {std::clamp(q.x, lo.x, hi.x), std::clamp(q.y, lo.y, hi.y),
                         std::clamp(q.z, lo.z, hi.z), 0});
    }
};
struct Split {
    float cut;
    U a;
};
struct Hit {
    double d;
    U id, i;
    bool operator<(Hit b) const { return d < b.d || (d == b.d && id < b.id); }
};
template <int K> struct Best {
    Hit h[K];
    int count = 0;
    double limit() const { return count == K ? h[0].d : INFINITY; }
    void add(Hit v) {
        if (count < K) {
            h[count++] = v;
            if (count == K)
                std::make_heap(h, h + K);
        } else if (v < h[0]) {
            int i = 0;
            while (i * 2 + 1 < K) {
                int j = i * 2 + 1;
                if (j + 1 < K && h[j] < h[j + 1])
                    ++j;
                if (!(v < h[j]))
                    break;
                h[i] = h[j];
                i = j;
            }
            h[i] = v;
        }
    }
    void finish() { std::sort(h, h + count); }
};
using V = uint32x4_t;
inline void ce(V &a, V &b) {
    V lo = vminq_u32(a, b);
    b = vmaxq_u32(a, b);
    a = lo;
}
inline V rev(V a) {
    a = vrev64q_u32(a);
    return vextq_u32(a, a, 2);
}
inline V merge4(V a) {
    V b = vextq_u32(a, a, 2);
    V l = vminq_u32(a, b), h = vmaxq_u32(a, b);
    a = vcombine_u32(vget_low_u32(l), vget_low_u32(h));
    b = vrev64q_u32(a);
    l = vminq_u32(a, b);
    h = vmaxq_u32(a, b);
    return vtrn1q_u32(l, h);
}
inline void transpose(V &a, V &b, V &c, V &d) {
    V ab = vtrn1q_u32(a, b), ba = vtrn2q_u32(a, b), cd = vtrn1q_u32(c, d), dc = vtrn2q_u32(c, d);
    a = vcombine_u32(vget_low_u32(ab), vget_low_u32(cd));
    b = vcombine_u32(vget_low_u32(ba), vget_low_u32(dc));
    c = vcombine_u32(vget_high_u32(ab), vget_high_u32(cd));
    d = vcombine_u32(vget_high_u32(ba), vget_high_u32(dc));
}
inline void merge8(V &a, V &b) {
    ce(a, b);
    a = merge4(a);
    b = merge4(b);
}
inline void pair16(V &a, V &b, V &c, V &d) {
    V r = rev(d);
    d = rev(c);
    c = r;
    ce(a, c);
    ce(b, d);
    merge8(a, b);
    merge8(c, d);
}
// Sort four independent lanes of eight, then merge their sorted runs.
inline void select12(V *v, U *out) {
    auto &a = v[0];
    auto &b = v[1];
    auto &c = v[2];
    auto &d = v[3];
    auto &e = v[4];
    auto &f = v[5];
    auto &g = v[6];
    auto &h = v[7];
    ce(a, b);
    ce(c, d);
    ce(e, f);
    ce(g, h);
    ce(a, c);
    ce(b, d);
    ce(e, g);
    ce(f, h);
    ce(b, c);
    ce(f, g);
    ce(a, e);
    ce(d, h);
    ce(b, f);
    ce(c, g);
    ce(b, e);
    ce(d, g);
    ce(c, e);
    ce(d, f);
    ce(d, e);
    transpose(a, b, c, d);
    transpose(e, f, g, h);
    pair16(a, e, b, f);
    pair16(c, g, d, h);
    a = vminq_u32(a, rev(h));
    e = vminq_u32(e, rev(d));
    b = vminq_u32(b, rev(g));
    f = vminq_u32(f, rev(c));
    ce(a, b);
    ce(e, f);
    merge8(a, e);
    ce(b, f);
    vst1q_u32(out, a);
    vst1q_u32(out + 4, e);
    vst1q_u32(out + 8, merge4(b));
}
struct alignas(128) Packet {
    double x[32], y[32], z[32];
    U ids[32];
};
struct Region {
    Point center;
    double r32, r72;
    double checkpoint[4];
    U tail[40];
};
struct Index {
    std::vector<Point> sorted;
    const Point *p;
    U n, m;
    std::vector<U> order;
    std::vector<Box> box;
    std::vector<Split> split;
    std::vector<Region> regions;
    std::vector<Packet> packets;
    std::vector<std::pair<U, U>> ranges;
    void partition(U i, U l, U r) {
        Point a = p[order[l]], b = a;
        for (U j = l + 1; j < r; j++) {
            Point t = p[order[j]];
            a.x = std::min(a.x, t.x);
            a.y = std::min(a.y, t.y);
            a.z = std::min(a.z, t.z);
            b.x = std::max(b.x, t.x);
            b.y = std::max(b.y, t.y);
            b.z = std::max(b.z, t.z);
        }
        box[i] = {a, b};
        if (r - l <= 20) {
            split[i] = {0, U(ranges.size()) * 4 + 3};
            ranges.emplace_back(l, r);
            return;
        }
        U dim = b.x - a.x > b.y - a.y ? 0 : 1;
        if (b.z - a.z > axis(b, dim) - axis(a, dim))
            dim = 2;
        U mid = (l + r) / 2;
        auto it = order.begin();
        auto less = [&](U j, U k) { return axis(p[j], dim) < axis(p[k], dim); };
        std::nth_element(it + l, it + mid, it + r, less);
        // Favor a wide gap in the middle quarter, with a penalty for imbalance.
        {
            U low = l + (r - l) * 3 / 8, high = r - (r - l) * 3 / 8;
            std::nth_element(it + l, it + low - 1, it + mid, less);
            std::nth_element(it + mid, it + high, it + r, less);
            std::sort(it + low, it + high, less);
            double score = 0;
            for (U j = low; j <= high; j++) {
                double gap = axis(p[order[j]], dim) - axis(p[order[j - 1]], dim);
                double val = gap / (1 + 8 * std::abs(double(j) - (l + r) * .5) / (r - l));
                if (val > score) {
                    score = val;
                    mid = j;
                }
            }
        }
        U child = split.size();
        split.resize(child + 2);
        box.resize(child + 2);
        partition(child, l, mid);
        partition(child + 1, mid, r);
        split[i] = {float((axis(box[child].hi, dim) + axis(box[child + 1].lo, dim)) * 0.5),
                    child * 4 + dim};
    }
    template <int K> void visit(U i, const Point &q, Best<K> &best) const {
        U code = split[i].a;
        if ((code & 3) == 3) {
            auto [start, end] = ranges[code >> 2];
            for (U t = start; t < end; t++) {
                U k = t;
                double d = dist2(q, p[k]);
                if (d <= best.limit())
                    best.add({d, p[k].id, k});
            }
            return;
        }
        U a = code >> 2, b = a + 1;
        double x = box[a].bound(q), y = box[b].bound(q);
        if (x > y) {
            std::swap(a, b);
            std::swap(x, y);
        }
        // At build time any subset of tied sites at the boundary suffices.
        // At query time every tie matters, including a smaller arbitrary ID.
        if (K == 10 ? x <= best.limit() : x < best.limit())
            visit(a, q, best);
        if (K == 10 ? y <= best.limit() : y < best.limit())
            visit(b, q, best);
    }
    std::vector<U> grid;
    U mask;
    // Map each projected square and hemisphere to a shared ancestor.
    // Even a misroute is safe: the certificate uses the actual query.
    void directory() {
        U side = std::bit_floor(U(sqrt(n * .32)));
        mask = side - 1;
        grid.resize(side * side * 2);
        for (U t = 0; t < grid.size(); ++t) {
            double x = 2. * (t & mask) / side - 1, y = 2. * ((t / side) & mask) / side - 1;
            double step = 2. / side;
            double lo[] = {x, y, 0}, hi[] = {x + step, y + step, 1};
            double ax = fabs(x + step * .5), ay = fabs(y + step * .5);
            double mn = std::max(0., ax - step * .5), mx = ax + step * .5;
            double ny = std::max(0., ay - step * .5), my = ay + step * .5;
            lo[2] = sqrt(std::max(0., 1 - mx * mx - my * my - 1e-14));
            hi[2] = sqrt(std::max(0., 1 - mn * mn - ny * ny + 1e-14));
            if (t >= side * side) {
                std::swap(lo[2], hi[2]);
                lo[2] *= -1;
                hi[2] *= -1;
            }
            U i = 1;
            while ((split[i].a & 3) != 3) {
                Split s = split[i];
                U d = s.a & 3;
                if (lo[d] < s.cut && hi[d] >= s.cut)
                    break;
                i = (s.a >> 2) + (lo[d] >= s.cut);
            }
            grid[t] = i;
        }
    }
    Index(const Point *points, U size) : p(points), n(size), m(0), order(n), box(2), split(2) {
        std::iota(order.begin(), order.end(), 0u);
        partition(1, 0, n);
        sorted.resize(n);
        for (U t = 0; t < n; t++)
            sorted[t] = p[order[t]];
        p = sorted.data();
        std::vector<U>().swap(order);
        m = ranges.size();
        regions.resize(m);
        packets.resize(m);
        box.shrink_to_fit();
        split.shrink_to_fit();
        ranges.shrink_to_fit();
        if (n < 32)
            return;
        directory();
        for (U node = 1; node < split.size(); node++) {
            U code = split[node].a;
            if ((code & 3) != 3)
                continue;
            U j = code >> 2;
            auto &[a, b] = box[node];
            auto &reg = regions[j];
            Point c = {(a.x + b.x) * .5, (a.y + b.y) * .5, (a.z + b.z) * .5, 0};
            reg.center = c;
            Best<73> best;
            visit(1, c, best);
            best.finish();
            reg.r32 = n > 32 ? sqrt(best.h[32].d) : INFINITY;
            reg.r72 = n > 72 ? sqrt(best.h[72].d) : INFINITY;
            for (U t = 0; t < 4; t++) {
                U k = 40 + 8 * t;
                reg.checkpoint[t] = k < n ? sqrt(best.h[k].d) : INFINITY;
            }
            auto &s = packets[j];
            for (int t = 0; t < 32; t++) {
                Point w = p[best.h[t].i];
                s.x[t] = w.x;
                s.y[t] = w.y;
                s.z[t] = w.z;
                s.ids[t] = w.id;
            }
            for (U t = 32; t < std::min(n, 72u); t++)
                reg.tail[t - 32] = best.h[t].i;
        }
    }
    [[gnu::noinline]] void exact(const Point &q, U *out) const {
        Best<10> best;
        visit(1, q, best);
        best.finish();
        for (int i = 0; i < 10; i++)
            out[i] = best.h[i].id;
    }
    [[gnu::noinline]] void bounded(const Point &q, U *out, double limit) const {
        Hit best[10];
        for (auto &h : best)
            h = {INFINITY, 0, 0};
        // Each split retains at most ceil(5/8 of the rows) on either side.
        U stack[64], size = 0;
        stack[size++] = 1;
        while (size) {
            U i = stack[--size];
            U code = split[i].a;
            if ((code & 3) != 3) {
                U a = code >> 2;
                if (box[a].bound(q) <= limit)
                    stack[size++] = a;
                if (box[a + 1].bound(q) <= limit)
                    stack[size++] = a + 1;
                continue;
            }
            auto [l, r] = ranges[code >> 2];
            for (; l < r; ++l) {
                double d = dist2(q, p[l]);
                if (d > limit)
                    continue;
                Hit h{d, p[l].id, l};
                if (h < best[9]) {
                    int t = 9;
                    while (t && h < best[t - 1]) {
                        best[t] = best[t - 1];
                        --t;
                    }
                    best[t] = h;
                    limit = std::min(limit, best[9].d);
                }
            }
        }
        for (int k = 0; k < 10; k++)
            out[k] = best[k].id;
    }
    void query(const Point &q, U *out) const {
#ifdef TREE_ONLY
        return exact(q, out);
#endif
        if (n < 32)
            return exact(q, out);
        double pos[] = {q.x, q.y, q.z};
#ifdef NO_GRID
        U i = 1;
#else
        U side = mask + 1;
        U x = std::min(mask, U((q.x + 1) * (.5 * side)));
        U y = std::min(mask, U((q.y + 1) * (.5 * side)));
        U i = grid[x + side * (y + side * (q.z < 0))];
#endif
        while ((split[i].a & 3) != 3) {
            Split s = split[i];
            i = (s.a >> 2) + (pos[s.a & 3] >= s.cut);
        }
        U j = split[i].a >> 2;
        const auto &s = packets[j];
        const auto &reg = regions[j];
        __builtin_prefetch(&reg);
        double ds[32];
        V keys[8];
#pragma clang loop unroll(full)
        for (int t = 0; t < 32; t += 4) {
            auto calc = [&](int k) {
                auto x = vld1q_f64(s.x + k) - q.x, y = vld1q_f64(s.y + k) - q.y,
                     z = vld1q_f64(s.z + k) - q.z;
                auto d = (x * x + y * y) + z * z;
                vst1q_f64(ds + k, d);
                return vcvt_f32_f64(d);
            };
            auto f = vcombine_f32(calc(t), calc(t + 2));
            keys[t / 4] = (vreinterpretq_u32_f32(f) & ~31u) | V{U(t), U(t + 1), U(t + 2), U(t + 3)};
        }
        // The rounded nonnegative keys are monotone. Reject any collision
        // in the ten winners or across the cut, before relying on their order.
        U top[12];
        select12(keys, top);
        U collision = 0;
#pragma clang loop unroll(full)
        for (int k = 0; k < 10; k++)
            collision |= (top[k] >> 5) == (top[k + 1] >> 5);
        if (collision)
            return exact(q, out);
        // Triangle inequality excludes all points outside the stored ball.
        // The absolute guard covers roundoff in unit-scale double arithmetic.
        double offset = sqrt(dist2(q, reg.center));
        double radius = sqrt(ds[top[9] & 31]);
        if (offset + radius + 1e-13 < reg.r32) {
#pragma clang loop unroll(full)
            for (int k = 0; k < 10; k++)
                out[k] = s.ids[top[k] & 31];
            return;
        }
        if (offset + radius + 1e-13 >= reg.r72) {
            if (offset > reg.r72 * 1.5)
                return exact(q, out);
            return bounded(q, out, ds[top[9] & 31]);
        }
        Hit best[10];
        for (int k = 0; k < 10; k++) {
            U t = top[k] & 31;
            best[k] = {ds[t], s.ids[t], 0};
        }
        for (U t = 0; t < std::min(n, 72u) - 32; t++) {
            if (t && !(t & 7) && offset + radius + 1e-13 < reg.checkpoint[t / 8 - 1])
                break;
            U k = reg.tail[t];
            double d = dist2(q, p[k]);
            Hit h{d, p[k].id, k};
            if (h < best[9]) {
                int t = 9;
                while (t && h < best[t - 1]) {
                    best[t] = best[t - 1];
                    --t;
                }
                best[t] = h;
            }
        }
        for (int k = 0; k < 10; k++)
            out[k] = best[k].id;
    }
};
} // namespace
extern "C" void *build(const Point *p, size_t n) { return new Index(p, n); }
extern "C" void destroy(void *i) { delete static_cast<Index *>(i); }
extern "C" void nearest(void *i, const Point &q, U out[10]) { static_cast<Index *>(i)->query(q, out); }
