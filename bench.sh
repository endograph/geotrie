#!/bin/sh
# sh bench.sh find|change|lab DATA SEED     Writes results/. Timings: run one at a time. SHOW=1 prints to the screen instead.
# DATA: tokyo-places, tokyo-streets (from TOKYO=/dir, or data/), or world, ocean, world-10 (synthetic, see data.h; the number is millions).
# Needs Homebrew abseil and sqlite, and cmake. The first run fetches LevelDB and builds into build/, which git ignores.
set -eu
cd "$(dirname "$0")"; mkdir -p build results; brew=$(brew --prefix); flags="-std=c++20 -O3 -mcpu=native -Wall -Wextra"
case $2 in tokyo-*) data=${TOKYO:-data}/$2.tsv;; *) data=$2;; esac
if [ "$1" = lab ]; then
  clang++ $flags lab.cpp -o build/lab; run="build/lab $data"
else
  if [ ! -f build/leveldb/out/libleveldb.a ]; then
    rm -rf build/leveldb; git clone -q https://github.com/google/leveldb build/leveldb; git -C build/leveldb checkout -q 99b3c03b3284f5886f9ef9a4ef703d57373e61be # 1.23
    cmake -S build/leveldb -B build/leveldb/out -DCMAKE_BUILD_TYPE=Release -DLEVELDB_BUILD_TESTS=OFF -DLEVELDB_BUILD_BENCHMARKS=OFF -DHAVE_SNAPPY=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5 > /dev/null 2>&1; cmake --build build/leveldb/out -j4 > /dev/null 2>&1
  fi
  if [ ! build/bench -nt bench.cpp ] || [ ! build/bench -nt rivals.h ] || [ ! build/bench -nt geotrie.h ] || [ ! build/bench -nt data.h ]; then
    clang++ $flags -isystem "$brew/include" -isystem "$brew/opt/sqlite/include" -isystem build/leveldb/include bench.cpp build/leveldb/out/libleveldb.a \
      -L"$brew/opt/sqlite/lib" -lsqlite3 -L"$brew/lib" -labsl_raw_hash_set -labsl_hash -labsl_city -labsl_raw_logging_internal -labsl_hashtablez_sampler -o build/bench
  fi
  run="build/bench $1 $data ${3:-1}"
fi
if [ -n "${SHOW:-}" ]; then exec $run; fi
out=results/$1-$2${3:+-$3}.csv; $run > build/part.csv; mv build/part.csv "$out"; echo "$out"
