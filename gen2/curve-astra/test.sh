set -eu
export TMPDIR=$PWD
base=../../arena/gen2
clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off -I"$base" "$base/driver.cpp" "$base/control.cpp" entry.cpp -o trial "$@"
./trial 100000 42
