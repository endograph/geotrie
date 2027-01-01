// Point-Neon: compact 20-bit SIMD candidate atlas for exact nearest-10 on the unit sphere.
#include "api.h"
#include "index.h"

extern "C" void* build(const Point* p, size_t n) {
    return pneon::make(p, n);
}

extern "C" [[clang::no_stack_protector]] void nearest(void* index, const Point& q, uint32_t out[10]) {
    static_cast<const pneon::Index*>(index)->query(q, out);
}

extern "C" void destroy(void* index) {
    delete static_cast<pneon::Index*>(index);
}
