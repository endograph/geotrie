#!/bin/sh
set -eu
cd "$(dirname "$0")"
export TMPDIR=$PWD
clang++ -O3 -std=c++20 -mcpu=native -ffp-contract=off "$@" entry.cpp test.cpp -o check
./check
