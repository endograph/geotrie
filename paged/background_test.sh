#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
clang++ -std=c++20 -pthread -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all background_test.cpp -lsqlite3 -o "$d/test"
"$d/test" "$d"
