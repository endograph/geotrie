#!/bin/sh
# Builds the ablation and codec timing tools with the shared fixtures and 8x more held-out disks.
set -eu
cd "$(dirname "$0")"
mkdir -p build
sed 's/i<1024;++i) test/i<8192;++i) test/' ../../arena/curves/driver.cpp > build/driver8.cpp
grep -q 'i<8192;++i) test' build/driver8.cpp
clang++ -std=c++20 -O3 -mcpu=native -ffp-contract=off -Wno-return-type -I../../arena/curves -Ibuild lab.cpp -o build/lab
clang++ -std=c++20 -O3 -mcpu=native -ffp-contract=off -Wno-return-type -I../../arena/curves -Ibuild -I. codec.cpp -o build/codec
