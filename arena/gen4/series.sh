#!/bin/sh
# Serial runs, rotating entry order across workloads. Keep incomplete CSVs separate.
set -eu
cd "$(dirname "$0")/../.."
out=${1:?provide a new output directory}
seed=${2:-81073}
mkdir "$out"
for name in astra neon opus; do test -f "gen4/$name/entry.cpp" || { echo "Missing $name" >&2; exit 1; }; done
set -- astra neon opus
for n in ${SIZES:-1000000 3000000 10000000}; do
    for shape in sphere urban roads; do
        for name do
            path="$out/$name-$shape-$n-$seed.csv"
            sh arena/gen4/run.sh "$name" "$n" "$seed" "$shape" > "$path.partial"
            python3 arena/gen4/score.py "$path.partial" > "$path.score"
            mv "$path.partial" "$path"
            echo "$path"
            cat "$path.score"
        done
        set -- "$2" "$3" "$1"
    done
    set -- "$2" "$3" "$1"
done
