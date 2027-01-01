#!/bin/sh
# sh quiet.sh OUT N SEED: wait up to about 8 minutes for an idle host, then run the public driver.
set -eu
cd "$(dirname "$0")/../.."
i=0
while [ $i -lt ${GATE:-90} ]; do
    idle=$(top -l 2 -n 0 -s 2 | awk '/CPU usage/{v=$7} END{print int(v)}')
    [ "$idle" -ge 80 ] && break
    i=$((i+1)); sleep 3
done
before=$idle
sh arena/gen2/run.sh wildcard-opus "$2" "$3" > "gen2/wildcard-opus/$1" 2>/dev/null
after=$(top -l 2 -n 0 -s 1 | awk '/CPU usage/{v=$7} END{print int(v)}')
echo "$1 idle before $before% after $after%"
python3 arena/gen2/score.py "gen2/wildcard-opus/$1"
