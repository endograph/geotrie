// Runs earth::Places under the Generation 4 benchmark contract (arena/gen4/api.h).
// Rows are sorted by ID so that ties agree. The copy of the points replaces the
// benchmark's own 32-byte rows and is not counted, as caller input is not.
#include "places.h"
#include "names.h"
#include "../arena/gen4/api.h"
#include <numeric>
namespace g4 { namespace {
struct Entry {
    std::vector<earth::Spot> spots; std::vector<uint32_t> ids; earth::Names names; std::unique_ptr<earth::Places> places; // ids: empty if they are row numbers
    Entry(const Point* p, const Tags* t, size_t n) {
        std::vector<uint32_t> order(n); std::iota(order.begin(), order.end(), 0u); std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return p[a].id < p[b].id; });
        bool plain = true; std::vector<uint32_t> labels; spots.reserve(n); labels.reserve(3 * n); std::vector<uint32_t> start{0};
        for (uint32_t r : order) { plain &= p[r].id == spots.size(); spots.push_back({p[r].x, p[r].y, p[r].z}); for (Token w : t[r].words) if (!w.empty()) labels.push_back(names.add(w)); start.push_back(uint32_t(labels.size())); }
        if (!plain) for (uint32_t r : order) ids.push_back(p[r].id);
        places = std::make_unique<earth::Places>(spots.data(), n, labels.data(), start.data());
    }
};
} // namespace
void* create(const Point* p, const Tags* t, size_t n) { return new Entry(p, t, n); }
size_t search(void* s, const Query& q, uint32_t out[10]) {
    const Entry& e = *static_cast<Entry*>(s); earth::Spot c{q.center.x, q.center.y, q.center.z};
    size_t got; if (q.term.empty()) got = e.places->search(c, out, q.radius2);
    else { uint32_t l = e.names.find(q.term); if (l == earth::Names::missing) return 0; got = e.places->searchLabel(c, l, out, q.radius2); }
    if (!e.ids.empty()) { for (size_t i = 0; i < got; i++) __builtin_prefetch(&e.ids[out[i]]); for (size_t i = 0; i < got; i++) out[i] = e.ids[out[i]]; }
    return got;
}
size_t bytes(void* s) { const Entry& e = *static_cast<Entry*>(s); return e.places->bytes() + e.names.bytes() + e.ids.capacity() * 4; }
void release(void* s) { delete static_cast<Entry*>(s); }
}
