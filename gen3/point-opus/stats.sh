#!/bin/sh
# Structure counts, no timing. sh stats.sh "TOOL N SHAPE SEED;..." ; up to JOBS (default 6) at once.
cd "$(dirname "$0")"; echo "$1" | tr ';' '\n' | xargs -P "${JOBS:-6}" -L 1 sh -c 't=$1; shift; o=$("tmp/$t" "$@" 2>&1); printf "== %s %s\n%s\n" "$t" "$*" "$o"' _
