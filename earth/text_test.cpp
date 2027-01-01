#include "text.h"
#include <iostream>
#include <random>
using namespace earth::text;
using namespace std;

// Direct string comparisons, no dictionary, tree, heap or early termination by rank.
Hits oracle(const vector<Row> &rows, const Query &q) {
    Hits out;
    for (unsigned i = 0; i < rows.size(); i++) {
        double d = 0;
        for (int j = 0; j < 3; j++) {
            double delta = rows[i].p[j] - q.p[j];
            d += delta * delta;
        }
        if (d > q.limit)
            continue;
        bool ok = true;
        for (auto &p : q.prefixes)
            if (!p.empty()) {
                bool found = false;
                for (auto &w : rows[i].words)
                    if (w.starts_with(p)) {
                        found = true;
                        break;
                    }
                if (!found) {
                    ok = false;
                    break;
                }
            }
        if (ok)
            out.emplace_back(d, i);
    }
    sort(out.begin(), out.end());
    if (out.size() > q.k)
        out.resize(q.k);
    return out;
}

void checks() {
    mt19937 gen(831);
    Words words = {"coffee",   "c",        "co",   "café", "cafeteria", "shop",
                   "ショップ", "ショコラ", "東京", "東",   "bar",       "car"};
    vector<Row> rows;
    for (unsigned size : {0, 1, 63, 64, 65, 255, 256, 257, 2000, 4097}) {
        while (rows.size() < size) {
            Row r{earth::spot(int(gen() % 181) - 90, int(gen() % 361) - 180), {"coffee"}};
            if (gen() % 3 == 0)
                r.p = earth::spot(90, 0);
            if (gen() % 9 == 0)
                r.p = earth::spot(0, 180);
            for (int j = 0; j < 3; j++)
                r.words.push_back(words[gen() % words.size()]);
            rows.push_back(r);
        }
        Index index(rows);
        for (int i = 0; i < 600; i++) {
            Query q{earth::spot(int(gen() % 181) - 90, int(gen() % 361) - 180), 4.1, gen() % 45, {}};
            if (i % 5 == 0)
                q.p = earth::spot(90, 120);
            if (i % 5 == 1)
                q.p = earth::spot(0, -180);
            if (i % 3 == 0)
                q.limit = 0;
            if (i % 3 == 1 && size)
                q.limit = detail::squared(rows[gen() % size].p, q.p);
            if (i % 7 == 0)
                q.limit = nextafter(q.limit, -1.);
            if (i % 11 == 0)
                q.k = size + 1;
            Words prefixes = {"co", "coffee", "caf", "ショ", "東", "x", "bar", "b", "c", "", "cof", "café"};
            for (int j = 0; j < i % 4; j++)
                q.prefixes.push_back(prefixes[gen() % prefixes.size()]);
            auto expected = oracle(rows, q);
            if (index.search(q) != expected)
                throw logic_error("edge test");
        }
    }
}

int main() {
    checks();
    Point p = earth::spot(0, 0);
    Index index({{p, {}}, {p, {"co", "coffee", "coffee"}}, {p, {"coffees", "shop"}}});
    for (auto terms : vector<Words>{{}, {"co", "cof"}, {"coffee", "sh"}, {"c", "c"}}) {
        Query q{p, 0, 10, terms};
        if (index.search(q) !=
            oracle({{p, {}}, {p, {"co", "coffee", "coffee"}}, {p, {"coffees", "shop"}}}, q))
            throw logic_error("prefix overlap");
    }
    cout << "TEXT TESTS PASSED\n";
}
