#pragma once
#include <cstddef>
#include <cstdint>
struct Point { double x,y,z; uint32_t id; };
inline double dist2(const Point& a, const Point& b) {
    double x=a.x-b.x, y=a.y-b.y, z=a.z-b.z;
    return (x*x+y*y)+z*z;
}
// Input lives until destroy. q.id is unused. Always n >= 10.
extern "C" void* build(const Point* points, size_t n);
extern "C" void nearest(void* index, const Point& q, uint32_t out[10]);
extern "C" void destroy(void* index);
