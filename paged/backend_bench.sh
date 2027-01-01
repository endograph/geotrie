#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
clang++ -O3 -std=c++20 -pthread -Wall -Wextra backend_bench.cpp -lsqlite3 -o "$d/test"
src=${1:-$d}
if [ "$#" = 0 ]; then
    clang++ -O3 -std=c++20 build.cpp -o "$d/build"
    "$d/build" "$d" 256
fi
echo backend,trace,round,foreground_s,complete_s,drain_ms,batch_p50_us,batch_p99_us,hot_us,hot_p99_us,uniform_us,uniform_p99_us,bytes,peak_rss,hot_hash,uniform_hash
for mode in waves mixed; do
    for round in 1 2 3; do
        order="native sqlite"
        if [ "$round" = 2 ];then order="sqlite native";fi
        for engine in $order;do
            dir="$d/$mode-$round-$engine"
            mkdir "$dir"
            for file in "$src"/*.gt;do ln "$file" "$dir/";done
            "$d/test" "$dir" "$engine" "$mode" "$round"
        done
    done
done
