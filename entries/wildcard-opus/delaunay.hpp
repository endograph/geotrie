// Spherical Delaunay graph through stereographic projection from the north pole.
// Circles go to circles, so planar Delaunay plus one vertex at infinity is the
// spherical Delaunay triangulation of the sites plus the north pole.
#pragma once
#include "predicates.hpp"
#include <algorithm>
#include <array>
#include <numeric>
#include <vector>

using u32 = uint32_t;
using u64 = uint64_t;
using exact::P;

class Delaunay {
    const std::vector<P> &p;
    const u32 G;  // the north pole, "infinity"
    std::vector<std::array<u32, 3>> v, n;
    std::vector<u32> mark, start, cavity;
    struct Rim { u32 a, b, out; };
    std::vector<Rim> rim;
    u32 epoch = 0, last = 0;

    static int slot(const std::array<u32, 3> &t, u32 x) { return t[0] == x ? 0 : t[1] == x ? 1 : 2; }

    bool conflict(u32 t, P q) const {
        auto &a = v[t];
        int g = a[0] == G ? 0 : a[1] == G ? 1 : a[2] == G ? 2 : -1;
        if (g < 0) return exact::incircle(p[a[0]], p[a[1]], p[a[2]], q) > 0;
        P x = p[a[(g + 1) % 3]], y = p[a[(g + 2) % 3]];
        double o = exact::orient(x, y, q);
        if (o != 0) return o > 0;
        return x.x != y.x ? (x.x < q.x) != (y.x < q.x) && q.x != x.x && q.x != y.x
                          : (x.y < q.y) != (y.y < q.y) && q.y != x.y && q.y != y.y;
    }
    // Visibility walk. It cannot cycle on a Delaunay triangulation.
    u32 locate(P q) const {
        u32 t = last;
        for (int i = 0; i < 3; i++) if (v[t][i] == G) { t = n[t][i]; break; }
        for (;;) {
            auto &a = v[t];
            int i = 0;
            for (; i < 3; i++) if (exact::orient(p[a[(i + 1) % 3]], p[a[(i + 2) % 3]], q) < 0) break;
            if (i == 3) return t;
            t = n[t][i];
            if (v[t][0] == G || v[t][1] == G || v[t][2] == G) return t;
        }
    }
    void insert(u32 id) {
        P q = p[id];
        cavity.assign(1, locate(q));
        rim.clear();
        epoch++;
        mark[cavity[0]] = epoch;
        for (size_t c = 0; c < cavity.size(); c++) {
            u32 t = cavity[c];
            for (int i = 0; i < 3; i++) {
                u32 o = n[t][i];
                if (mark[o] == epoch) continue;
                if (conflict(o, q)) mark[o] = epoch, cavity.push_back(o);
                else rim.push_back({v[t][(i + 1) % 3], v[t][(i + 2) % 3], o});
            }
        }
        // Neighbour slots of outer triangles are found before cavity slots get reused.
        for (auto &r : rim) {
            u32 s = 0;
            while (v[r.out][s] == r.a || v[r.out][s] == r.b) s++;
            r.out = r.out * 3 + s;  // triangle count stays below 2^32 / 3
        }
        while (cavity.size() < rim.size()) {
            cavity.push_back(v.size());
            v.push_back({});
            n.push_back({});
            mark.push_back(0);
        }
        for (size_t i = 0; i < rim.size(); i++) {
            auto [a, b, out] = rim[i];
            u32 t = cavity[i];
            v[t] = {a, b, id};
            n[t][2] = out / 3;
            n[out / 3][out % 3] = t;
            start[a] = t;
        }
        for (size_t i = 0; i < rim.size(); i++) {
            u32 t = cavity[i], next = start[rim[i].b];
            n[t][0] = next;
            n[next][1] = t;
        }
        last = cavity[0];
    }

  public:
    std::vector<u32> offset, to;  // CSR over sites, then the pole at index G

    // Sites must be distinct and in a spatially coherent order.
    explicit Delaunay(const std::vector<P> &sites) : p(sites), G(sites.size()) {
        std::vector<u32> order, level(G);
        // Biased randomized rounds: expected O(n log n) even on hostile input.
        for (u32 i = 0; i < G; i++) {
            u64 x = (i + 1) * 0x9E3779B97F4A7C15ull;
            x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
            x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
            level[i] = std::min(__builtin_ctzll((x ^ (x >> 31)) | (1ull << 40)), 40);
        }
        order.reserve(G);
        u32 top = G ? *std::max_element(level.begin(), level.end()) : 0;
        std::vector<std::vector<u32>> rounds(top + 1);
        for (u32 i = 0; i < G; i++) rounds[level[i]].push_back(i);
        for (u32 l = top + 1; l--;) {
            order.insert(order.end(), rounds[l].begin(), rounds[l].end());
            std::vector<u32>().swap(rounds[l]);
        }
        std::vector<u32>().swap(level);

        u32 c = 2;
        double o = 0;
        for (; c < G; c++) if ((o = exact::orient(p[order[0]], p[order[1]], p[order[c]])) != 0) break;
        if (c >= G) { line(); return; }
        u32 x = order[0], y = order[1], z = order[c];
        if (o < 0) std::swap(x, y);
        v.reserve(size_t(G) * 2 + 8);
        n.reserve(size_t(G) * 2 + 8);
        mark.reserve(size_t(G) * 2 + 8);
        start.resize(size_t(G) + 1);
        v = {{x, y, z}, {y, x, G}, {z, y, G}, {x, z, G}};
        n = {{2, 3, 1}, {3, 2, 0}, {1, 3, 0}, {2, 1, 0}};
        mark.assign(4, 0);
        for (u32 i = 2; i < G; i++) if (i != c) insert(order[i]);
        extract();
    }

  private:
    // Everything on one circle through the pole: the graph is that polygon.
    void line() {
        std::vector<u32> s(G);
        std::iota(s.begin(), s.end(), 0);
        std::sort(s.begin(), s.end(), [&](u32 a, u32 b) { return p[a].x != p[b].x ? p[a].x < p[b].x : p[a].y < p[b].y; });
        std::vector<std::vector<u32>> adj(size_t(G) + 1);
        auto link = [&](u32 a, u32 b) { adj[a].push_back(b); adj[b].push_back(a); };
        for (u32 i = 1; i < G; i++) link(s[i - 1], s[i]);
        if (G) link(s[0], G);
        if (G > 1) link(s[G - 1], G);
        offset.push_back(0);
        for (auto &a : adj) {
            to.insert(to.end(), a.begin(), a.end());
            offset.push_back(to.size());
        }
    }
    void extract() {
        std::vector<u32> seed(size_t(G) + 1);
        for (u32 t = 0; t < v.size(); t++) for (u32 x : v[t]) seed[x] = t;
        offset.reserve(size_t(G) + 2);
        to.reserve(v.size() * 3);
        offset.push_back(0);
        for (u32 x = 0; x <= G; x++) {
            u32 t = seed[x];
            do {
                int i = slot(v[t], x);
                to.push_back(v[t][(i + 1) % 3]);
                t = n[t][(i + 2) % 3];
            } while (t != seed[x]);
            offset.push_back(to.size());
        }
    }
};
