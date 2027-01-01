#!/bin/sh
# Compile a development tool: sh dev.sh SOURCE OUTPUT [flags]. Output goes to tmp/.
set -eu
cd "$(dirname "$0")"; mkdir -p tmp; export TMPDIR="$PWD/tmp/"; b=../../arena/gen2; s=$1; o=$2; shift 2
F="-O3 -mcpu=native -std=c++20 -ffp-contract=off -w -I$b -I."
[ "$s" != bench ] || { clang++ $F -I../../gen2/atlas-opus -c atlas_ref.cpp -o tmp/atlas.o; set -- "$@" tmp/atlas.o; }
clang++ $F $s.cpp $b/control.cpp "$@" -o tmp/$o
