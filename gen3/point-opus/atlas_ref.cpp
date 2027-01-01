// The frozen gen2 entry under other names, as a paired reference for bench.cpp.
#define build build_b
#define nearest nearest_b
#define destroy destroy_b
#include "../../gen2/atlas-opus/entry.cpp"
// What its build does last: read all records, most used last, then the trie.
extern "C" void warm_b(void* s) {
    auto& ix = *static_cast<atlas::Index*>(s); uint64_t sum = 0;
    for (size_t i = ix.arenaBytes / 128; i--;) sum += ix.arena[i * 128];
    for (size_t i = 0; i < ix.trie.size(); i += 32) sum += ix.trie[i];
    asm volatile("" : : "r"(sum));
}
