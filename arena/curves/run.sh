#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src="curves/$1/entry.cpp"
if [ "$1" = baseline ]; then src=-DREFERENCES; fi
clang++ -std=c++20 -O3 -mcpu=native -ffp-contract=off -Iarena/curves arena/curves/driver.cpp "$src" -o "$work/trial"
"$work/trial" "${2:-50000}" "${3:-42}"
