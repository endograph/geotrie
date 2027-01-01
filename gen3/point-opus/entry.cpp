// Shared-row answer atlas. See README.md.
#include "api.h"
#include <arm_neon.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>
#include "rows.h"
#include "build.h"
extern "C" void* build(const Point* p, size_t n) { return rows::make(p, n); }
extern "C" void nearest(void* s, const Point& q, uint32_t out[10]) { static_cast<const rows::Index*>(s)->query(q, out); }
extern "C" void destroy(void* s) { delete static_cast<rows::Index*>(s); }
