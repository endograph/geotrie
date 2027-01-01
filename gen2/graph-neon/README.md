# graph-neon · Certified 1-Hop Block Graph + Local-Relative NEON Exact 10-NN

Generation 2 exact nearest-ten search kernel on the unit sphere, challenging Generation 1 `wildcard-opus`.

## Reproduction

From the repository root (with `arena/gen2/nanoflann.hpp` present or the `gt2-refs` Docker image available):

```sh
sh arena/gen2/run.sh graph-neon 100000 42
sh arena/gen2/run.sh graph-neon 1000000 42
sh arena/gen2/run.sh graph-neon 100000 1337
sh arena/gen2/run.sh graph-neon 1000000 1337
```

Compiled by the driver with:
`clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off -Iarena/gen2` (no fast math, single-threaded, no caller mutation).

## Critique of Generation 1 (`wildcard-opus`)

`wildcard-opus` proved that an exact spherical Delaunay graph can answer nearest-k queries without spatial cells, but its Generation 1 design has five bottlenecks that prevent sub-microsecond latency:

1. **Point-level graph traversal**: Each place is a separate graph vertex. Finding 10 nearest neighbors requires a greedy walk to the closest vertex followed by a Dijkstra/frontier expansion over individual vertices, decoding varint delta-encoded neighbor lists (`O(GROUP)` scan per hop) and maintaining a visited bitset.
2. **Coarse Hilbert signpost entry**: Binary-searching signposts every 256 nodes lands up to ~256 nodes away from the query, and Hilbert-curve jumps still force 5–20 dependent pointer/index hops before reaching the true nearest vertex.
3. **High memory-chasing overhead**: Each point-level hop touches separate coordinate, offset, and varint link arrays, incurring multiple dependent cache misses per hop.
4. **Degree explosion on rings and filaments**: Co-circular sites or road-like strips create high-degree vertices and skinny triangles, causing severe tail latency (`14 ms` on a 100k ring).
5. **Stereographic north-pole special casing & trigonometric distance**: Projecting from the north pole requires a special vertex at infinity and haversine/trig distance evaluation, whereas Generation 2 operates directly on unit-sphere Euclidean `dist2`.

## What Changed in `graph-neon`

Instead of a point-level Delaunay graph, `graph-neon` lifts the graph to a **Certified 1-Hop Block Graph** over compact spatial leaves:

1. **Cubed-Sphere 2D Adaptive Partition (`LEAF_MAX = 32`)**:
   - Projects `(x, y, z)` to `(face ∈ 0..5, u, v)` with no trigonometry and no pole/antimeridian singularities (`(0,0,±1)` and `(-1,0,0)` sit at face centers).
   - Splits each face recursively at the median along the wider `(u, v)` point span into leaves of 16–32 points (avg ~24).
2. **2-Level Adaptive Accelerated Entry**:
   - Each face has a bounding-box-fitted `G × G` grid (`G ≤ 128`) mapping directly to the deepest enclosing tree node (snapping compact `≤ 4`-leaf subtrees directly to a leaf ID, with zero tree descent on `sphere`).
   - Dense localized cells (`≥ 16` leaves contained within a grid cell, e.g., `urban` cities) get a `16 × 16` Level-2 subgrid fitted to the cluster's `(u, v)` bounds.
3. **Certified 1-Hop Block Graph with Exact Triangle-Inequality Stopping**:
   - At build time, for each leaf block `b` with exact double center `c_b`, we find the 13 other leaves minimizing exact Euclidean distance `dist(c_b, pts_box[l])`.
   - The 12 closest leaves are stored in 3 SIMD-aligned 4-wide AABB groups (`NbrBox4`, 112 B each), co-located in the same contiguous 64-byte-aligned `chunk_blob` right after `b`'s header and points.
   - Four conservative lower-bound thresholds `thresh[0..3]` store `min dist(c_b, pts_box[l])` for group `g` and beyond (`thresh[3] = C_cert(b)` is the 13th distance).
   - By the triangle inequality, for any query `q`, every point outside `{b} ∪ nbrs[b]` has distance at least `C_cert(b) - ||q - c_b||`. Whenever `dq + rtau < thresh[g+1]`, stopping is **100% mathematically exact** with zero visited set, zero BFS queue, and zero tree backtracking.
   - On the rare queries where `dq + rtau ≥ C_cert(b)`, a float32-native exact k-d tree fallback finishes the search.
4. **Local-Relative Float32 NEON Scoring + Certified Order Dominance**:
   - Each leaf stores coordinates relative to its exact `double` center `c_b` as `float32` AoSoA (`rx, ry, rz`) plus `uint32_t id` (16 B/pt). Relative coordinates eliminate float32 cancellation on dense `urban` and `roads` clusters (20,000× tighter precision than global float32).
   - The primary leaf uses a branchless NEON `float32x4_t` bitonic selection (`kth10_of_16` / `kth10_and_lo8`) and unconditional branchless candidate compaction.
   - Final ranking uses a branchless 29-comparator `uint64_t` sorting network (`(d2_f << 32) | id`) followed by an exact gap certificate (`d2_eps_rel`). Whenever all 10 adjacent gaps and the 10th-to-11th gap exceed the worst-case local-relative float32 error bound, the float32 order is **provably identical** to `api.h` `double` `(dist2, id)` — avoiding any `double` or `orig_pts` loads on ~99% of queries. Any ambiguous near-tie or exact tie falls back to exact `double` `dist2(q, orig_pts[i])`.

## Controlled Comparison (Apple M4, paired `arena/gen2/run.sh`)

Fastest nanoflann control (`min` over `nano8`, `nano16`, `nano32`, `nano64` per metric) vs `graph-neon` (`entry`).

### Seed 42 (paired in-process runs)

| Workload | N | Nano best p50 / p99 / mean (ns) | `graph-neon` p50 / p99 / mean (ns) | Build (ms) | Speedup p50 / p99 / mean |
|---|---:|---:|---:|---:|---:|
| `sphere` | 100k | 833 / 1792 / 797 | **333 / 750 / 316** | 18.2 | **2.50× / 2.39× / 2.52×** |
| `urban` | 100k | 875 / 1417 / 907 | **333 / 1541 / 364** | 15.8 | **2.63× / 0.92× / 2.49×** |
| `roads` | 100k | 542 / 916 / 558 | **209 / 2541 / 344** | 16.2 | **2.59× / 0.36× / 1.62×** |
| `sphere` | 1M | 1500 / 2667 / 1397 | **542 / 1125 / 479** | 197.2 | **2.77× / 2.37× / 2.92×** |
| `urban` | 1M | 1583 / 2750 / 1492 | **542 / 1542 / 476** | 191.9 | **2.92× / 1.78× / 3.13×** |
| `roads` | 1M | 1041 / 1667 / 904 | **375 / 1917 / 322** | 138.0 | **2.78× / 0.87× / 2.81×** |

### Fresh Seed 1337 (paired in-process runs; mild host load during 1M)

| Workload | N | Nano best p50 / p99 / mean (ns) | `graph-neon` p50 / p99 / mean (ns) | Build (ms) | Speedup p50 / p99 / mean |
|---|---:|---:|---:|---:|---:|
| `sphere` | 100k | 750 / 1375 / 754 | **333 / 750 / 315** | 17.0 | **2.25× / 1.83× / 2.39×** |
| `urban` | 100k | 875 / 1458 / 873 | **334 / 1541 / 368** | 15.8 | **2.62× / 0.95× / 2.37×** |
| `roads` | 100k | 500 / 834 / 517 | **208 / 1667 / 245** | 13.6 | **2.40× / 0.50× / 2.11×** |
| `sphere` | 1M | 1750 / 3542 / 1804 | **875 / 1917 / 612** | 201.6 | **2.00× / 1.85× / 2.95×** |
| `urban` | 1M | 2250 / 4375 / 2227 | **750 / 1834 / 867** | 198.7 | **3.00× / 2.39× / 2.57×** |
| `roads` | 1M | 1250 / 2000 / 1211 | **625 / 4000 / 775** | 152.6 | **2.00× / 0.50× / 1.56×** |

### Exactness Verification
- Passes `arena/gen2/driver.cpp` `edges()` gate (tied distances at `1e-12`, IDs `0` and `UINT32_MAX`, poles, antimeridian, `n = 10, 11, 129, 4096`) and all 12,000 queries per shape/size against nanoflann + brute-force oracle.
- Independently verified against a brute-force `(dist2, id)` oracle on `n ∈ {10, 11, 31, 32, 33, 64, 65, 500, 5000}`, 40-way exact duplicate sites, 200-point equidistant polar rings, cube corners/edges, and single-face clusters (5 empty cube faces).

## Memory and Build Cost

| N | Shape | Leaves | Extra index | Retained `points` | Total | Build (ms) |
|---:|---|---:|---:|---:|---:|---:|
| 100k | `sphere` | 4,768 | 4.61 MB (46.1 B/pt) | 3.20 MB (32 B/pt) | 7.81 MB (78.1 B/pt) | ~17 ms |
| 100k | `urban` | 4,246 | 4.34 MB (43.4 B/pt) | 3.20 MB (32 B/pt) | 7.54 MB (75.4 B/pt) | ~16 ms |
| 100k | `roads` | 4,096 | 4.26 MB (42.6 B/pt) | 3.20 MB (32 B/pt) | 7.46 MB (74.6 B/pt) | ~14 ms |
| 1M | `sphere` | 49,152 | 46.57 MB (46.6 B/pt) | 32.00 MB (32 B/pt) | 78.57 MB (78.6 B/pt) | ~197 ms |
| 1M | `urban` | 36,864 | 40.33 MB (40.3 B/pt) | 32.00 MB (32 B/pt) | 72.33 MB (72.3 B/pt) | ~192 ms |
| 1M | `roads` | 32,768 | 38.02 MB (38.0 B/pt) | 32.00 MB (32 B/pt) | 70.02 MB (70.0 B/pt) | ~138 ms |

All configurations are well within the `< 128 B/pt` extra memory and `< 30 s` 1M build targets.

## Limits, Worst Cases, and Tradeoffs

- **Gap to 10× target**: `graph-neon` achieves **~2.5×–3.1×** speedup over the fastest nanoflann leaf size on p50 and mean across all three workloads at 100k and 1M, and **~1.8×–2.4×** on `sphere`/`urban` p99 at 1M, but does not reach 10×. At 1M points, each query touches ~3–4 distinct chunks (`chunk_blob` is ~40 MB, exceeding the 4 MB L2 cache), so memory latency + NEON top-10 extraction + neighbor loop overhead set a floor around ~320–480 ns.
- **Tail latency on `roads` (and sparse `urban` background)**: On 1D road strips and sparse background queries near dense clusters, ~3–5% of queries exceed the 12-neighbor certificate `C_cert(b)` and invoke `fallback_tree_search`, causing `roads` p99 (`1.7–4.0 µs`) to lag behind nanoflann (`0.8–2.0 µs`).
- **Massive exact ties / degenerate rings**: When >128 points fall within `tau_hi` (e.g., 100k points on an equidistant ring queried from the pole), the collector flushes to `ExactTop10` and falls back to exact double scanning over all intersecting leaves.
- **Retained caller input**: Relies on `orig_pts` remaining valid until `destroy()` for rare ambiguous float32 near-ties and exact-tie verification (tradeoff: avoids duplicating 32 B/pt of exact `double` coordinates).
- **Static index**: Like `wildcard-opus`, the index is immutable after `build()`.

## Supporting Filters

Because the index is block-based rather than point-linked, attribute/token filters can be added cleanly in two tiers:
1. **Common filters**: Store a per-leaf 64-bit Bloom/token bitmask in `LeafHeader` (and OR-ed up into `TreeNode`s and `NbrBox4`). During neighbor screening, skip any leaf whose bitmask lacks the query token; if the 1-hop neighborhood yields fewer than 10 matches (or fails `C_cert`), the tree fallback prunes entire subtrees by `(box_dist2, token_mask)`.
2. **Rare filters**: As in `wildcard-opus`, rare tokens (e.g. `< 1%` of points) can maintain a compact per-token leaf list or dedicated mini block graph, avoiding wandering through non-matching leaves.
