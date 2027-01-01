#!/bin/sh
# The target benchmark: single calls, against the best of four nanoflann leaf sizes.
# NANOFLANN=/dir/with/header sh earth/trial.sh N SEED sphere|urban|roads [gen4]
# Row numbers serve as IDs, as they do in earth::Places. "gen4" runs Generation 4 Opus.
set -eu
cd "$(dirname "$0")/.."
echo "fab6b6a7081be7ab159d9fa07098c6b467774a5c5996e1214adb9bebcb898750  $NANOFLANN/nanoflann.hpp" | shasum -a 256 -c - >&2
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
sed 's/uint32_t(i\*2654435761u)/uint32_t(i)/' arena/gen4/driver.cpp > "$work/driver.cpp"
entry=earth/entry.cpp; [ "${4:-}" != gen4 ] || entry=gen4/opus/entry.cpp
clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off -Iarena/gen4 -Iarena/gen2 -I"$NANOFLANN" "$work/driver.cpp" "$entry" -o "$work/trial"
"$work/trial" "$1" "$2" "$3"
