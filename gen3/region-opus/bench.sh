#!/bin/sh
# Atlas against a packed R-tree and a linear scan, in process and through the CLI.
cd "$(dirname "$0")" || exit 1
mkdir -p tmp; ./prepare || exit 1
for k in mixed city coast tangle; do
    n=100000; [ $k = tangle ] && n=20000
    [ -f tmp/$k.txt ] || python3 data.py $n $k 1 tmp/$k.txt tmp/$k.q &
done; wait
for k in mixed city coast tangle; do echo "$k"; ROUNDS=3 ./run bench tmp/$k.txt tmp/$k.q; done
for k in mixed city coast; do
    echo "$k, whole process: build, query 4,000 windows, scan 4,000 windows"
    /usr/bin/time -l ./run build "$PWD/tmp/$k.txt" "$PWD/tmp/$k.idx" 2>&1 | grep -E 'real|maximum'
    /usr/bin/time -l ./run query "$PWD/tmp/$k.idx" < tmp/$k.q 2>&1 >tmp/$k.a | grep -E 'real|maximum'
    /usr/bin/time -l ./run scan "$PWD/tmp/$k.txt" < tmp/$k.q 2>&1 >tmp/$k.b | grep -E 'real|maximum'
    cmp tmp/$k.a tmp/$k.b && echo "answers identical"
done
