#!/bin/sh
# Must pass before any change to core/tree.h is kept. About half a minute.
# sh core/gate.sh [BASE]   BASE is an earlier tree.h, default the committed one.
set -eu
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
if [ $# -gt 0 ]; then cat "$1" > "$work/old.h"; fi
cd "$(dirname "$0")"
if [ $# -gt 0 ]; then :
else git show HEAD:./tree.h > "$work/old.h" || { echo "no committed core/tree.h yet: pass a base file" >&2; exit 2; }; fi
sed 's/namespace core/namespace base/; s/CORE_/BASE_/g' "$work/old.h" > "$work/base.h"
flags="-std=c++20 -mcpu=native -ffp-contract=off -I. -I$work"
clang++ $flags -O3 test.cpp -o "$work/fast" & a=$!
clang++ $flags -O1 -fsanitize=address,undefined -fno-sanitize-recover=all test.cpp -o "$work/san" & b=$!
clang++ $flags -O3 ab.cpp -o "$work/ab" & c=$!
wait $a; wait $b; wait $c
"$work/fast" 1 600 & a=$!
"$work/san" 3 60 & b=$!
wait $a; wait $b
"$work/ab" "${N:-300000}" "${SEED:-42}" && echo "GATE PASSED" || { echo "GATE FAILED"; exit 1; }
