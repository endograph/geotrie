#!/bin/sh
# Compile a tool into tmp/: sh dev.sh SOURCE OUTPUT [flags]
set -eu
cd "$(dirname "$0")"; mkdir -p tmp; export TMPDIR="$PWD/tmp/"; s=$1; o=$2; shift 2
clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off -Wall -Wextra -Wno-misleading-indentation -I../../arena/gen4 -I../../arena/gen2 -I. $s "$@" -o tmp/$o
