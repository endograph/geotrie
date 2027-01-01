#!/bin/sh
# Usage: sh stat.sh "N SHAPE SEED;..." "flags1" "flags2"...   Counts only, so up to six run in parallel.
cd "$(dirname "$0")"; b=../../arena/gen2; mkdir -p tmp; export TMPDIR="$PWD/tmp/"; cases=$1; shift; i=0
for f in "$@"; do i=$((i+1)); clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off -w -I$b -I. $f stat.cpp $b/control.cpp -o tmp/stat$i & done; wait
i=0; for f in "$@"; do i=$((i+1)); echo "$cases" | tr ';' '\n' | sed "s/^/$i /"; done |
    xargs -P 6 -L 1 sh -c 'i=$1; shift; echo "v$i $(tmp/stat$i "$@")"' _ | sort
i=0; for f in "$@"; do i=$((i+1)); echo "v$i: ${f:-default}"; done
