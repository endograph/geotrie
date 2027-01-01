#!/bin/sh
# sh dev.sh check|time N SEED [clang flags]. Shapes checked in parallel, timed serially.
set -eu
cd "$(dirname "$0")"
what=$1; n=$2; seed=$3; shift 3
mkdir -p tmp
t=tmp/run.$$
trap 'rm -rf "$t"' EXIT
mkdir "$t"
[ "$what" = check ] && set -- -DSTATS "$@"
clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off -Wall -I../../arena/gen2 "$@" bench.cpp ../../arena/gen2/control.cpp -o "$t/bench"
if [ "$what" = check ]; then
    for m in 0 1 2; do "$t/bench" "$n" "$seed" $m check > "$t/$m" 2>&1 & done
    wait; cat "$t"/[012]
else
    for m in 0 1 2; do "$t/bench" "$n" "$seed" $m; done
fi
