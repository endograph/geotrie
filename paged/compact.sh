#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
clang++ -O3 -std=c++20 -Wall -Wextra mixed.cpp -lsqlite3 -o "$d/mixed"
src=${1:-$d}
if [ "$#" = 0 ]; then
    clang++ -O3 -std=c++20 build.cpp -o "$d/build"
    "$d/build" "$d" 256
fi
echo workload,policy,threshold,phase,updates,merges,retired,rewritten,delta,loc,stale > compact-counts.csv
for workload in mixed waves; do
    unset GT_WAVES
    order="eager off quiet"
    rounds=4
    trigger=1024
    if [ "$workload" = waves ]; then
        export GT_WAVES=1
        rounds=2
        order="quiet off eager"
        trigger=512
    fi
    for policy in $order; do
        unset GT_QUIET
        size=$trigger
        if [ "$policy" = quiet ]; then export GT_QUIET=1; fi
        if [ "$policy" = off ]; then size=0; fi
        name="$workload-$policy"
        mkdir "$d/$name"
        for file in "$src"/*.gt; do ln "$file" "$d/$name/"; done
        "$d/mixed" "$d/$name" "$rounds" 64 "$size" > "compact-$name.csv" 2>"$d/log" || { cat "$d/log"; exit 1; }
        grep '^[0-9]' "$d/log" | sed "s/^/$workload,$policy,/" >> compact-counts.csv
    done
done
