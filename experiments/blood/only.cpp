#include "only.h"
struct Meta { double center[3], scale; uint32_t node, leaf, leaves, pad; };
union Bare { core::Tree<3> t; Bare() {} ~Bare() {} };
extern "C" __attribute__((visibility("default"), used)) uint32_t geo_cpp3(const void* nodes, size_t, const void* leaves, size_t, const double* points, size_t, const Meta* m, const double* q, size_t, double r2, uint32_t* out, size_t) {
    Bare b; memcpy(&b.t.nodes, &nodes, sizeof nodes); memcpy(&b.t.leaves, &leaves, sizeof leaves); // libc++ vectors start with their data pointer
    b.t.points = reinterpret_cast<const core::Point<3>*>(points); memcpy(&b.t.center, m->center, 24); b.t.scale = m->scale; b.t.all = {m->node, m->leaf, m->leaves};
    return uint32_t(b.t.search(*reinterpret_cast<const core::Point<3>*>(q), out, r2));
}
