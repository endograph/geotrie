#!/bin/sh
# sh test.sh [SEED]: adversarial cases, optimized and sanitized, in parallel.
set -u
cd "$(dirname "$0")"; seed=${1:-1}; t=tmp/test.$$; mkdir -p "$t"; trap 'rm -rf "$t"' EXIT
f="-mcpu=native -std=c++20 -ffp-contract=off -Wall -Wextra -I../../arena/gen2"
clang++ -O3 $f test.cpp -o "$t/fast" & a=$!
clang++ -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined $f test.cpp -o "$t/san" & b=$!
wait $a && wait $b || exit 1
pids=; for k in 0 1; do "$t/fast" $k 2 "$seed" > "$t/f$k" 2>&1 & pids="$pids $!"; "$t/san" $k 2 "$((seed+1))" > "$t/s$k" 2>&1 & pids="$pids $!"; done
bad=0; for p in $pids; do wait "$p" || bad=1; done
cat "$t"/f? "$t"/s?; [ $bad = 0 ] && echo PASS || echo FAIL; exit $bad
