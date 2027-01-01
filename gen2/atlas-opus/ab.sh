#!/bin/sh
# Usage: sh ab.sh "FLAGS A" "FLAGS B" "N SEED [BLOCKS]"... ; DIRB=path uses another source tree for B.
set -eu
cd "$(dirname "$0")"; b=../../arena/gen2; mkdir -p tmp; export TMPDIR="$PWD/tmp/"
F="-O3 -mcpu=native -std=c++20 -ffp-contract=off -w -I$b"
fa=$1; fb=$2; shift 2; d=${DIRB:-.}
clang++ $F $fa -Datlas=atlas_a -Dbuild=build_a -Dnearest=nearest_a -Ddestroy=destroy_a -c entry.cpp -o tmp/a.o & x=$!
clang++ $F $fb -Datlas=atlas_b -Dbuild=build_b -Dnearest=nearest_b -Ddestroy=destroy_b -c $d/entry.cpp -o tmp/b.o & y=$!
clang++ $F -c $b/control.cpp -o tmp/c.o & z=$!
clang++ $F -I. -c ab.cpp -o tmp/ab.o; wait $x; wait $y; wait $z
clang++ tmp/a.o tmp/b.o tmp/c.o tmp/ab.o -o tmp/ab
for a in "$@"; do echo "== A[$fa] B[$fb] $a"; tmp/ab $a; done
