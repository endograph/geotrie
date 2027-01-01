#!/bin/sh
# Power cuts against a model of the native store, then what a durable write costs. Seconds.
# BLOOD=path/to/blood sh experiments/blood/crash/run.sh     Needs Blood 0.0.30. The cost part is macOS only.
set -eu
cd "$(dirname "$0")"; export BLOOD_TOOLCHAIN=local
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT; mkdir "$work/model" "$work/store"; cp ./*.blood "$work/model"
clang++ -std=c++20 -O3 -pthread cost.cpp -o "$work/cost" & c=$!
(cd "$work/model" && "${BLOOD:-blood}" test --show-output) > "$work/log" 2>&1 || { cat "$work/log"; exit 1; }
sed -n 's/^sweep_tests.blood:[0-9]*: //p; /^ok /p' "$work/log"
wait $c; "$work/cost" "$work/store"
