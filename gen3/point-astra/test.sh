#!/bin/sh
set -eu
cd "$(dirname "$0")"
mkdir -p tmp
export TMPDIR=$PWD/tmp/
clang++ -std=c++20 -O3 -mcpu=native -ffp-contract=off -Wall -Wextra -I../../arena/gen2 test.cpp -o tmp/test
tmp/test 0 1 "${1:-2000}"
