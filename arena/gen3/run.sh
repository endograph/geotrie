#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
base=arena/gen2
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
if [ ! -f "$base/nanoflann.hpp" ]; then
    docker run --rm --network none gt2-refs cat /usr/include/nanoflann.hpp > "$work/nanoflann.hpp"
else
    cp "$base/nanoflann.hpp" "$work/"
fi
echo "fab6b6a7081be7ab159d9fa07098c6b467774a5c5996e1214adb9bebcb898750  $work/nanoflann.hpp" | shasum -a 256 -c - >&2
src="gen3/$1/entry.cpp"
if [ "$1" = baseline ]; then src=-DBASELINE; fi
flag=
if [ "$1" = point-opus ] && [ "${4:-}" = no-warm ]; then
    flag=-DRW_NO_WARM
elif [ "$#" -gt 3 ]; then
    echo "Only point-opus accepts a fourth argument (no-warm)" >&2
    exit 2
fi
clang++ $flag -O3 -mcpu=native -std=c++20 -ffp-contract=off -I"$base" -I"$work" "$base/driver.cpp" "$base/control.cpp" "$src" -o "$work/trial"
"$work/trial" "${2:-100000}" "${3:-42}"
