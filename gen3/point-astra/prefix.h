#pragma once
#include <cstdint>
#include <utility>

// A prefix addresses a closed range in the sorted point or region posting file.
// Split a face at alternate midpoints of its minor components.
struct Prefix {
    uint32_t face;
    int depth;
    uint64_t key;
    Prefix child(unsigned side) const {
        return {face, depth + 1, key | uint64_t(side) << (63 - depth)};
    }
    std::pair<uint64_t,uint64_t> range() const {
        return {key, key | (depth == 64 ? uint64_t{0} : UINT64_MAX >> depth)};
    }
    template<class Visit>
    void ancestors(Visit visit) const {
        for (int d = 0; d <= depth; ++d)
            visit(Prefix{face,d,d ? key & (UINT64_MAX << (64-d)) : 0});
    }
};
