#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
clang++ -std=c++20 -Wall -Wextra -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all mixed_test.cpp -lsqlite3 -o "$d/test"
for trigger in 0 5; do
    mkdir "$d/$trigger"
    "$d/test" "$d/$trigger" "$trigger"
done
