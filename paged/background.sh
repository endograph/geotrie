#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
clang++ -std=c++20 -O3 -pthread -Wall -Wextra background.cpp -lsqlite3 -o "$d/test"
src=${1:-$d}
if [ "$#" = 0 ]; then
    clang++ -O3 -std=c++20 build.cpp -o "$d/build"
    "$d/build" "$d" 256
fi
echo workload,round,mode,foreground_s,complete_s,p50_us,p99_us,drain_ms,checkpoint_ms,early_merges,eligible,nominated,delta,loc,stale,db_B,hot_us,uniform_us,hot_hash,uniform_hash,peak_B
for work in ${WORKLOADS:-waves mixed}; do
  for round in ${ROUNDS:-1 2 3}; do
    case "$round" in
      1) order="worker off idle inline";;
      2) order="inline idle off worker";;
      3) order="off inline worker idle";;
    esac
    if [ -n "${LIGHT:-}" ]; then
      case "$round" in
        1) order="light off worker";;
        2) order="worker light off";;
        3) order="off worker light";;
      esac
    fi
    for mode in $order; do
      dir="$d/$work-$round-$mode"
      mkdir "$dir"
      for file in "$src"/*.gt; do ln "$file" "$dir/"; done
      "$d/test" "$dir" "$mode" "$work" "$round"
    done
  done
done
