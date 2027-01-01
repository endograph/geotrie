# point-neon (Generation 3 · Point Track)

An independent exact nearest-10 spherical point index built for Apple Silicon
(arm64 NEON + PMULL), challenging `atlas-opus` via **compact 20-bit packed SIMD
candidate records**, **128-byte cache-line discipline**, **per-face 1-hop root
tries**, **split locate + early prefetch**, and **vectorized build/fallback
paths**.

## Summary of Results

- **Exactness**: 100% exact `(dist2, id)` ordering verified across **133,664**
  adversarial queries (`69,732` optimized + `63,932` ASan/UBSan), all 4 SIMD
  sorting networks (`400,000` random trials), and all public driver runs at 100k
  and 1M with **0 mismatches**.
- **Vs. Atlas Opus (1M head-to-head interleaved A/B, seed 42)**: `point-neon`
  uses **7.0–7.5% less arena memory** (`-3.8` to `-4.0 MB` at 1M), resolves
  **100% of uniform sphere queries in 1 trie hop**, eliminates `EXACT` cells on
  1M sphere (`0` vs `22`), and beats `atlas-opus` on **1M sphere p99 (+11%)**,
  **1M urban p50 (+25%)**, **1M roads p99 (+20%)**, and **warm mean on all three
  workloads**.
- **Vs. nanoflann (1M public driver, seeds 42 / 81073)**:
  - **Urban 1M**: `10.23× / 9.73×` p50, `9.14× / 7.45×` p99, **`21.23× / 21.32×` replay mean** (`76.2 / 74.4 ns`).
  - **Sphere 1M**: `9.23× / 8.78×` p50, `7.45× / 8.01×` p99, **`21.39× / 20.42×` replay mean** (`69.0 / 68.4 ns`).
  - **Roads 1M**: `8.00× / 5.99×` p50, `4.99× / 4.33×` p99, `11.89× / 9.79×` replay mean (`75.5 / 86.9 ns`).
  - **Honest status**: 1M p50 clears 10× on urban (seed 42) and replay mean exceeds
    20× on sphere and urban, but first-pass p50/p99 on 1M does **not** yet
    clear 10× simultaneously across all three shapes. The driver warms up with
    2,000 queries before collecting the percentiles.

## Reproduce

From the repository root on Apple arm64:

```sh
# Official Generation 3 point-track driver (100k and 1M)
sh arena/gen3/run.sh point-neon 100000 42
sh arena/gen3/run.sh point-neon 1000000 42
sh arena/gen3/run.sh point-neon 1000000 81073

# Adversarial exactness suite (optimized + ASan/UBSan)
sh gen3/point-neon/test.sh

# Head-to-head interleaved A/B benchmark vs atlas-opus and nanoflann
clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off -Iarena/gen2 -Igen3/point-neon \
    gen3/point-neon/bench_ab.cpp arena/gen2/control.cpp -o gen3/point-neon/scratch/bench_ab
PNEON_STATS=1 ATLAS_STATS=1 ./gen3/point-neon/scratch/bench_ab 1000000 42
```

## Architecture & Key Changes Over Atlas Opus

Files in `gen3/point-neon/`:
- `geom.h`: Shared cube-face Morton addressing, cell rectangles, and gnomonic
  convex-cone corners.
- `networks.h`: Verified optimal NEON sorting networks (`smallest12<R>` for
  `R = 4, 8, 12, 16`).
- `index.h`: Compact 20-bit SIMD records, per-face level-compressed trie,
  query kernels, and NEON-vectorized builder.
- `entry.cpp`: C ABI (`build`, `nearest`, `destroy`) matching `arena/gen2/api.h`.
- `test.cpp`, `test.sh`: Adversarial exactness + ASan/UBSan test suite.
- `bench_ab.cpp`: Interleaved A/B benchmark harness against `atlas-opus` and
  `nanoflann`.

### 1. Compact 20-Bit Packed Candidate Records (5 Cache Lines Max)
In `atlas-opus`, the dominant error source in `fast()` is float32 query rounding
(`2^-22` at `maxOffset = 4`), not 24-bit coordinate quantization (`2^-25`).
`point-neon` packs 4 × 20-bit unsigned coordinates into 10 bytes per axis
(**5 bytes/candidate** instead of 6) and shrinks the record header from 24 bytes
to **20 bytes** (packing the power-of-two width exponent `k` into `meta` and
reconstructing `inverse` and `width` via IEEE-754 exponent bit shifts without
FP division):
- **Mean 51-candidate record**: `20 + 5×52 + 4×51 = 484 B <= 512 B` (**4 M4 cache lines**, vs. 5–6 in `atlas-opus`).
- **Max 64-candidate record**: `20 + 5×64 + 4×64 = 596 B <= 640 B` (**5 M4 cache lines**, never 6).
- **128-byte straddle avoidance**: the arena allocator nudges records to a 128B
  boundary whenever doing so eliminates an extra cache line for `<= 64 B` of
  padding.
- **Certificate**: 20-bit quantization (`<= 2^-21` per axis) gives root-space
  error `delta < 2^-20.2`, so `kErrLinear = 2^-18` (`kErrRel = 1.5 × 2^-17`).
  The `careful()` fallback rate remains `0.14%` (sphere), `0.22%` (urban), and
  `0.34%` (roads) — well below the 1% tail threshold.

### 2. Per-Face Root Trie (1-Hop Uniform Lookup)
Instead of a single global root depth across all 6 cube faces, `point-neon`
stores `faceBase[6]` and `faceShift[6]` (`32 B` total) and sizes each face's
root table independently up to `2^15` entries:
- Empty faces (e.g., 5 of 6 faces on `roads`) cost only 8 bytes.
- On 1M `sphere`, **10,000 / 10,000 queries (100%)** resolve in **1 single trie
  load** (`0.8 B/pt` trie), removing one dependent L2 load from the critical path
  before the record DRAM fetch begins.

### 3. Split Locate + Early Prefetch & Zero-Stall Lane Gather
- `locateKey(q)` computes the cube face and Morton key via PMULL carryless
  squaring *without* waiting for the stereographic `vdivq_f64`. `find()` runs
  immediately and issues exact tier-sized prefetches (3 lines for `LEAF_FAST32`,
  5 lines for `LEAF_FAST64`) before `locateST(lk)` computes `ab / (1 + m)`.
- Candidate IDs are gathered via direct 64-bit lane extraction
  (`vgetq_lane_u64` + shift), eliminating the 128-bit-store to 32-bit-load
  forwarding stall present when spilling indices through the stack.
- `nearest()` is marked `[[clang::no_stack_protector]]` to avoid per-query stack
  canary overhead.

### 4. Corner-Covering Width Expansion & Vectorized Build / Fallback
- `leafFast()` expands `width` to cover `cornerSpan / kMaxOffset` when needed
  (subject to `width <= kMaxWidth` and probe validation), reducing `EXACT` cells
  on 1M sphere from 22 to 0–1.
- `exact()` vectorizes double-precision `dist2` with NEON `float64x2_t` (using
  exact `(dx*dx + dy*dy) + dz*dz` under `-ffp-contract=off`).
- `Builder::reduce()` vectorizes all 4 corner distance computations per
  candidate with NEON `float64x2_t`, reducing 1M build time.

## Controlled Comparison & Evidence

### Public Driver (`arena/gen3/run.sh point-neon`, Apple M4)

| Workload | Seed | Build (s) | Extra B/pt (+32B input) | p50 ns (ratio) | p99 ns (ratio) | Replay mean ns (ratio) |
|---|---:|---:|---:|---:|---:|---:|
| sphere 100k | 42 | 0.96 | 56.4 (88.4) | 42 (16.86×) | 167 (7.49×) | 58.5 (12.29×) |
| urban 100k | 42 | 1.93 | 96.7 (128.7) | 42 (19.83×) | 209 (6.38×) | 70.5 (11.89×) |
| roads 100k | 42 | 1.56 | 88.7 (120.7) | 42 (11.90×) | 125 (6.00×) | 66.5 (7.48×) |
| sphere 1M | 42 | 10.24 | 55.9 (87.9) | 167 (9.23×) | 375 (7.45×) | 69.0 (21.39×) |
| urban 1M | 42 | 14.04 | 72.5 (104.5) | **167 (10.23×)** | 333 (9.14×) | 76.2 (21.23×) |
| roads 1M | 42 | 10.58 | 76.1 (108.1) | 125 (8.00×) | 334 (4.99×) | 75.5 (11.89×) |
| sphere 1M | 81073 | 9.33 | 55.9 (87.9) | 166 (8.78×) | 333 (8.01×) | 68.4 (20.42×) |
| urban 1M | 81073 | 13.42 | 72.3 (104.3) | 167 (9.73×) | 375 (7.45×) | 74.4 (21.32×) |
| roads 1M | 81073 | 10.63 | 76.1 (108.1) | 167 (5.99×) | 375 (4.33×) | 86.9 (9.79×) |

All memory totals stay well under the 128 extra B/pt budget (55.9–76.1 B/pt at
1M) and all 1M builds stay well under 30 s (9.3–14.0 s).

### Head-to-Head Interleaved A/B vs. Atlas Opus (1M, Seed 42, Same Process)

Interleaved blocks of 250 queries across `point-neon`, `atlas-opus`, and
`nanoflann` (leaf=16) on identical points and queries (engines evict each
other's caches, so absolute ns are higher than standalone runs):

| Shape (1M) | Engine | Build (s) | Mem B/pt (arena) | p50 ns | p99 ns | Warm mean ns |
|---|---|---:|---:|---:|---:|---:|
| sphere | **point-neon** | 11.54 | **55.9 (46.7)** | 209 | **375** | **191.2** |
| sphere | atlas-opus | 9.94 | 59.4 (50.5) | 209 | 416 | 198.8 |
| urban | **point-neon** | 14.28 | **72.5 (48.7)** | **167** | 334 | **178.8** |
| urban | atlas-opus | 14.22 | 74.6 (52.6) | 208 | 334 | 184.1 |
| roads | **point-neon** | **13.16** | **76.1 (53.4)** | **208** | **417** | **188.5** |
| roads | atlas-opus | 14.56 | 80.9 (57.4) | 209 | 500 | 202.4 |

### What We Tested and Rejected (Ablations)

1. **15-bit integer tangent-plane kernel (`vabdq_u16`/`vmull_u16`) + 4-bit inline refinement**:
   Eliminated `vdivq_f32` and curvature bias array, achieving 1 NEON op/candidate
   in the inner loop, but ignoring `O(w^2)` spherical curvature at 100k sphere
   triggered inline refinement on 37.2% of queries (and 22% on roads), hurting
   both warm mean and p99.
2. **Two-shell split records (inner 32 + outer 32) with 3D triangle-inequality early exit**:
   Successfully skipped the outer 2 cache lines on 48.7% (sphere), 49.5% (urban),
   and 32.5% (roads) of queries, but a ~50/50 unpredictable branch plus a serial
   second DRAM fetch whenever the outer shell was needed degraded p99 (+125 ns on
   sphere) compared to a straight-line 5-cache-line prefetch.
3. **4-way size-tiered dispatch (`F16/F32/F48/F64`) & `vrecpeq` + 2 NR steps**:
   On sphere (27% `F48`, 73% `F64`), the `F48/F64` branch mispredicted ~39% of
   the time, and 2 serial NR steps were ~3 ns slower than pipelined `vdivq_f32`
   on M4. Keeping only `LEAF_FAST32` (<1% on 1M) and `LEAF_FAST64` (>99%) gave
   >99% branch predictability.
4. **Capping `PNEON_MAX_LIST = 60`**:
   Forced 23–44% more cell splits on urban/roads, increasing arena size by
   6–18 B/pt and slowing builds by 30%. Keeping `kMaxList = 64` with 20-bit
   packing achieved the same 5-cache-line cap without extra splits.

## Sharing Data & Machinery With the Region Track

`point-neon` is structured so its addressing and directory layer can be shared
directly with the Generation 3 Region track:

1. **Unified Hierarchical Cell Token (`geom.h`)**:
   Every cell in `point-neon` is a `(face, depth, key)` Morton prefix (`Cell`).
   For the Region track's local Cartesian frame `[-1000000, 1000000]`, the same
   bit-interleaved Morton prefix machinery (`pmull` carryless squaring on 2D
   integer coordinates, plus an optional time/z interval tag) produces identical
   prefix keys; on a sphere, both tracks share `locateKey()` and `cellCorners()`
   directly.
2. **Shared Level-Compressed Prefix Trie Directory**:
   `Index::trie` maps any Morton prefix to a 32-bit tagged leaf descriptor
   `(LeafKind, offset16)`. A unified spatial store can point a single trie leaf
   to *both* a point-track candidate record (for nearest-k queries) and a
   region-track posting list (object IDs + tight 4D bounding boxes intersecting
   that cell) via adjacent arena blocks or a shared leaf header, so point and
   region queries reuse one directory in L2 cache.
3. **Shared Two-Stage Exact Refinement Pattern**:
   Both tracks use compact quantized/conservative cell summaries to prune the
   common path in SIMD and fall back to exact arithmetic (double `dist2` here;
   exact integer cross-products / segment-box tests in the region track) only on
   boundary or ambiguous cases.

## Limitations & Tradeoffs

- **Cache hypothesis at 1M**. The sphere candidate arena occupies about 47 MB.
  Memory stalls could explain some of the gap between the first pass and
  replay. The benchmark changes both query reuse and timing granularity.
  It does not measure cache misses or isolate DRAM latency.
- **Static & fixed `k = 10`**: Inserts/deletes require rebuilding affected cell
  records or merging a small dynamic side buffer. Smaller `k` works as-is;
  larger `k` requires rebuilding.
- **Build cost**: 9.3–14.0 s at 1M (~60–80× slower than nanoflann's ~0.18 s).
- **Platform**: Requires arm64 NEON + PMULL, little-endian.
- **Filters**: Unfiltered candidate sets cannot directly certify arbitrary
  predicates; high-frequency filter tags can use dedicated atlases, while
  selective filters can mask candidate slots and fall back to a filtered tree
  when fewer than 10 matching candidates lie within the cell's certified radius.
