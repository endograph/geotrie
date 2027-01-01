// One immutable index for nearest ten, radius and exact-token queries. See README.md.
#include "engine.h"
namespace g4 {
void* create(const Point* p, const Tags* t, size_t n) {
    auto* e = new near4::Engine(p, t, n); if (getenv("G4_STATS")) e->report(stderr); return e;
}
size_t search(void* s, const Query& q, uint32_t out[10]) { return static_cast<const near4::Engine*>(s)->search(q, out); }
size_t bytes(void* s) { return static_cast<const near4::Engine*>(s)->bytes(); }
void release(void* s) { delete static_cast<near4::Engine*>(s); }
}
