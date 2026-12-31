// An address is a rank in a codebook of spherical coverings. There are no
// cells and no prefixes. Every region is covered by hexagonally staggered
// centres, and strings are spent in shortlex order on the places most likely
// to be named. All permanent arithmetic is + - * / sqrt floor ceil on IEEE
// doubles, never libm, so meanings do not drift between platforms.
#pragma once
#include "prior.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace codec {

using u64 = uint64_t;
constexpr double PI = 3.14159265358979323846, RAD = PI / 180, R = 6371000, ROOT3 = 1.7320508075688772;
constexpr int A = 94, FIRST = 33;

inline double stable_cos(double x) {
    double y = x * x, s = 1;
    for (int k = 26; k >= 2; k -= 2) s = 1 - y * s / double(k * (k - 1));
    return s;
}

struct Strip { double lo, hi, cap; u64 rows, cols, base; };  // radians. cap bounds cos over the strip
struct Region { double lo, hi, west, width; u64 first, count; bool ring; };  // strips [first, first+count)
struct Shelf { int level, tier; u64 begin, end; };

class Book {
    static constexpr double metres[3] = {3, 100, 10000};
    static constexpr int band[3] = {1000, 150, 12};  // lattice rows per strip
    enum { CORE, METRO, SETTLED, LAND, WORLD };
    struct Entry { int length, level, tier; };
    // What each string length buys, in rank order within the length.
    static constexpr Entry plan[] = {
        {1, 2, CORE}, {2, 2, METRO}, {3, 2, LAND}, {4, 2, WORLD}, {4, 1, METRO}, {5, 1, LAND},
        {5, 0, CORE}, {6, 1, WORLD}, {6, 0, METRO}, {6, 0, SETTLED}, {7, 0, WORLD}};

    struct Section { Shelf shelf; std::vector<Region> regions; };
    std::vector<Section> sections;
    std::vector<Strip> strips;

    static double radius(int level) { return metres[level] * (1 - 1e-6) / R; }

    void cover(Section &sec, double lo, double hi, double west, double width, bool ring, u64 &at) {
        double s = radius(sec.shelf.level), step = (1.5 * band[sec.shelf.level] - .5) * s;
        Region g{lo, hi, west, width, strips.size(), 0, ring};
        g.count = u64(std::max(1., std::ceil((hi - lo) / step)));
        for (u64 i = 0; i < g.count; i++) {
            double a = lo + double(i) * step, b = i + 1 == g.count ? hi : lo + double(i + 1) * step;
            double cap = a <= 0 && b >= 0 ? 1 : stable_cos(std::min(std::fabs(a), std::fabs(b)));
            cap = std::min(1., cap + 1e-14);
            double w = width * cap, h = b - a;
            u64 rows, cols;
            if (!ring && w * w + h * h <= 4 * s * s) rows = cols = 1;
            else {
                rows = u64(std::max(1., std::ceil((h / s + .5) / 1.5 - 1e-9)));
                cols = u64(std::max(1., std::ceil(w / (ROOT3 * s) + (ring ? 0 : .5))));
            }
            strips.push_back({a, b, cap, rows, cols, at});
            at += rows * cols;
        }
        sec.regions.push_back(g);
    }
    void square(Section &sec, const int16_t *c, double half_lat, double half_x, u64 &at) {
        double lat = c[0] / 100. * RAD, lon = c[1] / 100. * RAD, lo = lat - half_lat, hi = lat + half_lat;
        double cap = lo <= 0 && hi >= 0 ? 1 : stable_cos(std::min(std::fabs(lo), std::fabs(hi)));
        double half = half_x / cap;
        cover(sec, lo, hi, lon - half, 2 * half, false, at);
    }
    // Centre row j, column i, clamped into its strip. Longitude may exceed pi.
    static void centre(const Region &g, const Strip &t, double s, u64 j, u64 i, double &lat, double &lon) {
        if (!g.ring && t.rows * t.cols == 1) {
            lat = (t.lo + t.hi) / 2;
            lon = g.west + g.width / 2;
            return;
        }
        double pitch = g.ring ? g.width / double(t.cols) : ROOT3 * s / t.cap;
        lat = std::min(t.hi, t.lo + (.5 + 1.5 * double(j)) * s);
        lon = std::min(g.west + g.width, g.west + (double(i) + (j % 2 ? 0 : .5)) * pitch);
    }

  public:
    std::vector<Shelf> shelves;

    explicit Book(bool strict = true) {
        u64 at = 0, start = 0, size = 1;
        int length = 0;
        for (auto &e : plan) {
            while (length < e.length) start += length ? size : 0, size *= A, length++, at = start;
            Section sec{{e.level, e.tier, at, 0}, {}};
            double s10 = radius(2), core = s10 * .7071067811865475 * (1 - 1e-9);
            if (e.tier == CORE) for (int i = 0; i < prior::CORES; i++) square(sec, prior::cities[i], core, core, at);
            if (e.tier == METRO) for (auto &c : prior::cities)
                square(sec, c, 4.25 * s10 * (1 - 1e-9), 2.25 * ROOT3 * s10 * (1 - 1e-9), at);
            if (e.tier == SETTLED) for (auto &b : prior::settled)
                cover(sec, b[0] * RAD, b[1] * RAD, b[2] * RAD, (b[3] - b[2]) * RAD, false, at);
            if (e.tier == LAND) for (auto &b : prior::land)
                cover(sec, b[0] * RAD, b[1] * RAD, b[2] * RAD, (b[3] - b[2]) * RAD, false, at);
            if (e.tier == WORLD) cover(sec, -PI / 2, PI / 2, -PI, 2 * PI, true, at);
            sec.shelf.end = at;
            if (strict && at > start + size) throw std::logic_error("codebook overflow at length " + std::to_string(length));
            shelves.push_back(sec.shelf);
            sections.push_back(std::move(sec));
        }
    }

    std::string encode(double lat, double lon, double error) const {
        int level = error >= metres[2] ? 2 : error >= metres[1] ? 1 : 0;
        if (!(error >= metres[0])) throw std::invalid_argument("finest supported error is 3 metres");
        double y = lat * RAD, x = (std::fabs(lat) == 90 || lon == 180 ? -180 : lon) * RAD, s = radius(level);
        for (auto &sec : sections) if (sec.shelf.level == level) for (auto &g : sec.regions) {
            if (y < g.lo || y > g.hi || x < g.west || x > g.west + g.width) continue;
            const Strip *t = &strips[g.first];
            double step = (1.5 * band[level] - .5) * s;
            t += std::min(g.count - 1, u64(std::max(0., std::floor((y - g.lo) / step))));
            double best = INFINITY, u, v;
            u64 rank = 0;
            double row = std::floor((y - t->lo) / (1.5 * s) - 1. / 3 + .5);
            for (double j = row - 1; j <= row + 1; j++) {
                if (j < 0 || j >= double(t->rows)) continue;
                double pitch = g.ring ? g.width / double(t->cols) : ROOT3 * s / t->cap;
                double col = std::floor((x - g.west) / pitch - (u64(j) % 2 ? 0 : .5) + .5);
                for (double c = col - 1; c <= col + 1; c++) {
                    double wrapped = g.ring ? c - double(t->cols) * std::floor(c / double(t->cols)) : c;
                    if (wrapped < 0 || wrapped >= double(t->cols)) continue;
                    centre(g, *t, s, u64(j), u64(wrapped), u, v);
                    double dx = std::fabs(v - x);
                    if (g.ring) dx = std::min(dx, 2 * PI - dx);
                    double d = (u - y) * (u - y) + dx * t->cap * dx * t->cap;
                    if (d < best) best = d, rank = t->base + u64(j) * t->cols + u64(wrapped);
                }
            }
            // Always true for a covering. Kept as a guard, a miss falls to the next tier.
            if (best <= s * s * (1 + 5e-7)) return spell(rank);
        }
        throw std::logic_error("covering gap");
    }

    void decode(const std::string &code, double &lat, double &lon) const {
        u64 rank = 0, size = 1, start = 0;
        if (code.empty() || code.size() > 7) throw std::invalid_argument("bad code length");
        for (size_t i = 0; i < code.size(); i++) {
            if (i) start += size;
            size *= A;
            int c = (unsigned char)code[i] - FIRST;
            if (c < 0 || c >= A) throw std::invalid_argument("bad code symbol");
            rank = rank * A + c;
        }
        rank += start;
        for (auto &sec : sections) if (rank >= sec.shelf.begin && rank < sec.shelf.end) {
            u64 a = sec.regions.front().first, b = sec.regions.back().first + sec.regions.back().count;
            auto t = std::upper_bound(strips.begin() + a, strips.begin() + b, rank,
                                      [](u64 r, const Strip &x) { return r < x.base; }) - 1;
            u64 id = t - strips.begin(), k = rank - t->base;
            auto g = std::upper_bound(sec.regions.begin(), sec.regions.end(), id,
                                      [](u64 r, const Region &x) { return r < x.first; }) - 1;
            centre(*g, *t, radius(sec.shelf.level), k / t->cols, k % t->cols, lat, lon);
            lat = std::clamp(lat / RAD, -90., 90.);
            lon /= RAD;
            if (lon > 180) lon -= 360;
            lon = std::clamp(lon, -180., 180.);
            return;
        }
        throw std::invalid_argument("unassigned code");
    }

    static std::string spell(u64 rank) {
        u64 size = A;
        int length = 1;
        while (rank >= size) rank -= size, size *= A, length++;
        std::string out(length, ' ');
        for (int i = length; i--; rank /= A) out[i] = char(FIRST + rank % A);
        return out;
    }
    size_t strip_count() const { return strips.size(); }
};

constexpr size_t table_bytes = sizeof prior::cities + sizeof prior::settled + sizeof prior::land;

}  // namespace codec
