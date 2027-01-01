#!/bin/sh
set -eu
cd "$(dirname "$0")"
export TMPDIR=$PWD
clang++ -std=c++20 -O3 -mcpu=native -ffp-contract=off -I../../arena/gen2 \
    ../../arena/gen4/driver.cpp entry.cpp "$@" -o trial
