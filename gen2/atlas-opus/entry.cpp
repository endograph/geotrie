// Atlas Opus: an exact order-10 answer atlas of the sphere. See README.md.
#include "api.h"
#include <arm_neon.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "atlas.h"

extern "C" void* build(const Point* p, size_t n) { return atlas::make(p, n); }
extern "C" void nearest(void* index, const Point& q, uint32_t out[10]) {
    static_cast<const atlas::Index*>(index)->query(q, out);
}
extern "C" void destroy(void* index) { delete static_cast<atlas::Index*>(index); }
