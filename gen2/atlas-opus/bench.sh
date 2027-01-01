#!/bin/sh
# Usage: sh bench.sh TAG [-D flags] -- "N SEED [ROUNDS]"...
set -eu
cd "$(dirname "$0")"; b=../../arena/gen2; tag=$1; shift; flags=
while [ "$1" != -- ]; do flags="$flags $1"; shift; done; shift
mkdir -p tmp; export TMPDIR="$PWD/tmp/"
clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off -I$b -I. $flags bench.cpp $b/control.cpp -o tmp/bench-$tag
for a in "$@"; do echo "== $tag $a"; ATLAS_STATS=1 tmp/bench-$tag $a; done
