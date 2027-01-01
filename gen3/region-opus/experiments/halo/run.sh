#!/bin/sh
# Does a generation 2 style record (one list per query cell) beat a partition?
# Frozen earlier engine with a binary tree. Only the halo changes between rows.
cd "$(dirname "$0")" || exit 1
t=../../tmp; mkdir -p $t ../../bin; exe=../../bin/halo
clang++ -std=c++20 -O3 -mcpu=native main.cpp -o $exe || exit 1
for k in city mixed; do
    [ -f $t/$k.txt ] || python3 ../../data.py 100000 $k 1 $t/$k.txt $t/$k.q
    awk '{print $1,$2,$3,0,$5,$2,$3,0,$5}' $t/$k.q > $t/$k.point.q
    for q in $k $k.point; do echo "$q"; for h in 0 .25 .5 1; do
        ROUNDS=3 $exe bench $t/$k.txt $t/$q.q 24 64 $h | grep -v rtree | sed 's/ | R-tree.*//'
    done; done
done
