#!/bin/sh
# Blood against C++ on one index: answers, time and size, native and wasm. Under a minute.
# BLOOD=path/to/blood sh experiments/blood/run.sh [N] [SEED...]
# Needs Blood 0.0.30, Apple Clang, emcc, node, and LLVM 21 with lld for Blood's wasm.
set -eu
cd "$(dirname "$0")"; here=$PWD; blood=${BLOOD:-blood}; n=${1:-1000000}; [ $# -gt 0 ] && shift; [ $# -gt 0 ] || set -- 1 2 3
export BLOOD_TOOLCHAIN=local; llvm=${LLVM:-/opt/homebrew/opt}
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT; cp -r geo "$work/geo"; python3 variants.py ../../core/tree.h "$work"
flags="-std=c++20 -O3 -mcpu=native -ffp-contract=off -I$work -I../../core"; lean="-fno-exceptions -fno-rtti -Wno-nontrivial-memcall"
(cd "$work/geo"; BLOOD_CPU=native "$blood" build geo --emit staticlib -o ../libgeo.a; BLOOD_CPU=native "$blood" build geo --emit cdylib -o ../blood.dylib
 PATH=$llvm/lld@21/bin:$PATH; export PATH BLOOD_CC="$llvm/llvm@21/bin/clang"
 for o in 3 z; do "$blood" build geo --target wasm32-unknown-unknown --emit cdylib --opt $o -o ../blood-$o.wasm; done) >&2
clang++ $flags race.cpp "$work/libgeo.a" -o "$work/race" & a=$!
clang++ $flags edge.cpp "$work/libgeo.a" -o "$work/edge" & b=$!
clang++ $flags $lean -fvisibility=hidden -dynamiclib -Wl,-dead_strip only.cpp -o "$work/cpp.dylib" & c=$!
em="-std=c++20 -mfpu=neon -msimd128 -ffp-contract=off $lean -I$work only.cpp -sSTANDALONE_WASM --no-entry -sEXPORTED_FUNCTIONS=_geo_cpp3 -sALLOW_MEMORY_GROWTH"
emcc -O3 $em -o "$work/cpp-3.wasm" & d=$!; emcc -Oz $em -o "$work/cpp-z.wasm" & e=$!
for p in $a $b $c $d $e; do wait $p; done; cd "$work"; "./edge"
echo "file,raw,gzip"; for f in cpp.dylib blood.dylib; do strip -x $f; done
for f in cpp.dylib blood.dylib cpp-3.wasm blood-3.wasm cpp-z.wasm blood-z.wasm; do echo "$f,$(($(wc -c < $f))),$(($(gzip -9c $f | wc -c)))"; done
first=1; for s; do if [ $first = 1 ]; then ./race "$n" "$s" "$work"; first=0; else ./race "$n" "$s"; fi; done
node "$here/wasm.mjs" "$work" cpp-3.wasm blood-3.wasm cpp-z.wasm blood-z.wasm
