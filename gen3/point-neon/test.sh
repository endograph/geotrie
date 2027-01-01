#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
mkdir -p gen3/point-neon/scratch
echo "=== Building and running optimized adversarial exactness tests ==="
clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off -Iarena/gen2 \
    gen3/point-neon/test.cpp -o gen3/point-neon/scratch/test_opt
./gen3/point-neon/scratch/test_opt 1 12000

echo "=== Building and running ASan + UBSan adversarial exactness tests ==="
clang++ -O1 -g -fsanitize=address,undefined -std=c++20 -ffp-contract=off -Iarena/gen2 \
    gen3/point-neon/test.cpp -o gen3/point-neon/scratch/test_san
./gen3/point-neon/scratch/test_san 2 2000
