#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
clang++ -std=c++20 -O1 -g -pthread -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all native_test.cpp -lsqlite3 -o "$d/test"
"$d/test" "$d"
mkdir "$d/bounded"
BOUNDED=1 "$d/test" "$d/bounded"
mkdir "$d/routed"
BOUNDED=1 ROUTED=1 "$d/test" "$d/routed"
