#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
clang++ -O3 -std=c++20 -Wall -Wextra -pthread sustained.cpp -o "$d/test"
src=${1:-$d}
if [ "$#" = 0 ]; then
    clang++ -O3 -std=c++20 build.cpp -o "$d/build"
    "$d/build" "$d" 256
fi
echo mode,round,generation,moves,files,segment_output_B,stored_B,moves_s,drain_ms,p50_us,p99_us,max_ms,hot_us,uniform_us,uniform_p99_us,peak_B,hot_hash,uniform_hash
for round in ${ROUNDS:-1 2 3}; do
    order="${BASELINE:-tiered} ${COMPARE:-full}"
    if [ "$round" = 2 ];then order="${COMPARE:-full} ${BASELINE:-tiered}";fi
    for mode in $order; do
        sub="$d/$mode-$round"
        mkdir "$sub"
        for file in "$src"/*.gt; do ln "$file" "$sub/"; done
        "$d/test" "$sub" "$mode" "$round"
    done
done
