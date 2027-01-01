#!/bin/sh
# Exactness of Earth's index: optimized and sanitized builds, in parallel by size.
# sh earth/test.sh [SEED]   about 20 s
set -eu
cd "$(dirname "$0")"
seed=${1:-1}; work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
flags="-std=c++20 -mcpu=native -ffp-contract=off"
clang++ $flags -O3 test.cpp -o "$work/fast" & a=$!
clang++ $flags -O3 -DWEAK_HASH test.cpp -o "$work/weak" & b=$!
clang++ $flags -O1 -fsanitize=address,undefined -fno-sanitize-recover=all test.cpp -o "$work/san" & c=$!
wait $a; wait $b; wait $c
pids=""
"$work/fast" "$seed" 0 1000 & pids="$pids $!"
"$work/fast" "$seed" 4000 4000 & pids="$pids $!"
for part in 0 1 2 3; do "$work/fast" "$seed" 20000 20000 $part 4 & pids="$pids $!"; done
"$work/weak" "$seed" 1 1 & pids="$pids $!"
"$work/san" "$seed" 0 300 & pids="$pids $!"
for p in $pids; do wait "$p"; done
echo "EARTH TESTS PASSED"
