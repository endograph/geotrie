#!/bin/sh
# Empty training and point sets select the orientation-zero Hilbert leaf.
set -eu
cd "$(dirname "$0")/../.."
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
cat > "$d/fixed.cpp" <<'CPP'
#include "api.h"
namespace curve {
Model* adaptive(const XY*,size_t,const Window*,size_t);
Model* compile(const XY*,size_t,const Window*,size_t) {
    return adaptive(nullptr,0,nullptr,0);
}
}
CPP
build() { clang++ -std=c++20 -O3 -mcpu=native -ffp-contract=off -Iarena/curves "$@"; }
build -Dcompile=adaptive -c curves/neon/entry.cpp -o "$d/neon.o"
build -DCHECK_FIXED_HILBERT arena/curves/driver.cpp "$d/fixed.cpp" "$d/neon.o" -o "$d/trial"
"$d/trial" "${1:-250000}" "${2:-81073}"
