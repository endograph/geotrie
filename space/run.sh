#!/bin/sh
# NANOFLANN=/dir/with/header sh space/run.sh D N SEED   D is 2, 3 or 4, nanoflann 1.5.4
set -eu
cd "$(dirname "$0")/.."
echo "fab6b6a7081be7ab159d9fa07098c6b467774a5c5996e1214adb9bebcb898750  $NANOFLANN/nanoflann.hpp" | shasum -a 256 -c - >&2
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off -I"$NANOFLANN" space/bench.cpp -o "$work/bench"
echo "D,n,shape,engine,p50_ns,p99_ns,mean_ns,index_B_per_pt,build_s"
"$work/bench" "$@"
