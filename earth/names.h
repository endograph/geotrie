#pragma once
// Label names to numbers, exactly: a hash finds a candidate and the stored text
// confirms it. Numbers are given in order of first use.
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
namespace earth {
class Names {
    struct Slot { uint32_t hash, label = missing; }; // the other half of the hash picks the slot
    std::vector<Slot> slots = std::vector<Slot>(16); std::vector<uint32_t> ends{0}; std::string text;
    static uint64_t mix(uint64_t a, uint64_t b) { unsigned __int128 m = (unsigned __int128)a * b; return uint64_t(m) ^ uint64_t(m >> 64); }
    static uint64_t hash(std::string_view s) { // reads only inside s
        const char* p = s.data(); size_t n = s.size(); uint64_t h = n * 0x9E3779B97F4A7C15ull, a = 0, b = 0;
        for (; n > 16; p += 8, n -= 8) { memcpy(&a, p, 8); h = mix(h ^ a, 0xD6E8FEB86659FD93ull); } a = 0;
        if (n >= 8) { memcpy(&a, p, 8); memcpy(&b, p + n - 8, 8); }
        else if (n >= 4) { uint32_t x, y; memcpy(&x, p, 4); memcpy(&y, p + n - 4, 4); a = x | uint64_t(y) << 32; }
        else if (n) a = uint8_t(p[0]) | uint32_t(uint8_t(p[n / 2])) << 8 | uint32_t(uint8_t(p[n - 1])) << 16;
        h = mix(h ^ a ^ 0xA0761D6478BD642Full, b ^ 0xE7037ED1A0B428DBull) * 0x9E3779B97F4A7C15ull;
#ifdef WEAK_HASH // tests: make most names collide
        h &= 3;
#endif
        return h;
    }
    size_t slot(uint64_t h, std::string_view s) const { // where s is, or would go
        for (size_t i = (h >> 32) & (slots.size() - 1);; i = (i + 1) & (slots.size() - 1)) { auto& x = slots[i]; if (x.label == missing || (x.hash == uint32_t(h) && name(x.label) == s)) return i; }
    }
public:
    static constexpr uint32_t missing = ~0u;
    size_t size() const { return ends.size() - 1; }
    std::string_view name(uint32_t label) const { return {text.data() + ends[label], ends[label + 1] - ends[label]}; }
    uint32_t find(std::string_view s) const { return slots[slot(hash(s), s)].label; }
    uint32_t add(std::string_view s) {
        uint64_t h = hash(s); size_t at = slot(h, s); if (slots[at].label != missing) return slots[at].label;
        if (text.size() + s.size() >= missing) throw std::length_error("too much label text");
        uint32_t label = uint32_t(size()); text.append(s); ends.push_back(uint32_t(text.size())); slots[at] = {uint32_t(h), label};
        if (size() * 2 > slots.size()) { slots.assign(slots.size() * 2, {}); for (uint32_t l = 0; l < size(); l++) { uint64_t g = hash(name(l)); slots[slot(g, name(l))] = {uint32_t(g), l}; } }
        return label;
    }
    size_t bytes() const { return sizeof *this + slots.capacity() * sizeof(Slot) + ends.capacity() * 4 + text.capacity(); }
};
} // namespace earth
