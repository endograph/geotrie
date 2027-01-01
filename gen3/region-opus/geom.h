#pragma once
// Exact predicates on integers. Coordinates here are stored with an offset of
// 2^20, so the domain [-1000000, 1000000] sits inside [0, 2^21). The builder
// doubles them to reach half-integer cell walls. Every product stays below 2^47.
#include <algorithm>
#include <cstdint>
#include <cstddef>
namespace geo {
using i32 = int32_t; using i64 = int64_t; using u16 = uint16_t; using u32 = uint32_t; using u64 = uint64_t; using u8 = uint8_t;
constexpr i32 Bias = 1 << 20, Reach = 1000000, Bits = 21;
enum Kind : u32 { Solid = 0, Path = 1, Ring = 2, Track = 3, Child = 4 };

// Does the line through a and b meet the closed rectangle? Interval of the
// cross product over the rectangle's corners. Zero counts as contact.
inline bool straddles(i64 ax, i64 ay, i64 bx, i64 by, i64 lox, i64 loy, i64 hix, i64 hiy) {
    i64 dx = bx - ax, dy = by - ay;
    i64 lo = dx * ((dx >= 0 ? loy : hiy) - ay) - dy * ((dy >= 0 ? hix : lox) - ax);
    i64 hi = dx * ((dx >= 0 ? hiy : loy) - ay) - dy * ((dy >= 0 ? lox : hix) - ax);
    return lo <= 0 && hi >= 0;
}
inline bool apart(i64 a, i64 b, i64 lo, i64 hi) { return (a < lo && b < lo) || (a > hi && b > hi); }
// Closed segment against closed box, by separating axes: box normals, then
// box edges crossed with the segment, which are the coordinate projections.
template <class T> bool touch2(const T* a, const T* b, const T* lo, const T* hi) {
    return !apart(a[0], b[0], lo[0], hi[0]) && !apart(a[1], b[1], lo[1], hi[1]) &&
           straddles(a[0], a[1], b[0], b[1], lo[0], lo[1], hi[0], hi[1]);
}
template <class T> bool touch3(const T* a, const T* b, const T* lo, const T* hi) {
    return touch2(a, b, lo, hi) && !apart(a[2], b[2], lo[2], hi[2]) &&
           straddles(a[0], a[2], b[0], b[2], lo[0], lo[2], hi[0], hi[2]) &&
           straddles(a[1], a[2], b[1], b[2], lo[1], lo[2], hi[1], hi[2]);
}

// Parity bookkeeping. Every probe (X, Y) means (X, Y + epsilon), which
// keeps probes off vertices. Arguments are doubled coordinates.
// Does this edge cross the ray going right from the probe?
inline bool rightOf(i64 ax, i64 ay, i64 bx, i64 by, i64 X, i64 Y) {
    if ((ay <= Y) == (by <= Y)) return false;
    if (ay > by) { std::swap(ax, bx); std::swap(ay, by); }
    i64 s = (bx - ax) * (Y - ay) - (by - ay) * (X - ax);
    return s > 0 || (s == 0 && bx > ax);
}
// Does it cross the vertical line at X at or below Y? X is odd, vertices are even.
inline bool below(i64 ax, i64 ay, i64 bx, i64 by, i64 X, i64 Y) {
    if ((ax < X) == (bx < X)) return false;
    if (ax > bx) { std::swap(ax, bx); std::swap(ay, by); }
    return (bx - ax) * (Y - ay) - (by - ay) * (X - ax) >= 0;
}
// Parity change walking (X,Y) -> (X,Y2) -> (X2,Y2).
inline bool flips(i64 ax, i64 ay, i64 bx, i64 by, i64 X, i64 Y, i64 X2, i64 Y2) {
    return below(ax, ay, bx, by, X, Y) ^ below(ax, ay, bx, by, X, Y2) ^
           rightOf(ax, ay, bx, by, X, Y2) ^ rightOf(ax, ay, bx, by, X2, Y2);
}
} // namespace geo
