#!/bin/sh
# Nearest ten on real places and streets, against nanoflann. Results go to
# results/real-tokyo-{places,streets}.csv, or to OUT. About a minute, once downloaded.
# NANOFLANN=<dir with nanoflann.hpp> sh earth/real.sh [SEED...]
# Data: BBBike's Tokyo extract, 93 MB, © OpenStreetMap contributors, ODbL 1.0
# (openstreetmap.org/copyright). BBBike keeps only its latest build, so a new
# download may differ from the pinned one. Set ANY=1 to measure it anyway.
set -eu
cd "$(dirname "$0")"; : "${NANOFLANN:?set NANOFLANN to the directory with nanoflann.hpp}"
[ $# -gt 0 ] || set -- 42 43 44
url=https://download.bbbike.org/osm/bbbike/Tokyo/Tokyo.osm.pbf; map=data/Tokyo.osm.pbf; out=${OUT:-results}
pin=5a15fc1096edc2514ae1a11436d352f5dac137551f62758c98d4540cee546ed5 # built 2026-12-26
mkdir -p data "$out"; [ -f $map ] || { curl -fL -A osm-extract-fetch -o $map.part $url; mv $map.part $map; }
if [ "$(shasum -a 256 $map | cut -d' ' -f1)" != $pin ]; then echo "$map is not the pinned build" >&2; [ -n "${ANY:-}" ] || exit 1; fi
clang++ -std=c++20 -O3 osm.cpp -lz -o data/osm & a=$!
clang++ -std=c++20 -mcpu=native -ffp-contract=off -O3 -isystem "$NANOFLANN" real.cpp -o data/real & b=$!
wait $a; wait $b; data/osm $map data/tokyo
for set in places streets; do data/real data/tokyo $set "$@" > "$out/real-tokyo-$set.csv"; done # one at a time: these are timings
