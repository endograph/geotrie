#!/bin/sh
# sh test.sh [SEED...]   Seeds run side by side, half of them under the address and undefined-behaviour sanitizers.
set -eu
cd "$(dirname "$0")"; work=$(mktemp -d); trap 'rm -rf "$work"' EXIT; [ $# -gt 0 ] || set -- 1 2 3
warn="-Wall -Wextra -Wpedantic"
clang++ -std=c++20 -O1 -g -mcpu=native $warn -fsanitize=address,undefined -fno-sanitize-recover=all test.cpp -o "$work/san" & a=$!
clang++ -std=c++20 -O3 -mcpu=native $warn -DGEOTRIE_LEAF=16 test.cpp -o "$work/tiny" & b=$! # many splits and stretches
clang++ -std=c++20 -O3 -mcpu=native $warn test.cpp -o "$work/fast" & c=$!
wait $a; wait $b; wait $c; jobs=
for seed; do for kind in san tiny fast; do "$work/$kind" "$seed" > "$work/$kind-$seed" & jobs="$jobs $!"; done; done
for job in $jobs; do wait "$job"; done
cat "$work"/*-* | sort | uniq -c
