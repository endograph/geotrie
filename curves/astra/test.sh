#!/bin/sh
set -eu
cd "$(dirname "$0")"
export TMPDIR="$PWD"
bin=$(mktemp "$PWD/test.XXXXXXXX")
trap 'rm -f "$bin"' EXIT
clang++ -std=c++20 -O2 -DASTRA_CHECK_ORDER -Wall -Wextra -ffp-contract=off -I../../arena/curves test.cpp entry.cpp "$@" -o "$bin"
"$bin"
