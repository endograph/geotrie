#pragma once
#include "../gen2/api.h"
#include <string_view>
namespace g4 {
using Token = std::string_view;
struct Tags { Token words[3]; };
struct Query {
    Point center;
    double radius2; // inclusive squared chord, +infinity for unlimited
    Token term;     // empty matches everything, otherwise one exact token
};
// Inputs remain alive and immutable through release. Query strings are transient.
void* create(const Point*, const Tags*, size_t n);
size_t search(void*, const Query&, uint32_t out[10]);
size_t bytes(void*); // retained extra index bytes, exclude caller inputs
void release(void*);
}
