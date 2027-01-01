#!/bin/sh
# sh earth/run.sh N SEED [cells]   core tree against the Generation 4 tree
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off -Iarena/gen4 -Iarena/gen2 earth/bench.cpp -o "$work/bench"
echo "shape,n,seed,query,engine,best_p50,best_p99,best_mean,call_p50,call_p99,index_B_per_pt,build_s"
"$work/bench" "$@"
