#!/bin/sh
# sh versus.sh DATA SEED file|curve   Against nanoflann, S2 and GeoCell, about a minute each. Writes results/versus-*. SHOW=1 prints instead.
# file leaves the places in file order, curve sorts them along the curve first, which helps engines that read your own array.
# Needs Homebrew abseil and cmake. The first run fetches all three at pinned commits into build/ and compiles S2.
set -eu
cd "$(dirname "$0")"; mkdir -p build results; brew=$(brew --prefix)
fetch() { [ -d "build/$1" ] || { git init -q "build/$1"; git -C "build/$1" fetch -q --depth 1 "$2" "$3"; git -C "build/$1" checkout -q FETCH_HEAD; }; }
fetch nanoflann https://github.com/jlblancoc/nanoflann 07569859438a9edd6b44cb5115967f478556eab8 # 2.1.1
fetch s2 https://github.com/google/s2geometry eeec3e415ab76ad5d356991c61b3a80edaeadef8          # after 0.14
fetch geocell https://github.com/endograph/geotrie fc81d9c1ae721c9871c843c97322bff90ef10338       # the geocell branch
if [ ! -f build/s2/out/libs2.a ]; then
  cmake -S build/s2 -B build/s2/out -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS=-mcpu=native -DCMAKE_CXX_FLAGS_RELEASE="-O3 -DNDEBUG" -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTS=OFF -DBUILD_EXAMPLES=OFF -DCMAKE_PREFIX_PATH="$brew" > /dev/null 2>&1
  cmake --build build/s2/out -j4 --target s2 > /dev/null 2>&1
fi
if [ ! build/versus -nt versus.cpp ] || [ ! build/versus -nt geotrie.h ]; then
  clang++ -std=c++20 -O3 -mcpu=native -DNDEBUG -I. -isystem build/geocell -isystem build/nanoflann/include -isystem build/s2/src -isystem "$brew/include" versus.cpp build/s2/out/libs2.a \
    $(ls "$brew"/opt/abseil/lib/libabsl_*.dylib | grep -v -E 'test|benchmark|mock|flags_parse|flags_usage|log_flags|\.[0-9]+\.') -framework CoreFoundation -Wl,-dead_strip,-dead_strip_dylibs -o build/versus
fi
case $1 in tokyo-*) data=${TOKYO:-data}/$1.tsv;; *) data=$1;; esac
run="build/versus $data ${2:-1} ${3:-file}"; if [ -n "${SHOW:-}" ]; then exec $run; fi
out=results/versus-$1-${3:-file}-${2:-1}.csv; $run > build/part.csv; mv build/part.csv "$out"; echo "$out"
