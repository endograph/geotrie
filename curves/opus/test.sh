#!/bin/sh
# Optimised run, then the same checks under address and undefined sanitizers.
set -eu
cd "$(dirname "$0")"
mkdir -p build
flags="-std=c++20 -ffp-contract=off -Wall -Wextra -I../../arena/curves"
clang++ $flags -O3 -mcpu=native test.cpp -o build/test
./build/test
clang++ $flags -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all test.cpp -o build/test_san
./build/test_san
