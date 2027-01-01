#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
clang++ -std=c++20 -O3 -Wall -Wextra mixed.cpp -lsqlite3 -o "$d/mixed"
if [ "$#" = 0 ]; then
  clang++ -std=c++20 -O3 build.cpp -o "$d/build"
  "$d/build" "$d" 256
  src=$d
else
  src=$1
fi
trial(){
  mkdir "$d/$1"
  for file in "$src"/*.gt; do ln "$file" "$d/$1/"; done
  "$d/mixed" "$d/$1" "$2" "$3" ${4:-}
}
if [ "$#" = 0 ]; then
  trial cache 4 64 > mixed.csv
  trial control 4 0 > control.csv
fi
echo views,updates,writes_s,queries_s,hot_p50_us,hot_p99_us,hash > interleaved.csv
for views in 0 64; do
  trial "alt$views" 2 "$views" interleave >/dev/null 2>"$d/log"
  grep '^[0-9]' "$d/log" >> interleaved.csv
done
