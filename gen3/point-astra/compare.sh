#!/bin/sh
set -eu
cd "$(dirname "$0")"
mkdir -p tmp
export TMPDIR=$PWD/tmp/
base=../../arena/gen2
flags="-O3 -std=c++20 -mcpu=native -ffp-contract=off -I$base"
clang++ $flags -Datlas=atlas_a -Dbuild=build_a -Dnearest=nearest_a -Ddestroy=destroy_a -c entry.cpp -o tmp/a.o
clang++ $flags -Datlas=atlas_b -Dbuild=build_b -Dnearest=nearest_b -Ddestroy=destroy_b -c ../../gen2/atlas-opus/entry.cpp -o tmp/b.o
clang++ $flags -Wno-return-type compare.cpp "$base/control.cpp" tmp/a.o tmp/b.o -o tmp/compare
tmp/compare 100000 21 40
