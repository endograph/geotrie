#!/bin/sh
# Labeled search against one nanoflann tree per label. By hand, about 10 s at 1M.
# NANOFLANN=/dir/with/header sh core/labels.sh N SEED [sweep]
set -eu
cd "$(dirname "$0")"
echo "fab6b6a7081be7ab159d9fa07098c6b467774a5c5996e1214adb9bebcb898750  $NANOFLANN/nanoflann.hpp" | shasum -a 256 -c - >&2
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
clang++ -std=c++20 -mcpu=native -ffp-contract=off -O3 -I"$NANOFLANN" labels.cpp -o "$work/labels"
"$work/labels" "$@"
