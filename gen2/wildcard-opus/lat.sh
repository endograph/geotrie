#!/bin/sh
# sh lat.sh N [clang flags]: paired warm latency against nanoflann and a gen1-style BVH
set -eu
cd "$(dirname "$0")"; n=$1; shift; mkdir -p tmp; b=tmp/lat.$$; trap 'rm -f "$b"' EXIT
clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off -w -I../../arena/gen2 "$@" compare.cpp ../../arena/gen2/control.cpp -o "$b"
for m in 0 1 2; do "$b" "$n" 42 $m; done
