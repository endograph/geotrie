#!/bin/sh
# Break one rule at a time. Every mutant must be caught by test.py.
cd "$(dirname "$0")" || exit 1
mkdir -p tmp bin
try() { # name, file, sed expression
    d=tmp/mutant-$1; mkdir -p "$d"; cp geom.h atlas.h build.h baseline.h main.cpp "$d"
    sed "$3" "$2" > "$d/$2"
    cmp -s "$2" "$d/$2" && { echo "$1: pattern did not apply"; return; }
    clang++ -std=c++20 -O1 "$d/main.cpp" -o "bin/mutant-$1" || { echo "$1: does not compile"; return; }
    if ENGINE=mutant-$1 python3 -B test.py 60 5 1 > "$d/log" 2>&1; then echo "$1: SURVIVED"; else echo "$1: caught"; fi
}
try open-contact geom.h 's/return lo <= 0 \&\& hi >= 0/return lo < 0 \&\& hi > 0/' &
try no-time-plane geom.h 's/straddles(a\[1\], a\[2\], b\[1\]/true || straddles(a[1], a[2], b[1]/' &
try tie-slope geom.h 's/|| (s == 0 \&\& bx > ax)//' &
try anchor-tie geom.h 's/(X - ax) >= 0;/(X - ax) > 0;/' &
wait
try loose-sure atlas.h 's/b - (s > 0), 0/b, 0/' &
try short-window atlas.h 's/^ *if (w.hi\[0\] < n.lo\[0\].*continue;//' &
try tight-bounds build.h 's/std::ceil(std::max(x, y) + 1e-6)/std::floor(std::max(x, y))/' &
try no-corners build.h 's/corner(X, Y); corner(X2, Y); corner(X, Y2); corner(X2, Y2);//' &
try integer-walls build.h 's/wl\[a\] = 2 \* i64(cl\[a\]) - 1; wh\[a\] = 2 \* i64(ch\[a\]) + 1;/wl[a] = 2 * i64(cl[a]); wh[a] = 2 * i64(ch[a]);/' &
wait
