#pragma once
#include "places.h"
#include <algorithm>
#include <bit>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

// Static nearby AND-of-prefixes search. Supply earth::spot coordinates and
// earth::chord2 limits. Normalize both sides alike before calling (see README).
// Words are nonempty UTF-8 tokens of at most 255 bytes. Empty prefixes are ignored.
// Results are (squared chord, input row), ascending, including radius ties.
namespace earth::text {
using Point = earth::Spot;
using Words = std::vector<std::string>;
struct Row {
    Point p;
    Words words;
};
struct Query {
    Point p;
    double limit;
    unsigned k;
    Words prefixes;
};
using Hit = std::pair<double, unsigned>;
using Hits = std::vector<Hit>;
namespace detail {
using Range = std::pair<unsigned, unsigned>;

inline double squared(Point a, Point b) {
    double x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return x * x + y * y + z * z;
}
struct Top {
    const Query &q;
    Hits hits;
    double limit;
    explicit Top(const Query &q) : q(q), limit(q.limit) {}
    void add(double d, unsigned id) {
        Hit h{d, id};
        if (d > limit)
            return;
        if (hits.size() == q.k) {
            if (h >= hits.front())
                return;
            std::pop_heap(hits.begin(), hits.end());
            hits.back() = h;
        } else
            hits.push_back(h);
        std::push_heap(hits.begin(), hits.end());
        if (hits.size() == q.k)
            limit = hits.front().first;
    }
};

struct Item {
    Point p;
    unsigned row, begin, end;
};
struct Node {
    Point lo, hi;
    unsigned begin, end, left = 0, right = 0;
    double bound(Point p) const {
        for (int i = 0; i < 3; i++)
            p[i] = std::clamp(p[i], lo[i], hi[i]) - p[i];
        return squared(p, Point{0, 0, 0});
    }
};
struct List {
    Range key;
    unsigned offset, count;
};
constexpr unsigned threshold = 256;
template <class T> std::size_t bytes(const std::vector<T> &a) { return a.capacity() * sizeof(T); }

} // namespace detail

// Owns its data. No references to rows survive construction.
class Index {
    using Item = detail::Item;
    using Node = detail::Node;
    using List = detail::List;
    using Range = detail::Range;
    using Top = detail::Top;
    static constexpr unsigned threshold = detail::threshold;
    static unsigned checked(std::size_t n) {
        if (n > UINT32_MAX)
            throw std::length_error("text index exceeds 32-bit offsets");
        return unsigned(n);
    }
    std::vector<Item> items;
    std::vector<Node> nodes;
    std::vector<unsigned> ids, offsets;
    std::vector<char> dictionary;
    std::vector<List> lists;
    std::vector<unsigned> sparse;
    std::vector<uint64_t> dense;

    std::string_view word(unsigned i) const {
        return {dictionary.data() + offsets[i], offsets[i + 1] - offsets[i]};
    }
    Range lookup(std::string_view prefix) const {
        unsigned a = 0, b = offsets.size() - 1;
        while (a < b) {
            unsigned mid = a + (b - a) / 2;
            if (word(mid) < prefix)
                a = mid + 1;
            else
                b = mid;
        }
        unsigned first = a;
        b = offsets.size() - 1;
        while (a < b) {
            unsigned mid = a + (b - a) / 2;
            if (word(mid).starts_with(prefix))
                a = mid + 1;
            else
                b = mid;
        }
        return {first, a};
    }
    // Split only on 64-row boundaries. Each leaf maps to one bitmap word.
    unsigned build(unsigned a, unsigned b) {
        Node n{items[a].p, items[a].p, a, b};
        for (unsigned j = a; j < b; j++)
            for (int i = 0; i < 3; i++) {
                n.lo[i] = std::min(n.lo[i], items[j].p[i]);
                n.hi[i] = std::max(n.hi[i], items[j].p[i]);
            }
        unsigned index = nodes.size();
        nodes.push_back(n);
        constexpr unsigned leaf = 64;
        if (b - a > leaf) {
            int dim = 0;
            for (int i = 1; i < 3; i++)
                if (n.hi[i] - n.lo[i] > n.hi[dim] - n.lo[dim])
                    dim = i;
            unsigned m = a + ((std::size_t(b) - a + leaf - 1) / leaf / 2) * leaf;
            std::nth_element(items.begin() + a, items.begin() + m, items.begin() + b,
                             [dim](const Item &x, const Item &y) {
                                 return std::tie(x.p[dim], x.row) < std::tie(y.p[dim], y.row);
                             });
            nodes[index].left = build(a, m);
            nodes[index].right = build(m, b);
        }
        return index;
    }
    // One list per distinct nonempty prefix interval. Unary paths share a list.
    void emit(Range r, const std::vector<std::vector<unsigned>> &byWord) {
        std::vector<unsigned> rows;
        for (unsigned j = r.first; j < r.second; j++)
            rows.insert(rows.end(), byWord[j].begin(), byWord[j].end());
        if (r.second - r.first > 1) {
            std::sort(rows.begin(), rows.end());
            rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
        }
        unsigned offset;
        if (rows.size() < threshold) {
            checked(sparse.size() + rows.size());
            offset = sparse.size();
            sparse.insert(sparse.end(), rows.begin(), rows.end());
        } else {
            checked(dense.size() + (items.size() + 63) / 64);
            offset = dense.size();
            dense.resize(offset + (items.size() + 63) / 64);
            for (unsigned i : rows)
                dense[offset + i / 64] |= uint64_t(1) << (i % 64);
        }
        lists.push_back({r, offset, unsigned(rows.size())});
    }
    void branch(unsigned a, unsigned b, std::size_t depth, const std::vector<std::vector<unsigned>> &byWord) {
        while (a < b) {
            auto w = word(a);
            if (w.size() == depth) {
                ++a;
                continue;
            }
            unsigned end = a + 1;
            while (end < b && word(end)[depth] == w[depth])
                ++end;
            // Skip intermediate UTF-8 bytes unless the interval ends here.
            std::size_t common = depth + 1;
            auto last = word(end - 1);
            while (common < w.size() && w[common] == last[common])
                ++common;
            bool complete = false;
            for (std::size_t j = depth + 1; j <= common; j++)
                if (j == w.size() || (uint8_t(w[j]) & 192) != 128)
                    complete = true;
            if (complete)
                emit({a, end}, byWord);
            if (end > a + 1)
                branch(a, end, common, byWord);
            a = end;
        }
    }
    bool matches(const Item &item, const std::vector<Range> &filters) const {
        for (auto [lo, hi] : filters) {
            unsigned i = item.begin;
            while (i < item.end && ids[i] < lo)
                ++i;
            if (i == item.end || ids[i] >= hi)
                return false;
        }
        return true;
    }
    void block(unsigned j, const std::vector<unsigned> &masks, Top &top) const {
        uint64_t bits = dense[masks.front() + j];
        for (std::size_t i = 1; i < masks.size() && bits; i++)
            bits &= dense[masks[i] + j];
        while (bits) {
            auto &item = items[j * 64 + std::countr_zero(bits)];
            top.add(detail::squared(item.p, top.q.p), item.row);
            bits &= bits - 1;
        }
    }
    void visit(unsigned index, const std::vector<unsigned> &masks, Top &top) const {
        auto &n = nodes[index];
        if (n.left) {
            unsigned a = n.left, b = n.right;
            double x = nodes[a].bound(top.q.p), y = nodes[b].bound(top.q.p);
            if (x > y) {
                std::swap(a, b);
                std::swap(x, y);
            }
            if (x <= top.limit)
                visit(a, masks, top);
            if (y <= top.limit)
                visit(b, masks, top);
        } else if (!masks.empty()) {
            block(n.begin / 64, masks, top);
        } else
            for (unsigned i = n.begin; i < n.end; i++) {
                auto &item = items[i];
                top.add(detail::squared(item.p, top.q.p), item.row);
            }
    }

  public:
    explicit Index(const std::vector<Row> &rows) {
        checked(rows.size());
        std::vector<std::string_view> words;
        for (auto &r : rows) {
            if (!earth::onSphere(r.p))
                throw std::invalid_argument("invalid row coordinate");
            checked(words.size() + r.words.size());
            for (auto &w : r.words) {
                if (w.empty() || w.size() > 255)
                    throw std::invalid_argument("invalid token length");
                words.push_back(w);
            }
        }
        std::sort(words.begin(), words.end());
        words.erase(std::unique(words.begin(), words.end()), words.end());
        for (auto w : words) {
            offsets.push_back(dictionary.size());
            checked(dictionary.size() + w.size());
            dictionary.insert(dictionary.end(), w.begin(), w.end());
        }
        offsets.push_back(dictionary.size());
        items.reserve(rows.size());
        for (unsigned i = 0; i < rows.size(); i++) {
            unsigned start = ids.size();
            for (auto &w : rows[i].words)
                ids.push_back(std::lower_bound(words.begin(), words.end(), w) - words.begin());
            std::sort(ids.begin() + start, ids.end());
            ids.erase(std::unique(ids.begin() + start, ids.end()), ids.end());
            items.push_back({rows[i].p, i, start, unsigned(ids.size())});
        }
        if (!items.empty())
            build(0, items.size());
        {
            std::vector<std::vector<unsigned>> byWord(words.size());
            for (unsigned i = 0; i < items.size(); i++)
                for (unsigned j = items[i].begin; j < items[i].end; j++)
                    byWord[ids[j]].push_back(i);
            branch(0, words.size(), 0, byWord);
            std::sort(lists.begin(), lists.end(), [](auto &a, auto &b) { return a.key < b.key; });
        }
        ids.shrink_to_fit();
        dictionary.shrink_to_fit();
        offsets.shrink_to_fit();
        lists.shrink_to_fit();
        sparse.shrink_to_fit();
        dense.shrink_to_fit();
        nodes.shrink_to_fit();
    }
    std::size_t memory() const {
        return sizeof(*this) + detail::bytes(items) + detail::bytes(nodes) + detail::bytes(ids) +
               detail::bytes(offsets) + detail::bytes(dictionary) + detail::bytes(lists) +
               detail::bytes(sparse) + detail::bytes(dense);
    }
    Hits search(const Query &q) const {
        if (!earth::onSphere(q.p) || std::isnan(q.limit))
            throw std::invalid_argument("invalid origin or limit");
        if (!q.k || items.empty())
            return {};
        Top top(q);
        std::vector<Range> filters;
        std::vector<unsigned> masks;
        const List *shortest = nullptr;
        for (auto &prefix : q.prefixes) {
            if (prefix.empty())
                continue;
            Range r = lookup(prefix);
            if (r.first == r.second)
                return {};
            filters.push_back(r);
            auto it =
                std::lower_bound(lists.begin(), lists.end(), r, [](auto &l, Range k) { return l.key < k; });
            if (it == lists.end() || it->key != r)
                throw std::invalid_argument("invalid UTF-8 prefix");
            if (!shortest || it->count < shortest->count)
                shortest = &*it;
            if (it->count >= threshold)
                masks.push_back(it->offset);
        }
        if (shortest && shortest->count < threshold) {
            for (unsigned j = 0; j < shortest->count; j++) {
                auto &item = items[sparse[shortest->offset + j]];
                double d = detail::squared(item.p, q.p);
                if (d <= top.limit && (filters.size() == 1 || matches(item, filters)))
                    top.add(d, item.row);
            }
        } else if (nodes.front().bound(q.p) <= top.limit) {
            visit(0, masks, top);
        }
        std::sort_heap(top.hits.begin(), top.hits.end());
        return top.hits;
    }
};
} // namespace earth::text
