#!/bin/sh
# Occasional check of how far the exact tree scales with dimension. Not part of the
# gate: run it after a change to how the tree prunes or stores points, or before a
# release. Appends to space/results/dimensions.csv. About three minutes at 1M, or pick DIMS.
# NANOFLANN=/dir/with/header sh space/dimensions.sh   optional: N SEED DIMS
set -eu
cd "$(dirname "$0")/.."
n=${N:-1000000}; seed=${SEED:-42}; dims=${DIMS:-2 3 4 5 6 8 12 16 24}; log=space/results/dimensions.csv
echo "fab6b6a7081be7ab159d9fa07098c6b467774a5c5996e1214adb9bebcb898750  $NANOFLANN/nanoflann.hpp" | shasum -a 256 -c - >&2
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
flags="-std=c++20 -mcpu=native -ffp-contract=off"
clang++ $flags -O3 -DDEEP core/test.cpp -o "$work/deep" & a=$!
clang++ $flags -O3 -I"$NANOFLANN" space/dimensions.cpp -o "$work/dimensions" & b=$!
wait $a; wait $b
"$work/deep" "$seed" 100
tree=$(git hash-object core/tree.h | cut -c1-8) # which tree.h was measured
load=$(uptime | sed 's/.*averages*: *//; s/[ ,].*//')
head="date,tree,load,D,n,seed,shape,queries,tree_us,nano_us,scan_us,x_nano,x_scan,read_pct,B_per_pt,build_s"
[ -f "$log" ] || echo "$head" > "$log"
echo "$head"
for d in $dims; do # one at a time, so timings do not disturb each other
    "$work/dimensions" "$d" "$n" "$seed" > "$work/out" || { cat "$work/out"; exit 1; }
    sed "s/^/$(date +%F),$tree,$load,/" "$work/out" | tee -a "$log"
done
