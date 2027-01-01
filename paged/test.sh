#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
for tool in build bench; do
  clang++ -std=c++20 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all "$tool.cpp" -o "$d/$tool"
done
"$d/build" "$d" 8
for mode in local workers; do
  "$d/bench" "$d" 1 "$mode" 1 -1024
done
