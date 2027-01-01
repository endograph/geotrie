#!/bin/sh
set -eu
cd "$(dirname "$0")"
mkdir -p data
flags="-std=c++20 -mcpu=native -ffp-contract=off -Wall -Wextra"
if [ "${1:-}" = test ]; then
    clang++ $flags -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all bench.cpp -o data/test
    data/test test
    exit
fi
city=${1:-Tokyo}
(sh extract.sh "$city" && python3 prepare.py "$city") & data_pid=$!
clang++ $flags -O3 bench.cpp -o data/bench & bench_pid=$!
clang++ $flags -O3 nearby.cpp -o data/nearby & cli_pid=$!
wait "$data_pid"
wait "$bench_pid"
wait "$cli_pid"
uptime
data/bench
uptime
python3 summarize.py "$city"
