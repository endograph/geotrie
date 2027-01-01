#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
clang++ -O3 -std=c++20 -pthread -Wall -Wextra live.cpp -lsqlite3 -o "$d/live"
echo engine,n,cache_KiB,base_RSS,resident_B,peak_B,tree_B,sqlite_cache_B,disk_B,writes_s,reads_s,txn_p50_us,txn_p99_us,query_p50_us,query_p99_us
for engine in nano plain hybrid rtree; do
  for cache in 16384 1024; do
    "$d/live" "$d/$engine$cache.db" "$engine" "${1:-2000000}" "$cache" "${2:-1000}"
    if [ "$engine" = nano ]; then break; fi
  done
done
