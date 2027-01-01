#pragma once
// Controls for the comparison: an exhaustive scan and a packed R-tree. Both use
// whole objects, a bounding box test, then the whole boundary. Written without
// the atlas's fragments, but sharing the exact segment predicates.
#include "build.h"
#include <numeric>
namespace geo {
class Plain {
    struct Box4 { i32 lo[4], hi[4]; };
    const Input& in; std::vector<Box4> box; std::vector<u32> order;
    std::vector<std::vector<Box4>> levels; static constexpr u32 fan = 8;
    static bool meet(const Box4& a, const Box4& b) {
        using V = i32 __attribute__((vector_size(16))); V al, ah, bl, bh;
        memcpy(&al, a.lo, 16); memcpy(&ah, a.hi, 16); memcpy(&bl, b.lo, 16); memcpy(&bh, b.hi, 16);
        return !__builtin_reduce_or((al > bh) | (ah < bl));
    }
    static bool inside(const Box4& a, const Box4& w) { for (int i = 0; i < 4; i++) if (a.lo[i] < w.lo[i] || a.hi[i] > w.hi[i]) return false; return true; }
    bool test(u32 r, const Box4& w) const {
        const Object& o = in.objects[r]; if (!meet(box[r], w)) return false;
        bool timed = o.kind != 'T';
        Box4 b = box[r]; if (timed) b.lo[3] = w.lo[3], b.hi[3] = w.hi[3];
        if (o.kind == 'P' || o.kind == 'V' || inside(b, w)) return true;
        if (o.kind == 'T') {
            i32 lo[3] = {w.lo[0], w.lo[1], w.lo[3]}, hi[3] = {w.hi[0], w.hi[1], w.hi[3]};
            for (u64 i = o.first; i + 1 < o.first + o.count; i++) if (touch3(in.timed[i].data(), in.timed[i + 1].data(), lo, hi)) return true;
            return false;
        }
        bool odd = false;
        for (u64 i = o.first; i + 1 < o.first + o.count; i++) {
            auto *a = in.flat[i].data(), *c = in.flat[i + 1].data();
            if (touch2(a, c, w.lo, w.hi)) return true;
            if (o.kind == 'G') odd ^= rightOf(a[0], a[1], c[0], c[1], w.lo[0], w.lo[1]);
        }
        return odd;
    }
    void pack(size_t lo, size_t hi, int axis) { // sort-tile-recursive over x, y, z, t
        if (hi - lo <= fan || axis == 4) return;
        std::sort(order.begin() + lo, order.begin() + hi, [&](u32 a, u32 b) {
            return i64(box[a].lo[axis]) + box[a].hi[axis] < i64(box[b].lo[axis]) + box[b].hi[axis]; });
        double leaves = std::ceil(double(hi - lo) / fan); size_t parts = std::ceil(std::pow(leaves, 1. / (4 - axis)));
        size_t step = (size_t(std::ceil(leaves / parts))) * fan;
        for (size_t i = lo; i < hi; i += step) pack(i, std::min(hi, i + step), axis + 1);
    }
    void walk(int level, size_t i, const Box4& w, Ranks& out) const {
        size_t end = std::min((i + 1) * fan, level ? levels[level - 1].size() : order.size());
        for (size_t k = i * fan; k < end; k++) {
            if (!level) { if (test(order[k], w)) out.add(order[k]); }
            else if (meet(levels[level - 1][k], w)) walk(level - 1, k, w, out);
        }
    }
    static Box4 window(const i64 q[8]) {
        Box4 w; for (int i = 0; i < 4; i++) { w.lo[i] = std::clamp<i64>(q[i], -Reach - 1, Reach + 1) + Bias; w.hi[i] = std::clamp<i64>(q[i + 4], -Reach - 1, Reach + 1) + Bias; }
        return w;
    }
public:
    explicit Plain(const Input& input) : in(input) {
        for (auto& o : in.objects) {
            Box4 b{{INT32_MAX, INT32_MAX, Bias, INT32_MIN}, {INT32_MIN, INT32_MIN, Bias, INT32_MAX}};
            if (o.kind == 'P' || o.kind == 'V') for (int a = 0; a < 3; a++) b.lo[a] = o.lo[a], b.hi[a] = o.hi[a];
            else {
                if (o.kind == 'T') b.lo[3] = INT32_MAX, b.hi[3] = INT32_MIN;
                for (u64 i = o.first; i < o.first + o.count; i++) for (int a = 0; a < (o.kind == 'T' ? 3 : 2); a++) {
                    i32 x = o.kind == 'T' ? in.timed[i][a] : in.flat[i][a]; int k = a == 2 ? 3 : a;
                    b.lo[k] = std::min(b.lo[k], x); b.hi[k] = std::max(b.hi[k], x);
                }
            }
            box.push_back(b);
        }
        order.resize(box.size()); std::iota(order.begin(), order.end(), 0);
        pack(0, order.size(), 0);
        std::vector<Box4> below; for (u32 r : order) below.push_back(box[r]);
        while (below.size()) {
            std::vector<Box4> up;
            for (size_t i = 0; i < below.size(); i += fan) {
                Box4 b = below[i];
                for (size_t k = i; k < std::min(i + fan, below.size()); k++) for (int a = 0; a < 4; a++)
                    b.lo[a] = std::min(b.lo[a], below[k].lo[a]), b.hi[a] = std::max(b.hi[a], below[k].hi[a]);
                up.push_back(b);
            }
            levels.push_back(up); if (up.size() == 1) break; below = std::move(up);
        }
    }
    void scan(const i64 q[8], Ranks& out) const { Box4 w = window(q); for (u32 r = 0; r < box.size(); r++) if (test(r, w)) out.add(r); }
    void tree(const i64 q[8], Ranks& out) const { if (levels.empty()) return; Box4 w = window(q); walk(levels.size() - 1, 0, w, out); }
    size_t bytes() const { size_t b = order.size() * 4; for (auto& l : levels) b += l.size() * sizeof(Box4); return b + box.size() * sizeof(Box4); }
};
} // namespace geo
