#pragma once
#include <cstddef>
#include <cstdint>
namespace curve {
struct XY { uint32_t x, y; };
struct Window { XY center; uint32_t radius; }; // Euclidean disk, clipped at domain edges
struct Box { XY lo, hi; }; // inclusive
struct Model;
// Caller retains arrays until compile returns. Never retain pointers into them.
Model* compile(const XY* points, size_t n, const Window* training, size_t count);
uint64_t encode(const Model*, XY);
XY decode(const Model*, uint64_t);
// Tight bounding rectangle of all positions with this key prefix.
// Ignore unused low bits. At depth 0 return the full domain.
Box bounds(const Model*, uint64_t key, unsigned depth);
size_t bytes(const Model*); // total retained memory including capacities
void release(Model*);
}
