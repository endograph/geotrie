# SIMD Neon

This ARM64 entry projects XYZ onto a cube grid and subdivides dense cells.
A local query checks the home cell and nearby cells, including across face
boundaries. If the distance bound cannot exclude farther cells, search
restarts in the global eight-way bounding-box tree. NEON handles groups
of bounds and quantized leaf coordinates. Ambiguous ordering triggers
double-precision refinement. Ambiguity at the tenth-place cutoff triggers
a separate exact search. The input array must remain live.

The parent
extracted check.cpp from its development tests and ran both paired trials.
No memory measurement or formal review of floating-point bounds yet.
A future filter would need to count only matching points toward the cutoff.

From the repository root, run the following commands.

```sh
sh arena/gen2/run.sh simd-neon 100000 81073
sh arena/gen2/run.sh simd-neon 1000000 81073
tmp=$(mktemp -d)
clang++ -std=c++20 -O2 -mcpu=native -ffp-contract=off -fsanitize=address,undefined -Iarena/gen2 gen2/simd-neon/{entry,check}.cpp -o "$tmp/check"
"$tmp/check"
```

The first 1M rerun exposed an out-of-bounds subgrid read when infinity
represented both the initial cutoff and the distance to a missing neighbor.
The frozen version uses explicit neighbor checks and a finite cutoff.
All 232 additional comparisons and the million-point driver passed under
AddressSanitizer and UBSan. To reproduce the regression check, compile
the check command above with arena/gen2/driver.cpp and arena/gen2/control.cpp
in place of check.cpp, then run the binary with arguments 1000000 81073.

At one million points the strongest speedup was on the sphere, 500 ns
median and 1500 ns p99. All six paired cases missed the 10× goal.
See the raw CSVs in arena/gen2/results.
