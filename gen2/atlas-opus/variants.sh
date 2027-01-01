#!/bin/sh
# "@DIR flags" builds another source tree. Solo runs of several builds in alternation. Usage: sh variants.sh "N SEED ROUNDS" REPS "flags1" "flags2"...
set -eu
cd "$(dirname "$0")"; b=../../arena/gen2; mkdir -p tmp; export TMPDIR="$PWD/tmp/"
args=$1; reps=$2; shift 2; i=0; pids=
for f in "$@"; do i=$((i+1)); d=.; case "$f" in @*) d=${f#@}; d=${d%% *}; cp bench.cpp $d/; f=${f#@$d};; esac; clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off -w -I$b -I$d $f $d/bench.cpp $b/control.cpp -o tmp/var$i & pids="$pids $!"; done
for p in $pids; do wait $p; done
r=0; : > tmp/var.txt
while [ $r -lt $reps ]; do r=$((r+1)); j=0; for f in "$@"; do j=$((j+1)); tmp/var$j $args | sed "s/^/v$j /" >> tmp/var.txt; done; done
j=0; for f in "$@"; do j=$((j+1)); echo "v$j: ${f:-default}"; done
grep -E "sphere|urban|roads" tmp/var.txt | sed 's/|//g' | awk '{k=$2" "$1; n[k]++; a[k]=a[k]" "$9"/"$10"/"$11; m[k]+=$12; b[k]=$3} END{for(k in n) printf "%-10s B/pt %5.1f  mean %6.1f  p50/p90/p99:%s\n",k,b[k],m[k]/n[k],a[k]}' | sort
