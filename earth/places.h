#pragma once
// Exact nearest ten places on Earth, as unit vectors. Most queries read one cell
// record, which holds every place that can be among the ten nearest of any origin in
// that cell. The rest go to the shared tree, which is exact on its own.
#include "cells_build.h"
namespace earth {
constexpr double radius = 6371000; // meters, spherical Earth
// Degrees to a unit vector. Every longitude of a pole, and both names of the date
// line, give the same place.
inline Spot spot(double latitude, double longitude) {
    if (!(std::fabs(latitude) <= 90 && std::fabs(longitude) <= 180)) throw std::invalid_argument("latitude or longitude out of range");
    if (std::fabs(latitude) == 90) return {0, 0, latitude > 0 ? 1. : -1.};
    if (longitude == 180) longitude = -180;
    double a = latitude * (M_PI / 180), b = longitude * (M_PI / 180), c = std::cos(a); return {c * std::cos(b), c * std::sin(b), std::sin(a)};
}
// Squared chord for a distance along the surface, the unit of every radius below.
inline double chord2(double meters) { double s = 2 * std::sin(std::min(meters / (2 * radius), M_PI / 2)); return meters < 0 ? -1 : s * s; }
// Cell records assume points on the sphere to within rounding, well inside their
// error bounds.
inline bool onSphere(const Spot& p) { return std::fabs(p[0] * p[0] + p[1] * p[1] + p[2] * p[2] - 1) <= 4e-15; }

struct Plan {
    double bytesPerPlace = 126; // target for the whole index. Cells get what the tree leaves
    bool cells = true, labelCells = true;
    double share = .125;        // labels on at least this share of places are bitmaps in the tree
    size_t common = 1000;       // labels on at least this many places get cells while space lasts
    double each = 70, eachLabel = 60; // most bytes of cells per place, and again per common label on it
    double work = 1600;         // most build effort, in candidates examined per place
    double worth = .0002;       // expected queries per candidate examined, below which
                                // space without places is left to the tree
};
class Places {
    const Spot* points; size_t n; core::Tree<3> tree;
    Atlas all; vector<std::unique_ptr<Chart>> charts; vector<Atlas> atlases; vector<u32> chart; // by label, or none
    EARTH_INLINE int within(const Atlas& a, const Place& w, const Spot& q, double r2, u32* out) const { // -1: ask the tree
        u32 line = a.find(w); if (__builtin_expect(line == none, 0)) return -1;
        double r = std::min(r2, 1e30); int got = a.fast(line, w, float(r), out);
        return __builtin_expect(got < 0, 0) ? int(a.careful(line, w, q, r, points, out)) : got;
    }
public:
    // Places must be unit vectors, outlive the index and stay unchanged. Labels are as
    // in core::Tree. With cells, common labels use bitmaps in the tree, since the tree
    // then rarely answers for them.
    Places(const Spot* p, size_t count, const u32* labels = nullptr, const u32* start = nullptr, const Plan& plan = {})
        : points(p), n(count), tree(p, count, labels, start, plan.cells && plan.labelCells ? core::Options{12, plan.share} : core::Options{}) {
        for (size_t i = 0; i < n; i++) if (!onSphere(p[i])) throw std::invalid_argument("place is not a unit vector");
        if (!plan.cells || n < AtlasBuilder::smallest || n > lowbits) return;
        auto spare = [&] { double left = plan.bytesPerPlace * double(n) - double(bytes()) - 65536; return left > 0 ? size_t(left) : 0; };
        auto build = [&](vector<Site> set, size_t budget, const AtlasBuilder::Origins* origins) { charts.push_back(std::make_unique<Chart>()); AtlasBuilder(*charts.back(), std::move(set), budget, plan.work, plan.worth, origins).run(); atlases.push_back(charts.back()->view); };
        const vector<u32> order = tree.order(); auto site = [&](u32 row) { return Site{p[row][0], p[row][1], p[row][2], row}; };
        struct Heavy { size_t count; u32 label; }; vector<Heavy> heavy;
        if (labels && plan.labelCells) {
            size_t total = start ? start[n] : n; vector<u32> c; for (size_t i = 0; i < total; i++) { if (labels[i] >= c.size()) c.resize(labels[i] + 1); c[labels[i]]++; }
            for (u32 l = 0; l < c.size(); l++) if (c[l] >= AtlasBuilder::smallest && c[l] >= plan.common) heavy.push_back({c[l], l});
            std::sort(heavy.begin(), heavy.end(), [](auto& a, auto& b) { return a.count > b.count; });
        }
        // All places come first, then labels from the largest down while there is room.
        size_t room = spare() * 24 / 25; // the directory takes the remainder
        vector<Site> set; set.reserve(n); for (u32 r : order) set.push_back(site(r)); build(std::move(set), heavy.empty() ? room : std::min(room, size_t(plan.each * double(n))), nullptr); all = atlases[0];
        if (heavy.empty()) return;
        AtlasBuilder::Origins origins; for (size_t i = 0, step = 1 + n / 200000; i < n; i += step) { Place w = locate(p[order[i]].data()); origins[w.face].push_back({w.a, w.b}); }
        for (auto& h : heavy) {
            size_t want = size_t(plan.eachLabel * double(h.count)); if (spare() * 24 / 25 < want) continue;
            vector<u8> has(n); for (size_t i = 0; i < n; i++) for (size_t k = start ? start[i] : i, e = start ? start[i + 1] : i + 1; k < e; k++) has[i] |= labels[k] == h.label;
            set.clear(); for (u32 r : order) if (has[r]) set.push_back(site(r));
            if (set.size() < AtlasBuilder::smallest) continue; // the count includes repeats on one place
            if (chart.size() <= h.label) chart.resize(h.label + 1, none);
            chart[h.label] = u32(atlases.size()); build(std::move(set), want, &origins); set = {};
        }
    }
    Places(const Places&) = delete; Places& operator=(const Places&) = delete;
    size_t bytes() const { size_t b = sizeof *this - sizeof tree + tree.bytes() + atlases.capacity() * sizeof(Atlas) + charts.capacity() * sizeof charts[0] + chart.capacity() * 4; for (auto& c : charts) b += c->bytes(); return b; }
    // Up to ten rows with squared chord <= r2, in (squared chord, row) order. Returns how
    // many; slots of `out` past that are unspecified.
    EARTH_INLINE size_t search(const Spot& q, u32 out[10], double r2 = INFINITY) const {
        if (__builtin_expect(all.dir != nullptr && onSphere(q) && r2 >= 0, 1)) { int got = within(all, locate(q.data()), q, r2, out); if (__builtin_expect(got >= 0, 1)) return size_t(got); }
        return tree.search(q, out, r2);
    }
    EARTH_INLINE size_t searchLabel(const Spot& q, u32 label, u32 out[10], double r2 = INFINITY) const {
        if (label < chart.size() && chart[label] != none && onSphere(q) && r2 >= 0) { int got = within(atlases[chart[label]], locate(q.data()), q, r2, out); if (__builtin_expect(got >= 0, 1)) return size_t(got); }
        return tree.searchLabel(q, label, out, r2);
    }
    // What answers a nearest-ten search, for measurements: a record as is, a record
    // after comparing doubles, or the tree. A null label means any.
    enum Path { RECORD_FAST, RECORD_CAREFUL, TREE };
    const Atlas* atlas(const u32* label = nullptr) const { const Atlas* a = label ? (*label < chart.size() && chart[*label] != none ? &atlases[chart[*label]] : nullptr) : &all; return a && a->dir ? a : nullptr; }
    Path path(const Spot& q, const u32* label = nullptr) const {
        const Atlas* a = atlas(label); if (!a || !onSphere(q)) return TREE;
        Place w = locate(q.data()); u32 o[10], line = a->find(w); return line == none ? TREE : a->fast(line, w, INFINITY, o) < 0 ? RECORD_CAREFUL : RECORD_FAST;
    }
};
} // namespace earth
