#!/bin/sh
set -eu
cd "$(dirname "$0")"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
case "${1:-}" in
  pool) variants="0 16 32"; shift ;;
  slack) variants="0 16 4"; shift ;;
  *) variants="0 8 16" ;;
esac
for step in $variants; do
  case "$step" in
    32) flag=-DGT_POOL ;;
    4) flag=-DGT_SLACK=4 ;;
    *) flag=-DGT_STEP=$step ;;
  esac
  clang++ -O3 -Wall -Wextra -std=c++20 "$flag" churn.cpp -o "$d/$step"
done
echo step,seed,moves,tree_B,rows_B,directory_B,rss_B,peak_B,ns_move,checksum
if [ "$#" -eq 0 ]; then set -- 42 73 81073; fi
for seed in "$@"; do
  case "$seed" in
    73) order="${variants#* } 0" ;;
    81073) order="${variants##* } ${variants% *}" ;;
    *) order="$variants" ;;
  esac
  for step in $order; do "$d/$step" "$step" 21 "$seed"; done
done
