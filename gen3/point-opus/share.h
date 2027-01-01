#pragma once
// Sharing the point index with region data. Include after entry.cpp.
//
// The address of a place is (face, a, b): a cube face and two 32-bit coordinates,
// as computed by locate(). A cell is a prefix of each coordinate. Two pieces are
// shared here:
//  * Regions posts solid boxes under cells. A point query computes one address,
//    which finds both its neighbors and the regions that contain it.
//  * window() lists the points in a box from the point index's own row order.
#include <unordered_map>
namespace rows {
inline bool inside(const Box& b, const Point& q) {
    return q.x >= b.lo[0] && q.x <= b.hi[0] && q.y >= b.lo[1] && q.y <= b.hi[1] && q.z >= b.lo[2] && q.z <= b.hi[2];
}

class Regions {
    struct Item { Box box; u32 id; };
    vector<Item> items;
    std::unordered_map<u64, vector<u32>> posts; // cell -> items
    u32 depths = 0;                             // bit d: some cell has d bits per axis
    static u64 key(u32 face, int d, u32 a, u32 b) { // d <= 28 bits per axis, a leading 1 marks the length
        return u64(face) << 60 | (1ull << (2 * d)) | u64(a) << d | b; }
    // The patch of a cell lies in the ball around its middle that holds its corners.
    static bool meets(const Builder::Cell& c, const Box& box) {
        if (!Builder::reachable(c)) return false;
        Point k[4]; Builder::corners(c, k);
        double x = k[0].x + k[1].x + k[2].x + k[3].x, y = k[0].y + k[1].y + k[2].y + k[3].y, z = k[0].z + k[1].z + k[2].z + k[3].z, s = 1 / std::sqrt(x * x + y * y + z * z);
        Point mid{x * s, y * s, z * s, 0}; double r = 0; for (auto& p : k) r = std::max(r, dist2(mid, p));
        return Index::lower(box, mid) <= r * (1 + 1e-9) + 1e-20;
    }
public:
    // Cover the box's part of the sphere with at most about `most` cells.
    void add(const Box& box, u32 id, size_t most = 12) {
        u32 at = u32(items.size()); items.push_back({box, id});
        vector<Builder::Cell> level, next;
        for (u32 f = 0; f < 6; f++) if (Builder::Cell c{f, 0, 0, 0, 0}; meets(c, box)) level.push_back(c);
        while (!level.empty() && level[0].da < Builder::maxDepth) {
            next.clear();
            for (auto& c : level) for (int i = 0; i < 4; i++) { auto k = Builder::half(Builder::half(c, 0, i >> 1), 1, i & 1); if (meets(k, box)) next.push_back(k); }
            if (next.size() > most) break;
            level.swap(next);
        }
        for (auto& c : level) posts[key(c.face, c.da, c.a, c.b)].push_back(at), depths |= 1u << c.da;
    }
    // Every region containing q, each once, in no particular order.
    template <class F> void containing(const Point& q, F found) const {
        Place w = locate(q);
        for (u32 left = depths; left; left &= left - 1) {
            int d = __builtin_ctz(left);
            auto it = posts.find(key(w.face, d, d ? w.a >> (32 - d) : 0, d ? w.b >> (32 - d) : 0));
            if (it != posts.end()) for (u32 i : it->second) if (inside(items[i].box, q)) found(items[i].id); // exact
        }
    }
};

// Every indexed point in the closed box. Needs an index built with tuning.keepTree.
template <class F> void window(const Index& ix, const Box& box, F found, u32 node = 0) {
    const Branch& t = ix.tree[node];
    for (int i = 0; i < 3; i++) if (t.box.lo[i] > box.hi[i] || t.box.hi[i] < box.lo[i]) return;
    if (t.hi - t.lo > Index::leafSize && t.right) { window(ix, box, found, node + 1); window(ix, box, found, t.right); return; }
    for (u32 i = t.lo; i < t.hi; i++) if (const Point& p = ix.points[ix.order[i]]; inside(box, p)) found(p.id);
}
} // namespace rows
