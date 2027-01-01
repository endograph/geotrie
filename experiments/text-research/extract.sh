#!/bin/sh
set -eu
cd "$(dirname "$0")"
mkdir -p data
city=${1:-Tokyo}
case "$city" in
    Tokyo) pin=5a15fc1096edc2514ae1a11436d352f5dac137551f62758c98d4540cee546ed5 ;;
    Berlin) pin=57a6ff472406b08bb9cb12d2b9ad74981e5cc7adb75db4e410f07b7514092247 ;;
    *) echo "choose Tokyo or Berlin" >&2; exit 1 ;;
esac
map=data/$city.osm.pbf
if [ ! -f "$map" ]; then
    curl -fL -A osm-extract-fetch https://download.bbbike.org/osm/bbbike/$city/$city.osm.pbf -o "$map.part"
    mv "$map.part" "$map"
fi
if ! echo "$pin  $map" | shasum -a 256 -c -; then
    echo "$city extract changed. Set ANY=1 to benchmark the new data." >&2
    [ "${ANY:-}" = 1 ] || exit 1
fi
# Keep cleaned names as well as tag values in Earth's existing extraction.
sed 's/if (!place || t.name.empty()) t.labels.clear();/if (!place || t.name.empty()) t.labels.clear(); else if (!t.labels.empty()) put("name", t.name);/' ../../earth/osm.cpp > data/extract.cpp
clang++ -std=c++20 -O3 data/extract.cpp -lz -o data/extract
data/extract "$map" "data/$(echo "$city" | tr A-Z a-z)"
