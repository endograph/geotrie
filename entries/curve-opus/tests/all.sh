#!/bin/sh
# Every test, independent groups side by side. Nothing here is timed.
cd "$(dirname "$0")" || exit 1
t=$(mktemp -d) && trap 'rm -rf "$t"' EXIT
../prepare || exit 1
{ rustc --edition 2021 -O --test -o "$t/unit" ../src/main.rs 2>/dev/null && "$t/unit" >"$t/rust.log" 2>&1; echo $? >"$t/rust"; } &
for g in Shapes Hard Process Codes; do
  { python3 -m unittest test_entry.$g >"$t/$g.log" 2>&1; echo $? >"$t/$g"; } &
done
for s in 42 1 2 3; do
  { python3 ../../../arena/judge.py .. --n 20000 --seed $s >"$t/judge$s.log" 2>&1; echo $? >"$t/judge$s"; } &
done
wait
bad=0
for f in "$t"/*.log; do
  n=$(basename "$f" .log)
  echo "== $n: exit $(cat "$t/$n")"; tail -n 25 "$f"
  [ "$(cat "$t/$n")" = 0 ] || bad=1
done
exit $bad
