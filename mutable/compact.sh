#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
for name in original compact; do
  flags=
  if [ "$name" = compact ]; then flags=-DGT_COMPACT; fi
  clang++ -O3 -std=c++20 -pthread -Wall -Wextra $flags live.cpp -lsqlite3 -o "$d/$name"
done
echo variant,round,engine,n,cache_KiB,base_RSS,resident_B,peak_B,tree_B,sqlite_cache_B,disk_B,writes_s,reads_s,txn_p50_us,txn_p99_us,query_p50_us,query_p99_us
for round in 1 2 3 4; do
  order="original compact"
  if [ $((round%2)) = 0 ]; then order="compact original"; fi
  for cache in 16384 1024; do
    for name in $order; do
      row=$("$d/$name" "$d/test.db" hybrid 2000000 "$cache" 1000)
      echo "$name,$round,$row"
      rm "$d/test.db"
    done
  done
done
