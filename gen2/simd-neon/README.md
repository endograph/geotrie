# simd-neon (Generation 2)

Exact nearest-10 search on unit-sphere XYZ doubles for Apple Silicon (ARM64 NEON),
implemented in [entry.cpp](entry.cpp) with zero external dependencies and single-threaded
build and query.

## Reproduction

From the repository root:

```sh
sh arena/gen2/run.sh simd-neon 100000 42 > trial_100k.csv
sh arena/gen2/run.sh simd-neon 1000000 42 > trial_1m.csv
python3 arena/gen2/score.py trial_100k.csv trial_1m.csv
```

With a fresh seed (e.g., `1337`):

```sh
sh arena/gen2/run.sh simd-neon 100000 1337 > trial_100k_1337.csv
sh arena/gen2/run.sh simd-neon 1000000 1337 > trial_1m_1337.csv
python3 arena/gen2/score.py trial_100k_1337.csv trial_1m_1337.csv
```

## Critique of Generation 1 (`hardware-opus`)

Generation 1 `hardware-opus` was the fastest Gen 1 entry (~583 ns in-process p50 at 1M,
`k = 10`). It demonstrated three strong hardware bets: wide SIMD-friendly AABB nodes,
hot `u16` quantized leaf columns (6 B/row) decoupled from cold exact coordinates, and
stack-frame depth-first descent with no node priority queue.

However, profiling and adapting its ideas to Generation 2's exact `dist2` (`k = 10`) kernel
exposed five bottlenecks that held it back:

1. **Per-leaf candidate pipeline overhead for fixed `k = 10`**: `hardware-opus` ran a 6-step
   interpolation loop over 64 rows, recomputed scalar `double` `sqrt` for every surviving
   candidate, pushed to `std::vector<Cand>` and a `std::vector<double>` max-heap, then
   radix/introsorted `cand` and decoded cold rows in `finish()`. On Gen 2 where `k = 10` is
   fixed and `dist2` is 8 flops (not haversine trig), that bookkeeping costs hundreds of
   nanoseconds per query.
2. **Power-of-2 median splits cut across 1D structures**: Splitting on `half * LEAF` aligned
   subtrees to implicit positions, but on parallel road strips (`roads`) it sliced through
   strips instead of cutting in empty gaps, doubling leaves visited (5.12 leaves/query vs
   ~1.5 with sliding-midpoint splits).
3. **Full tree descent on every query**: Descending 4–5 levels of 384-byte `Group` nodes
   touches 12–15 cache lines before reaching the first leaf.
4. **Scalar store-to-load forwarding stalls in `Level`**: Writing `v.lb[c] = INFINITY` as a
   4-byte scalar store followed by a 16-byte NEON `vld1q_f32` stalls on ARM64 pipelines.
5. **No direct spatial entry for uniform or dense-cluster regimes**: Every query pays full
   tree depth even when a 1-hop grid lookup lands directly on the local leaf.

## Architecture & Changes (`simd-neon`)

`simd-neon` keeps `hardware-opus`'s hot/cold separation and wide NEON AABBs, while replacing
tree construction, leaf selection, error bounding, and entry dispatch:

1. **Two-Level Direct Entry (`CubeGrid` + Adaptive `SubGrid`)**:
   - **Level 1 (`CubeGrid`)**: Maps the unit sphere onto a `6 × G × G` gnomonic cube map
     (`G = clamp(sqrt(n / 130), 4, 96)`, targeting ~22 pts/cell on uniform data; 35 KB in L1D
     at 100k, 363 KB in L2 at 1M).
   - **Exact convex-cone pruning**: For interior cells, the 4 cell walls and 4 outer 3×3 walls
     are exact 3D planes through the origin (`d2 = (a - c·w)^2 / (1 + c^2)`). Neighbors are
     visited in **nearest-wall-first** order with parallel `__builtin_prefetch`.
   - **AABB-pruned cross-face border cells**: Border cells precompute their exact 7–8 touching
     neighbors across cube edges and 3-face corners along with float32 AABBs (`BorderNbrs`),
     pruning unreachable border neighbors in NEON and certifying against the proven cube-corner
     lower bound (`0.50 / G^2 < 2 / (3 G^2)`).
   - **Level 2 (`SubGrid`) for dense cells (`cnt > 96`)**: Uses a 256-point 2nd–98th percentile
     trimmed box (so sparse background outliers inside a city cell cannot collapse the city
     into one bucket). Thin 1D cells (`roads`, `span1 <= 0.03 * span0`) get a 1D bucket array;
     2D clusters (`urban`) get an aspect-matched 2D sub-grid. Boundary buckets clamp outliers
     so all interior wall planes remain exact.
   - **Sparse-cell coalescing**: Sparse background cells (`cell_cnt < 5` or 3×3 `< 12`) bypass
     the grid (`skip_fast`) and are coalesced into full 32-point leaves in the global tree so
     `urban` background queries never scan chains of 1-point leaves.
2. **Cache-Line-Aligned Hot Leaves (`HotLeaf`, 256 B = 2 Apple M4 cache lines)**:
   - Up to 32 points stored as `uint16_t qx[32], qy[32], qz[32]` relative to `double lo[3]`
     with exact measured Euclidean quantization error `h_bound` per leaf.
   - Separate `leaf_ids` (4 B/pt, prefetched on leaf 1) and cold `leaf_orig` (4 B/pt, touched
     only on rare interval overlaps). Caller `const Point* points` is never mutated.
3. **Zero-`sqrt` AM-GM Error Model & Register-Resident Top-10**:
   - Using the AM-GM identity `2·d·H <= c·d^2 + H^2/c` (`c = 2.1e-4`), squared-distance bounds
     and leaf thresholds need **zero `sqrt` calls** anywhere in the hot path.
   - Top-10 candidates are packed into `uint64_t` keys `(f32_bits(d2) << 32) | pt_idx`,
     sorted at exit by a branchless 29-comparator sorting network (`sort10_u64`).
   - If the top-10 set is proven below `min_evicted_d2` but two internal elements overlap,
     only those 10 points are re-ranked with exact `api.h` `dist2` (no tree rescan). Only
     boundary ties/overlaps (e.g., identical duplicates) invoke the `[[gnu::noinline]]` exact
     tree fallback (`nearest_exact_fallback`).
4. **Top-Down 8-Way Sliding-Midpoint Fallback Tree (`Node8`, 256 B)**:
   - Built over leaves using sliding-midpoint splits on the widest axis (clamped to `>= n/16`
     to bound depth).
   - Traversal keeps `lb0, lb1` in NEON registers and clears visited lanes via `vbslq_f32`
     (eliminating scalar-to-SIMD store-to-load stalls).

## Controlled Comparison Evidence

Measured on Apple M4 (macOS arm64, `clang++ 21 -O3 -mcpu=native -std=c++20 -ffp-contract=off`)
using `arena/gen2/run.sh` with paired nanoflann controls (`nano8`, `nano16`, `nano32`,
`nano64`), 2,000 warmup + 10,000 timed queries per distribution. All 10,000 answers per
shape plus `edges()` (ties, duplicates, IDs `0` and `UINT32_MAX`, poles, seams) passed
exact verification.

### Fresh Seed `1337` (Paired Controls)

| Shape | N | Best nanoflann (p50 / p99 / mean ns) | `simd-neon` (p50 / p99 / mean ns) | Speedup (p50 / p99 / mean) | Build ms (`simd-neon` vs best NF) |
|---|---:|---:|---:|---:|---:|
| `sphere` | 100k | 708 / 1250 / 733 | **250 / 625 / 279** | **2.83× / 2.00× / 2.63×** | **3.3 ms** vs 9.9 ms |
| `urban` | 100k | 834 / 1459 / 857 | **334 / 1458 / 397** | **2.50× / 1.00× / 2.16×** | **5.4 ms** vs 12.7 ms |
| `roads` | 100k | 542 / 958 / 502 | **208 / 625 / 208** | **2.61× / 1.53× / 2.42×** | **4.8 ms** vs 9.8 ms |
| `sphere` | 1M | 1667 / 3083 / 1819 | **500 / 1333 / 419** | **3.33× / 2.31× / 4.34×** | **39.2 ms** vs 170.5 ms |
| `urban` | 1M | 1917 / 3459 / 1922 | **708 / 2500 / 726** | **2.71× / 1.38× / 2.65×** | **65.0 ms** vs 199.6 ms |
| `roads` | 1M | 1209 / 2042 / 1180 | **417 / 959 / 349** | **2.90× / 2.13× / 3.38×** | **54.7 ms** vs 149.0 ms |

### Development Seed `42` (Paired Controls)

| Shape | N | Best nanoflann (p50 / p99 / mean ns) | `simd-neon` (p50 / p99 / mean ns) | Speedup (p50 / p99 / mean) | Build ms |
|---|---:|---:|---:|---:|---:|
| `sphere` | 100k | 708 / 1292 / 740 | **250 / 584 / 277** | **2.83× / 2.21× / 2.67×** | 3.3 ms |
| `urban` | 100k | 792 / 1292 / 830 | **333 / 1208 / 361** | **2.38× / 1.07× / 2.30×** | 5.2 ms |
| `roads` | 100k | 500 / 750 / 493 | **167 / 417 / 202** | **2.99× / 1.80× / 2.44×** | 4.7 ms |
| `sphere` | 1M | 1542 / 2833 / 1583 | **500 / 1625 / 375** | **3.08× / 1.74× / 4.22×** | 45.6 ms |
| `urban` | 1M | 1625 / 2834 / 1731 | **625 / 2583 / 592** | **2.60× / 1.10× / 2.92×** | 62.3 ms |
| `roads` | 1M | 1042 / 1750 / 910 | **334 / 792 / 225** | **3.12× / 2.21× / 4.05×** | 52.1 ms |

### Controlled Progression (100k `sphere` / `roads` mean ns)

- Pure 8-way `u16` tree (power-of-2 median splits, `nextafterf`, `sqrt` per candidate): ~983 ns / ~1318 ns
- Removing `nextafterf` + direct exact `double` SoA leaf: ~673 ns / ~957 ns
- Zero-`sqrt` AM-GM + `uint64_t` top-10 + register `Node8` (pure tree): ~347 ns / ~662 ns
- + Sliding-midpoint splits + 2-level `CubeGrid`/`SubGrid` + border NEON AABB pruning: **~277 ns / ~202 ns**

## Memory & Build Cost

Exact heap allocations measured via `malloc_size` + struct sizes (target: `< 128` extra B/pt,
`< 30s` build at 1M):

| Shape | N | `HotLeaf` B/pt | `ids+orig` B/pt | `Node8` B/pt | `Grid+Border+SG` B/pt | **Extra B/pt** | **Total (+32 B retained)** | Build ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `sphere` | 100k | 13.3 | 8.0 | 6.6 | 1.9 | **29.8** | **61.8** | 3.3 |
| `urban` | 100k | 19.0 | 8.0 | 12.6 | 2.1 | **41.8** | **73.8** | 5.4 |
| `roads` | 100k | 11.9 | 8.0 | 11.3 | 2.2 | **33.5** | **65.5** | 4.8 |
| `sphere` | 1M | 13.5 | 8.0 | 7.4 | 0.9 | **29.7** | **61.7** | 39.2 |
| `urban` | 1M | 19.2 | 8.0 | 12.5 | 1.1 | **40.9** | **72.9** | 65.0 |
| `roads` | 1M | 12.1 | 8.0 | 12.4 | 1.1 | **33.6** | **65.6** | 54.7 |

## Tradeoffs, Limits, and Worst Cases

- **Below the 10× target**: `simd-neon` achieves **2.4×–3.3× at p50**, **1.0×–2.3× at p99**,
  and **2.2×–4.3× mean** (and **3×–4× faster build**) across all 6 workloads, but does not
  reach 10×. At 1M, reaching ~150 ns p50 / ~260 ns p99 requires touching fewer than ~3 cache
  lines in SLC/L2 and eliminating `u16` unpack + multi-cell neighbor scans on `sphere` and
  background-query tree fallback on `urban`.
- **Worst case — massive exact duplicates**: If `m >> 10` points share identical coordinates
  (or fall within `2.1e-4` relative `d2` of the 10th-nearest point), `nearest_exact_fallback`
  rescans all leaves within `tau` in exact `double` to guarantee `(dist2, id)` tie-breaking,
  scaling linearly with `m`.
- **Worst case — `urban` p99 (10% sparse background)**: Queries in the 10% sparse background
  skip the grid and traverse `global_root`, which still touches ~6–10 cache lines at p99
  (~1.4–2.5 µs vs ~0.3–0.7 µs inside cities).
- **Platform**: Uses `<arm_neon.h>` intrinsics (Apple Silicon / ARM64). An x86-64 port would
  replace the NEON helpers with AVX2/SSE4 equivalents.

## Supporting Attribute / Token Filters

The architecture extends cleanly to filtered nearest-10 queries (like Gen 1's token filter)
without changing the hot leaf geometry:

1. **Common tokens (slot-based, like `hardware-opus`)**: Group points inside each `HotLeaf`
   by top-8 token slots and store an 8-byte `ends[8]` slice table per leaf plus a 1-byte
   bitmask per child in `Node8` and per `GridCell`. Filtered scans simply narrow `valid` to
   the slot's bit range `((1u << to) - 1) ^ ((1u << from) - 1)` inside the exact same NEON
   kernel, and `GridCell` / `Node8` skip subtrees lacking the token bit.
2. **Rare / mid-frequency tokens**: Store a compact posting list of leaf/point references for
   tokens with `<= 64` rows, or a dedicated small `Node8` + `HotLeaf` index for mid-frequency
   tokens (at ~20–30 B per posting), keeping unfiltered queries untouched.

## Independent verification, seed 81073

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
