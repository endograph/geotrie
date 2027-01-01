#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
clang++ -O3 -std=c++20 -Wall -Wextra bench.cpp -lsqlite3 -o "$d/bench"
"$d/bench" "$d" "${1:-100000}" "${2:-64}" "${3:-1000}"
