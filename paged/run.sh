#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
clang++ -std=c++20 -O3 -Wall -Wextra bench.cpp -o "$d/bench"
if [ "$#" = 0 ]; then
  clang++ -std=c++20 -O3 -Wall -Wextra build.cpp -o "$d/build"
  "$d/build" "$d" 256
  dir=$d
else
  dir=$1
fi
echo mode,cache_MiB,traffic,queries,p50_us,p99_us,reads,hits,shards,multi,peak_B,workers_peak_B,checksum
for size in 1 16; do
  for mode in local workers; do
    "$d/bench" "$dir" "$size" "$mode" 5000 0
  done
done
# Buffered exhaustive verification happens only after all timings.
for mode in local workers; do
  "$d/bench" "$dir" 1 "$mode" 1 -16
done
