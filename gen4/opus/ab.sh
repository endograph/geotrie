#!/bin/sh
# One CPU: compile and run one variant. sh ab.sh "FLAGS" PROGRAM ARGS...
cd "$(dirname "$0")"; f=$1; p=$2; shift 2
sh dev.sh $p.cpp ab-$p entry.cpp $f 2>&1 | grep error: && exit 1
echo "== $f"; tmp/ab-$p "$@"
