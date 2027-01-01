#!/bin/sh
set -eu
cd "$(dirname "$0")"
export TMPDIR="$PWD"
bin=$(mktemp "$PWD/test.XXXXXXXX")
trap 'rm -f "$bin"' EXIT
clang++ -std=c++20 -O3 -mcpu=native -ffp-contract=off -I../../arena/curves ../../arena/curves/driver.cpp entry.cpp "$@" -o "$bin"
"$bin" 50000 42
