#!/bin/sh
# sh compare.sh N SEED SHAPE PASSES   earlier entries are built without their warming sweeps
set -eu
cd "$(dirname "$0")"; mkdir -p tmp; export TMPDIR="$PWD/tmp/"; F="-O3 -mcpu=native -std=c++20 -ffp-contract=off -w -I../../arena/gen4 -I../../arena/gen2 -I."
if [ ! -x tmp/compare ] || [ -n "$(find . ../../arena/gen4 -name '*.h' -newer tmp/compare -o -name 'compare.*' -newer tmp/compare -o -name variant.cpp -newer tmp/compare)" ]; then
old() { clang++ $F $3 -Dbuild=$1_build -Dnearest=$1_nearest -Ddestroy=$1_destroy -c $2/entry.cpp -o tmp/$1.o; }
new() { clang++ $F -Dnear4=near_$1 -DPREFIX=$1 $2 -c variant.cpp -o tmp/$1.o; }
old rows ../../gen3/point-opus -DRW_NO_WARM; old atlas ../../gen2/atlas-opus -DATLAS_NO_WARM
new base ""; new packed -DATLAS_STRIDE=1; new slim -DATLAS_ROWS=12; new wide -DATLAS_ROWS=18
clang++ $F compare.cpp entry.cpp tmp/rows.o tmp/atlas.o tmp/base.o tmp/packed.o tmp/slim.o tmp/wide.o -o tmp/compare
fi
tmp/compare "$@"
