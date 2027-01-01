#!/bin/sh
# sh public.sh N SEED SHAPE   the unmodified shared runner, saved to results/ with the host's load
set -eu
cd "$(dirname "$0")"; mkdir -p tmp results; export TMPDIR="$PWD/tmp/"; f=results/public-$3-$1-$2.csv
a=$(uptime | sed 's/.*averages: //'); sh ../../arena/gen4/run.sh opus "$1" "$2" "$3" > "$f" 2> tmp/public.err || { cat tmp/public.err; exit 1; }
echo "$3 $1 $2 load before: $a after: $(uptime | sed 's/.*averages: //')" | tee -a results/load.txt
