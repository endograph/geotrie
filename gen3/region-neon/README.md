# region-neon (Generation 3 · Region Track)

An independent, persistent, single-file 4D spatial-temporal index supporting all five
geometry kinds (`P` point, `L` polyline, `G` simple filled polygon, `V` 3D box, `T`
piecewise-linear trajectory) with **packed multidimensional bounds**, **ARM64 NEON SIMD**
filtering, and **100% exact `int64_t` geometric refinement**.

## Reproduction

From the repository root (tested on Apple M4, macOS arm64, `clang++ -O3 -mcpu=native -std=c++20`):

```sh
# 1. Official judge (1k, 10k, 100k objects)
python3 arena/gen3/judge.py region-neon --n 1000 --seed 42
python3 arena/gen3/judge.py region-neon --n 10000 --seed 1337
python3 arena/gen3/judge.py region-neon --n 100000 --seed 7

# 2. Standalone CLI build & query
cd gen3/region-neon
./prepare
./run build /abs/path/to/input.txt /abs/path/to/index.bin
./run query /abs/path/to/index.bin < /abs/path/to/queries.txt

# 3. Adversarial correctness tests (ASan + UBSan and scalar fallback)
clang++ -O2 -mcpu=native -std=c++20 -Wall -Wextra -fsanitize=address,undefined test.cpp -o test_asan && ./test_asan
clang++ -O3 -mcpu=native -std=c++20 -Wall -Wextra -DREGION_NEON_SCALAR test.cpp -o test_scalar && ./test_scalar
rm -f test_asan test_scalar

# 4. Controlled comparison (NEON vs Scalar vs Prefix-Cover-4 vs Prefix-LCA-1 vs Linear)
clang++ -O3 -mcpu=native -std=c++20 -Wall -Wextra bench.cpp -o bench_neon && ./bench_neon
clang++ -O3 -mcpu=native -std=c++20 -Wall -Wextra -DREGION_NEON_SCALAR bench.cpp -o bench_scalar && ./bench_scalar
rm -f bench_neon bench_scalar
```

## Architecture & Design

### 1. Unified 4D Packed-Bounds 8-Way Tree (`Node8` + `LeafBlock16`)

Every object is represented in a common 4D closed-interval coordinate space
`(x, y, z, t)` with `int32_t` bounds:
- `P (x, y)`: `[x, x] × [y, y] × [0, 0] × [-INF_T, +INF_T]`
- `L` (polyline): `[xlo, xhi] × [ylo, yhi] × [0, 0] × [-INF_T, +INF_T]`
- `G` (polygon): `[xlo, xhi] × [ylo, yhi] × [0, 0] × [-INF_T, +INF_T]`
- `V` (3D box): `[xlo, xhi] × [ylo, yhi] × [zlo, zhi] × [-INF_T, +INF_T]`
- `T` (trajectory): `[xlo, xhi] × [ylo, yhi] × [0, 0] × [t_start, t_end]`

where `INF_TIME = 1000001` (strictly outside the `[-1000000, 1000000]` domain).

- **Chunking long `L` and `T` objects**: Polylines and trajectories with more than 16
  segments are split into contiguous 16-segment chunks sharing the same raw vertex buffer
  in the cold geometry pool (zero vertex duplication). Each chunk gets its own tight
  `(x, y)` or `(x, y, t)` AABB, preventing long diagonal tracks from polluting the whole
  tree. A 2 KB L1-resident epoch-stamped `seen` cache skips redundant refinement when
  multiple chunks of the same object overlap a large query, followed by `sort + unique`.
- **Parent-relative 4D Binned SAH Builder (`build_binary` → `collapse_to_node8`)**:
  A top-down 12-bin SAH binary BVH evaluates splits across all 4 axes `(x, y, z, t)` using
  parent-relative normalized extents `∏_a ((child_span[a] / parent_span[a]) + 0.02)` over
  axes with non-zero parent span. This is scale-invariant from 1-unit micro-clusters to
  full-domain objects, naturally separates `z = 0` planes from `z != 0` volumes, isolates
  finite-time trajectories from all-time objects, and keeps giant polygons out of dense
  point clusters. The binary tree is collapsed top-down into 8-way `Node8` nodes.
- **Cache-line-aligned SoA layout & ARM64 NEON SIMD**:
  - `Node8` (288 bytes): `xlo[8], xhi[8], ylo[8], yhi[8]` sit in the first 128 bytes
    (1 Apple M4 cache line), `zlo[8], zhi[8], tlo[8], thi[8]` in the second 128 bytes,
    followed by `child[8]` (32 bytes). Empty lanes hold `[INT32_MAX, INT32_MIN]` sentinels
    so SIMD never matches them. Traversal tests X/Y across all 8 children first in NEON;
    only when at least one lane passes X/Y does it load Z/T.
  - `LeafBlock16` (704 bytes = 44 B/primitive): 16 primitives in SoA `int32_t` bounds plus
    `id[16]` and `geom[16]`. `geom[i] == 0` marks `P` and `V` entries whose 4D AABB **is**
    their exact geometry — they emit hits directly with **zero cold memory access**.
- **Zero-copy persistent single-file format**:
  `build` writes a single 128-byte-aligned binary file (`IndexHeader` + `Node8[]` +
  `LeafBlock16[]` + raw `int32_t` `geom_pool[]`). `query` `mmap`s the file read-only with
  zero deserialization and flushes one ASCII line per query on `stdout`.

### 2. Exact `int64_t` Geometric Refinement (`geom.hpp`)

All coordinates lie in `[-1000000, 1000000]`, so coordinate differences fit in `[-2e6, 2e6]`
and all exact rational cross-products fit in `[0, 4e12] << INT64_MAX` (zero floating point,
zero division, zero overflow):

- **`P` and `V`**: Exact by 4D AABB test alone.
- **`L` (polyline)**: Exact 2D Liang-Barsky segment-vs-closed-rectangle test per segment.
  Clamping parameter intervals `[nx_lo/Dx, nx_hi/Dx]` and `[ny_lo/Dy, ny_hi/Dy]` to `[0, 1]`
  reduces intersection to `nx_lo * Dy <= ny_hi * Dx && ny_lo * Dx <= nx_hi * Dy`.
- **`G` (simple filled polygon, either winding)**: Single pass over all edges (including the
  implicit closing edge): if any edge intersects the closed query rectangle, return `true`;
  simultaneously accumulate exact integer ray-casting parity from the query corner
  `(q.xlo, q.ylo)`. Because a closed connected rectangle disjoint from `∂G` lies either
  wholly inside or wholly outside `G`, the corner parity decides containment exactly.
- **`T` (trajectory, strictly increasing `t`, no extrapolation)**: Binary search on `t` when
  `count > 16`, then exact 3D `(x, y, t)` segment-vs-box Liang-Barsky. By 1D Helly's
  theorem, three non-empty closed intervals `I_t, I_x, I_y ⊆ [0, 1]` share a common point
  `u` iff all three pairs intersect — checked via 6 `int64_t` cross-multiplications, handling
  fractional-coordinate crossings and instantaneous (`tlo == thi`) queries exactly.

## Controlled Comparison: Packed 4D Bounds vs Prefix-Based Indexing

To test whether a hierarchical address (prefix) can index all five kinds and compare against
packed multidimensional bounds, `bench.cpp` runs all five engines on identical datasets,
queries, and exact refinement (`geom.hpp`), verifying identical hit checksums:

- **`packed-bvh8-neon`**: Primary engine (4D SAH BVH8 + ARM64 NEON SIMD).
- **`packed-bvh8-scalar`**: Identical BVH8 compiled with `-DREGION_NEON_SCALAR` (isolates SIMD).
- **`prefix-cover-4`**: 2D Morton quadtree (depth 0..21) placing each primitive into the
  1–4 cells covering its AABB at the finest depth with `cell_side >= max(dx, dy)`.
- **`prefix-lca-1`**: 2D Morton quadtree placing each primitive into its single deepest
  enclosing LCA cell (zero duplication, vulnerable to origin/seam crossings).
- **`linear-scan`**: Flat array of 4D AABBs + exact refinement.

Measured on Apple M4 (`clang++ -O3 -mcpu=native -std=c++20`, 2,000 timed queries after
200 warmup queries for indexed engines). In this original run, the 100K linear scans used only
the first 200 queries and all scans used 10 warmups. The [paired rerun](../../arena/gen3/results/region-neon.txt)
uses the same 200 warmups and 2,000 timed queries for every engine.

| Workload (N, prims) | Engine | Build ms | p50 µs | p99 µs | Mean µs | Size KB | vs `packed-bvh8-neon` (p50 / mean) |
|---|---|---:|---:|---:|---:|---:|---:|
| `mixed_10k` (10k, 10k) | **`packed-bvh8-neon`** | 2.47 | **0.08** | **0.50** | **0.13** | 990.7 | **1.00× / 1.00×** |
| | `packed-bvh8-scalar` | 2.23 | 0.17 | 0.67 | 0.21 | 990.7 | 2.1× / 1.6× slower |
| | `prefix-cover-4` | 0.74 | 0.75 | 2.12 | 0.84 | 1,284.7 | 9.0× / 6.6× slower |
| | `prefix-lca-1` | 0.34 | 1.00 | 2.12 | 1.07 | 1,054.7 | 12.1× / 8.4× slower |
| | `linear-scan` | 0.06 | 18.96 | 56.62 | 19.92 | 898.4 | 228× / 157× slower |
| `mixed_100k` (100k, 100k) | **`packed-bvh8-neon`** | 30.55 | **0.33** | **3.12** | **0.71** | 10,154.4 | **1.00× / 1.00×** |
| | `packed-bvh8-scalar` | 29.55 | 0.50 | 4.33 | 1.05 | 10,154.4 | 1.5× / 1.5× slower |
| | `prefix-cover-4` | 8.34 | 2.88 | 11.50 | 3.65 | 12,843.0 | 8.6× / 5.2× slower |
| | `prefix-lca-1` | 3.85 | 7.04 | 14.83 | 7.57 | 10,546.9 | 21.2× / 10.7× slower |
| | `linear-scan` | 0.63 | 204.71 | 310.17 | 194.50 | 8,984.4 | 615× / 275× slower |
| `urban_100k` (100k, 104k) | **`packed-bvh8-neon`** | 33.91 | **0.33** | **40.71** | **2.90** | 10,983.4 | **1.00× / 1.00×** |
| | `packed-bvh8-scalar` | 40.98 | 0.54 | 42.50 | 3.28 | 10,983.4 | 1.6× / 1.1× slower |
| | `prefix-cover-4` | 9.13 | 4.21 | 174.17 | 20.01 | 14,201.3 | 12.6× / 6.9× slower |
| | `prefix-lca-1` | 4.07 | 4.38 | 94.88 | 13.00 | 11,707.0 | 13.1× / 4.5× slower |
| | `linear-scan` | 0.53 | 188.00 | 344.21 | 190.67 | 10,082.0 | 563× / 65.8× slower |
| `spacetime_3d_100k` (100k, 100k) | **`packed-bvh8-neon`** | 26.89 | **0.42** | **8.25** | **1.59** | 10,468.6 | **1.00× / 1.00×** |
| | `packed-bvh8-scalar` | 26.40 | 0.67 | 10.21 | 2.16 | 10,468.6 | 1.6× / 1.4× slower |
| | `prefix-cover-4` | 8.85 | 26.08 | 79.79 | 31.07 | 14,034.6 | 62.6× / 19.5× slower |
| | `prefix-lca-1` | 3.21 | 22.96 | 50.62 | 24.99 | 11,093.8 | 55.1× / 15.7× slower |
| | `linear-scan` | 0.28 | 216.00 | 368.58 | 219.69 | 9,531.2 | 518× / 138× slower |

### Key Conclusions on Prefix vs Packed Multidimensional Bounds

1. **Can a hierarchical address index all 5 kinds?** Yes, with exact refinement it is
   correct and 3–4× faster to build than a 4D SAH BVH. However, it loses badly at query
   time (**8.6×–62.6× slower p50**) and takes **21–34% more memory** (for 4-cell covers)
   for three structural reasons:
   - **Mixed dimensionality (`z` and `t`)**: A 2D prefix cannot prune on `z` or `t`
     (`spacetime_3d_100k`: 62.6× slower p50). Extending to a 4D Morton prefix fails worse:
     all-time objects (`P, L, G, V`) span the entire `t` axis and collapse to depth 0!
   - **Seam / origin crossings**: Single-LCA prefixes (`prefix-lca-1`) push any object
     straddling `x = 0` or `y = 0` to the root, causing 2.5× worse p50 on `mixed_100k`.
     4-cell covers fix seam collapse at the cost of ~2–3× posting duplication and multi-level
     binary-search probes.
   - **Cache & SIMD efficiency**: Prefix queries probe up to 22 depth levels via pointer-chasing
     binary searches and scalar candidate checks, whereas `Node8` + `LeafBlock16` tests 8
     children or 16 primitives in 2–4 contiguous cache lines with branchless NEON.
2. **SIMD ablation**: Replacing NEON with scalar loops on the exact same BVH8 tree slows
   p50 by **1.5×–2.1×** across all workloads.

## Memory & Build Costs

End-to-end `judge.py` runs (including process spawn, ASCII parsing, 4D SAH build, and disk write):

| Dataset | Objects | Index File Size | Bytes / Object (incl. raw geometry) | End-to-End Build |
|---|---:|---:|---:|---:|
| `judge.py --n 1000` | 1,000 | 93.7 KB | 93.7 B | 0.11 s (cold compile) |
| `judge.py --n 10000` | 10,000 | 982.7 KB | 98.3 B | 18.1 ms |
| `judge.py --n 100000` | 100,000 | 9.78 MB | 97.8 B | 36.6 ms |

Per-primitive structural overhead (excluding raw `int32_t` vertices in `geom_pool`):
- `LeafBlock16`: `704 B / ~12 avg fill ≈ 58 B/primitive`
- `Node8`: `288 B / ~7 avg fanout / 12 ≈ 3.5 B/primitive`
- Total index overhead over unindexed raw data (`linear-scan` in `bench.cpp`): **~10–13%**.

## Sharing Machinery with the Point Track

`region-neon` shares the same core hardware-oriented primitives as Generation 2's `simd-neon`
and Generation 3's point track:
1. **8-way SoA `Node8` SIMD kernel**: Identical 8-lane NEON structure (`xlo/xhi/ylo/yhi`
   in cache line 0) — the point track computes squared distance lower bounds to 8 boxes, while
   the region track computes 8-lane closed-box overlap masks.
2. **Hot/cold separation**: `P` and `V` resolve entirely inside hot `LeafBlock16` cache lines;
   variable-length `L/G/T` vertex pools live in a cold section touched only on AABB hits.
3. **Single `mmap`-able artifact**: A unified geotrie2 file can store a shared `Node8` spine
   over points and regions, with point leaves (`HotLeaf` quantized coordinates) and region
   leaves (`LeafBlock16` + cold geometry pool) addressed by the same 32-bit tagged child
   reference (`LEAF_FLAG` / leaf-kind tag).

## Extending to a Later Spec (Sphere, Holes, Moving Objects)

1. **Sphere (global lat/lon / unit-sphere)**:
   - Store 3D unit-vector bounding boxes `[xlo, xhi] × [ylo, yhi] × [zlo, zhi]` (in fixed-point
     `int32_t` scaled by `2^30`, expanded outward by 1 ULP for soundness) directly inside the
     same `Node8` / `LeafBlock16` structure — no antimeridian or pole singularities!
   - Geodesic edges become great-circle arcs (planes through the origin); exact refinement tests
     arc–spherical-cap / arc–lat-lon-box intersection in exact `int128` / multi-precision cross
     products, with spherical winding number for polygon containment.
2. **Polygons with Holes**:
   - Store an outer ring + `h` hole rings contiguously in `geom_pool` (header word: ring count
     + per-ring vertex offsets).
   - Closed-rectangle vs polygon-with-holes intersection is still exact in one pass:
     (a) if any outer or hole edge intersects `R`, return `true` (since holes are open interiors
     and their boundaries belong to the closed polygon!);
     (b) otherwise `R` touches no boundary, so `R` intersects the polygon iff `(q.xlo, q.ylo)`
     is inside the outer ring AND outside every hole ring (same exact ray-cast parity!).
3. **Moving Objects (moving boxes/polygons, not just point trajectories)**:
   - A linearly translating box/polygon over `[t0, t1]` has a swept 4D AABB `[min(lo0, lo1),
     max(hi0, hi1)] × [t0, t1]` indexed in the exact same `Node8` / `LeafBlock16` (chunked
     into time slices for long paths).
   - Exact refinement tests whether there exists `t ∈ [q.tlo, q.thi] ∩ [t0, t1]` where the
     translated geometry `G(t)` intersects `Q_spatial`, equivalent to testing the static
     geometry `G(0)` against the Minkowski-swept query `Q_spatial - v·t` using exact rational
     separating-axis / Liang-Barsky intervals.

## Limitations & Worst Cases

- **Static index**: Updating or inserting objects requires rebuilding the file (37 ms for
  100k objects), or querying a small in-memory delta buffer and merging sorted IDs.
- **Large concave polygons**: Polygons are not decomposed into convex parts or edge-BVHs;
  a single huge 10,000-vertex polygon whose AABB covers the whole domain will run its
  single-pass edge scan on every query that overlaps its AABB. (Adding a per-polygon edge
  chunk index for `count > 64` would eliminate this.)
- **Output-sensitive large queries**: Queries that match a large fraction of the dataset
  (e.g., full-domain queries) are bounded by sorting and formatting the output ID list.
- **Platform**: Uses ARM64 `<arm_neon.h>` intrinsics on Apple Silicon; compiles cleanly on
  any other architecture via the built-in scalar fallback (`REGION_NEON_USE_SIMD == 0`).
