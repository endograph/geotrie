// This engine under another name and other constants, for compare.cpp. Flags:
// -Dnear4=NAMESPACE -DPREFIX=NAME plus the constants to change.
#include "engine.h"
#define JOIN2(a, b) a##b
#define JOIN(a, b) JOIN2(a, b)
extern "C" {
void* JOIN(PREFIX, _make)(const ::Point* p, const g4::Tags* t, size_t n) { return new near4::Engine(p, t, n); }
size_t JOIN(PREFIX, _ask)(void* s, const g4::Query& q, uint32_t* out) { return static_cast<const near4::Engine*>(s)->search(q, out); }
size_t JOIN(PREFIX, _bytes)(void* s) { return static_cast<const near4::Engine*>(s)->bytes(); }
}
