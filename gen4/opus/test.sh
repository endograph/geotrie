#!/bin/sh
# Exactness, one CPU. sh test.sh [fast|hash|san] [SEED...]; all three by default.
#   fast: optimized, every size up to 20,000 points
#   hash: most distinct tokens share a hash
#   san:  ASan and UBSan, up to 300 points, where every storage form occurs
set -eu
cd "$(dirname "$0")"; mkdir -p tmp; export TMPDIR="$PWD/tmp/"
part=${1:-all}; [ $# -eq 0 ] || shift; [ $# -gt 0 ] || set -- 0
F="-std=c++20 -mcpu=native -ffp-contract=off -Wall -Wextra -Wno-misleading-indentation -I../../arena/gen4 -I../../arena/gen2 -I. test.cpp entry.cpp"
run() { # name, flags, sizes
    clang++ $2 $F -o "tmp/test-$1"; for s in $seeds; do "tmp/test-$1" "$s" $3; done
}
seeds="$*"
case $part in fast|all) run fast -O3 "";; esac
case $part in hash|all) run hash "-O3 -DWEAK_HASH" "10 1000";; esac
case $part in san|all) run san "-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined" "10 300";; esac
echo "passed: $part"
