#!/bin/sh
# Four optimized shards and two sanitizer shards, in parallel. Extra -D flags are passed through.
set -u
cd "$(dirname "$0")"; mkdir -p tmp; export TMPDIR="$PWD/tmp/"
F="-std=c++20 -mcpu=native -ffp-contract=off -Wall -Wextra -I../../arena/gen2 -I. $*"
clang++ -O3 $F test.cpp -o tmp/test & a=$!
clang++ -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined $F test.cpp -o tmp/test-san & b=$!
wait $a || exit 1; wait $b || exit 1
pids=
for i in 0 1 2 3; do tmp/test $i 1 & pids="$pids $!"; done
for i in 4 5; do tmp/test-san $i 1 2000 & pids="$pids $!"; done
status=0; for p in $pids; do wait $p || status=1; done
[ $status = 0 ] && echo "all shards passed" || echo "FAILURES"; exit $status
