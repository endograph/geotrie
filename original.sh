#!/bin/sh
# Fetches the 2014 GeoTrie at a pinned commit and shows its bugs by running it. Needs git, node and npm.
set -eu
cd "$(dirname "$0")"; here=$PWD
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
git clone -q https://github.com/endograph/geotrie "$work/geotrie"; cd "$work/geotrie"
git checkout -q 57e0125079da6f74559171c9aa9371770cca6286
# package.json omits lodash. npm also prunes the vendored hash, so put that back.
npm i --no-save --ignore-scripts --no-audit --no-fund --silent through@2.3.8 shutup@0.0.1 event-stream@3.3.4 lodash@4.17.21
git checkout -q -- node_modules
ORIGINAL="$work/geotrie" node "$here/original.js"
