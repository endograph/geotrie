#!/bin/sh
# Everything in results/, one trial at a time. About ten minutes. TOKYO=/dir/with/tokyo-tsvs sh all.sh
set -eu
cd "$(dirname "$0")"
for seed in 1 2 3; do for data in tokyo-places tokyo-streets world; do sh bench.sh find $data $seed; done; for data in tokyo-streets world; do sh bench.sh change $data $seed; done; done
for data in ocean world-10; do sh bench.sh find $data 1; done; sh bench.sh change world-10 1
for data in tokyo-places tokyo-streets world world-10; do sh bench.sh lab $data; done
