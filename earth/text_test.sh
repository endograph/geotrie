#!/bin/sh
set -eu
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
flags="-std=c++20 -mcpu=native -ffp-contract=off -Wall -Wextra"
(clang++ $flags -O3 text_test.cpp -o "$work/fast" && "$work/fast") & fast=$!
(clang++ $flags -O1 -fsanitize=address,undefined -fno-sanitize-recover=all text_test.cpp -o "$work/san" && "$work/san") & san=$!
wait "$fast"
wait "$san"
