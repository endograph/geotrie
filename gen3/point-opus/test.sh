#!/bin/sh
# Adversarial exactness. Four optimized seeds over all sizes, two sanitizer seeds
# up to n=2000, split by size so that JOBS (default 6) processes share the work.
# Extra arguments are compiler flags, such as -DRW_TARGET=8.
set -eu
cd "$(dirname "$0")"; mkdir -p tmp; export TMPDIR="$PWD/tmp/"
F="-std=c++20 -mcpu=native -ffp-contract=off -Wall -Wextra -Wno-misleading-indentation -I../../arena/gen2 -I."
clang++ -O3 $F "$@" test.cpp -o tmp/test & a=$!
clang++ -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined $F "$@" test.cpp -o tmp/test-san & b=$!
clang++ -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined $F "$@" share_test.cpp -o tmp/share & c=$!
wait $a; wait $b; wait $c
{ echo share; for i in ${SEEDS:-0 1 2 3}; do for r in "30000 99999" "12000 12000" "0 2000"; do echo "test $i 1 $r"; done; done
  for i in 4 5; do for r in "2000 2000" "0 300"; do echo "test-san $i 1 $r"; done; done; } |
  xargs -P "${JOBS:-6}" -L 1 sh -c 't=$1; shift; "tmp/$t" "$@" || { echo "FAILURES $t $*"; exit 1; }' _ || { echo FAILURES; exit 1; }
echo "all shards passed"
