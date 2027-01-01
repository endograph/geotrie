#include "api.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using namespace std;
using namespace g4;

static vector<uint32_t> oracle(const vector<Point>& pts, const vector<Tags>& tags, const Query& q) {
    if (q.radius2 < 0.0 || std::isnan(q.radius2)) return {};
    vector<pair<double, uint32_t>> hits;
    for (size_t i = 0; i < pts.size(); ++i) {
        if (!q.term.empty()) {
            const auto& w = tags[i].words;
            if (w[0] != q.term && w[1] != q.term && w[2] != q.term) continue;
        }
        double d = dist2(q.center, pts[i]);
        if (d <= q.radius2) hits.emplace_back(d, pts[i].id);
    }
    size_t k = min<size_t>(10, hits.size());
    partial_sort(hits.begin(), hits.begin() + k, hits.end());
    vector<uint32_t> out;
    out.reserve(k);
    for (size_t i = 0; i < k; ++i) out.push_back(hits[i].second);
    return out;
}

static void check_query(void* idx, const vector<Point>& pts, const vector<Tags>& tags,
                        const Query& q, const string& label, size_t& total_checked) {
    uint32_t out[10];
    size_t got = g4::search(idx, q, out);
    auto exp = oracle(pts, tags, q);
    if (got > 10 || got != exp.size() || !equal(out, out + got, exp.begin())) {
        cerr << "MISMATCH [" << label << "] term=\"" << q.term << "\" r2=" << q.radius2
             << " q=(" << q.center.x << "," << q.center.y << "," << q.center.z << ")\n";
        cerr << "  got (" << got << "):";
        for (size_t i = 0; i < got; ++i) cerr << " " << out[i];
        cerr << "\n  exp (" << exp.size() << "):";
        for (auto id : exp) cerr << " " << id;
        cerr << "\n";
        throw runtime_error("Exactness failure in " + label);
    }
    ++total_checked;
}

static Point norm_pt(double x, double y, double z, uint32_t id) {
    double inv = 1.0 / sqrt((x * x + y * y) + z * z);
    return {x * inv, y * inv, z * inv, id};
}

int main() {
    size_t total_checked = 0;
    mt19937_64 rng(20261231);

    // 1. Small sizes, duplicates, equidistant ties, arbitrary IDs, duplicate tokens, boundary radii
    for (size_t n : {size_t(10), size_t(11), size_t(63), size_t(64), size_t(65), size_t(257)}) {
        vector<Point> pts;
        vector<Tags> tags;
        vector<string> pool = {"all", "dup", "rare1", "rare9", "rare10", "rare11", "half", "t", "to", "tok"};
        for (size_t i = 0; i < n; ++i) {
            uint32_t id = (i == 0) ? 0u
                        : (i == 1) ? 1u
                        : (i == 2) ? 0x7FFFFFFFu
                        : (i == 3) ? 0x80000000u
                        : (i == 4) ? 0xFFFFFFFFu
                        : uint32_t(0xFFFFFF00u - i * 37u);
            Point p;
            if (i < 15 && i < n) {
                // Exact duplicates at (1, 0, 0)
                p = {1.0, 0.0, 0.0, id};
            } else if (i < 45 && i < n) {
                // Equidistant ring around (0, 0, 1)
                double ang = (2.0 * M_PI * double(i - 15)) / 30.0;
                double r = 0.01;
                p = norm_pt(r * cos(ang), r * sin(ang), 1.0, id);
            } else {
                // Near cube-face seams & equator
                double a = (double(i) * 0.13) - 1.5;
                double b = double(i) * 0.37;
                p = norm_pt(cos(a) * cos(b), cos(a) * sin(b), sin(a), id);
            }
            pts.push_back(p);
            Token t0 = pool[0]; // matches 100% -> ROUTE_MAIN
            Token t1 = (i < 1) ? Token(pool[2])
                     : (i < 10) ? Token(pool[3])
                     : (i < 20) ? Token(pool[4])
                     : (i < 31) ? Token(pool[5])
                     : (i % 2 == 0) ? Token(pool[6]) : Token(pool[1]);
            Token t2 = (i % 3 == 0) ? t1 : Token(pool[9]); // duplicate token on same point!
            tags.push_back({{t0, t1, t2}});
        }

        void* idx = g4::create(pts.data(), tags.data(), pts.size());
        if (g4::bytes(idx) == 0) throw runtime_error("bytes() returned 0");

        vector<Point> queries = {
            {1, 0, 0, 12345}, {-1, 0, 0, 0}, {0, 1, 0, 0}, {0, -1, 0, 0},
            {0, 0, 1, 0}, {0, 0, -1, 0},
            norm_pt(1, 1, 0, 0), norm_pt(1, 1, 1, 0), norm_pt(-1, 1, -1, 0),
            norm_pt(1, 0, 0.05, 0), norm_pt(1, 0, -0.05, 0), norm_pt(1, 0, 0.04, 0),
            norm_pt(1, 0, -0.04, 0), norm_pt(0.6, 0.8, 0.0, 0),
            {0.5, 0.5, 0.5, 0}, // non-unit query center (tests BVH4 fallback!)
            {2.0, 0.0, 0.0, 0}  // outside unit sphere
        };
        vector<string> qterms = {"", "all", "dup", "rare1", "rare9", "rare10", "rare11",
                                 "half", "t", "to", "tok", "tok2", "missing"};
        for (const auto& c : queries) {
            // Exact boundary radii: negative, -0.0, 0.0, exact point distances, inf, NaN
            vector<double> radii = {-1.0, -0.0, 0.0, 1e-30, 1e-12, 1e-4, 2.0, 4.0, 1e6,
                                    numeric_limits<double>::infinity(),
                                    numeric_limits<double>::quiet_NaN()};
            if (n > 20) {
                radii.push_back(dist2(c, pts[0]));
                radii.push_back(dist2(c, pts[15]));
                radii.push_back(dist2(c, pts[n - 1]));
            }
            for (const auto& term : qterms) {
                for (double r2 : radii) {
                    check_query(idx, pts, tags, Query{c, r2, term}, "edge_n" + to_string(n), total_checked);
                }
            }
        }
        g4::release(idx);
    }

    // 2. Seam, pole, cluster, road, off-road, and locally-clustered term stress test (n = 4096)
    for (int mode = 0; mode < 3; ++mode) {
        size_t n = 4096;
        vector<Point> pts;
        vector<Tags> tags;
        vector<string> dict(300);
        for (size_t i = 0; i < dict.size(); ++i) dict[i] = "tok" + to_string(i);

        auto u = [&]() { return generate_canonical<double, 53>(rng); };
        normal_distribution<double> gauss;
        for (size_t i = 0; i < n; ++i) {
            double a = asin(2 * u() - 1), b = 2 * M_PI * u();
            if (mode == 1 && u() < 0.9) {
                int city = int(u() * 12);
                a = 0.9 * sin(4.7 * city) + 0.001 * gauss(rng);
                b = M_PI + city * 2.4 + 0.001 * gauss(rng);
            } else if (mode == 2) {
                a = (int(u() * 10) - 5) * 0.03 + 0.000003 * gauss(rng);
                b = 3.1 + 0.4 * u();
            }
            Point p = {cos(a) * cos(b), cos(a) * sin(b), sin(a), uint32_t(i * 2654435761u)};
            pts.push_back(p);
            int zone = clamp(int((atan2(p.y, p.x) + M_PI) * 32 / (2 * M_PI)), 0, 31);
            Token t0 = (i % 4 == 0) ? Token("cafe") : Token("shop");
            Token t1 = dict[zone];
            Token t2 = (i < 65) ? Token("border65") : (i < 129) ? Token("border64") : Token(dict[32 + (i % 268)]);
            tags.push_back({{t0, t1, t2}});
        }

        void* idx = g4::create(pts.data(), tags.data(), n);
        for (int qi = 0; qi < 500; ++qi) {
            double a = asin(2 * u() - 1), b = 2 * M_PI * u();
            if (mode == 1 && qi % 2 == 0) {
                int city = int(u() * 12);
                a = 0.9 * sin(4.7 * city) + 0.001 * gauss(rng);
                b = M_PI + city * 2.4 + 0.001 * gauss(rng);
            } else if (mode == 2) {
                a = (int(u() * 10) - 5) * 0.03 + (qi % 3 == 0 ? 0.00025 : 0.000003 * gauss(rng));
                b = 3.1 + 0.4 * u();
            }
            Point c = {cos(a) * cos(b), cos(a) * sin(b), sin(a), uint32_t(qi)};
            double r = pow(10.0, -6.0 + (rng() % 601) * 0.01);
            double r2 = (qi % 4 == 0) ? numeric_limits<double>::infinity() : (r * r);
            int tk = qi % 7;
            string term = (tk == 0) ? ""
                        : (tk == 1) ? "cafe"
                        : (tk == 2) ? dict[clamp(int((atan2(c.y, c.x) + M_PI) * 32 / (2 * M_PI)), 0, 31)]
                        : (tk == 3) ? "border64"
                        : (tk == 4) ? "border65"
                        : (tk == 5) ? dict[32 + (rng() % 268)]
                        : "absent_term";
            check_query(idx, pts, tags, Query{c, r2, term}, "shape_" + to_string(mode), total_checked);
        }
        g4::release(idx);
    }

    cout << "ALL " << total_checked << " ADVERSARIAL & EDGE EXACTNESS QUERIES PASSED!\n";
    return 0;
}
