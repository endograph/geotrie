# `entries/curve-neon` — Data-Optimized Adaptive Spherical Space-Filling Curve

Standalone C++20 spatial indexing and spherical coding engine for GeoTrie2.

## Architectural Bet

Standard fixed-geometry space-filling curves (S2 Hilbert, Z-order/Morton) allocate resolution uniformly across the globe and split along fixed grid lines. On skewed geographic workloads (dense urban cores + sparse rural/ocean points), fixed curves pack millions of points into narrow prefixes while fixed-stride blocks straddle ocean-to-city jumps, inflating bounding boxes and query traversals.

**The bet:** Synthesize a **data-optimized space-filling curve** directly on the unit sphere $S^2 \subset \mathbb{R}^3$ during `build`:

1. **Adaptive SAH-Hilbert Spherical Curve (`curve.hpp`):**
   - Operates on 3D unit vectors $(x, y, z) \in S^2$, completely eliminating antimeridian ($\pm 180^\circ$) and pole ($\pm 90^\circ$) seams.
   - Top-down **Surface Area Heuristic (SAH)** partitioning across 3D axes (16 bins/axis) isolates dense clusters from sparse background points instead of splitting at geometric midpoints.
   - **Hilbert entry-exit chaining:** at every split, the two children are ordered to minimize $\|\text{entry} - c_1\|^2 + \|c_2 - \text{exit}\|^2$ and bridged through their seam midpoint $\frac{1}{2}(c_1 + c_2)$. Inside each leaf ($\le 64$ points), recursive Hilbert-chained median splitting continues down to $n \le 2$ for point-level curve continuity.
   - The binary SAH curve tree is collapsed into a flat, cache-friendly **4-ary curve-interval tree** (`CurveNode` = 32 bytes, 2 per cache line) where every node covers a contiguous interval `[start, end)` of the 1D curve.

2. **Curve-Projected Per-Token Sub-Curves (`curve.hpp`, `query.hpp`):**
   - Because each point carries exactly one token, the sum of all per-token posting list lengths is strictly $N$ ($4N$ bytes total).
   - Tokens not in the sorted dictionary return empty in $O(\log T)$ (~40 ns).
   - Small tokens ($\le 64$ points) scan their posting slice directly with zero tree overhead.
   - Larger tokens ($> 64$ points) get a dedicated 4-ary SAH curve-interval tree over their posting slice, with leaf postings kept in ascending global curve order for sequential cache access into the global SoA arrays (`id`, `lat`, `lon`, `ux`, `uy`, `uz`).

3. **Zero-Table Equiangular Gilbert2D Base94 Codec (`codec.hpp`):**
   - Stateless 6-face cube projection with equiangular transform $\xi = \frac{4}{\pi}\arctan(u) \in [-1, 1]$ and generalized Hilbert (**Gilbert2D**) indexing on an $M_k \times M_k$ grid per face where $M_k = \lfloor \sqrt{94^k / 6} \rfloor$.
   - Encodes precision implicitly via code length $k \in [1..9]$ in printable non-whitespace ASCII (`33..126`), requiring **0 bytes** of decoder tables:
     - `10,000 m` -> **4 chars** (worst-case bound 2,279 m; observed max 1,943.1 m)
     - `100 m` -> **6 chars** (worst-case bound 24.2 m; observed max 20.97 m)
     - `3 m` -> **7 chars** (worst-case bound 2.50 m; observed max 2.245 m)

## Correctness Argument

- **Exact Spherical Distance & Canonicalization (`geo.hpp`):**
  - `exact_distance` implements the exact double-precision haversine formula ($R = 6,371,000\text{ m}$) with `lon == 180 -> -180`, pole canonicalization (`|lat| == 90`), and positive-modulo longitude wrapping matching `arena/judge.py`.
  - Original `double` `lat` and `lon` are stored losslessly in the index for final filtering (`d <= radius`) and exact tie-breaking by `(exact_distance, numeric_id)`.
- **Sound Pruning (`geo.hpp`, `query.hpp`):**
  - Squared chord distance $c^2 = \|\mathbf{u} - \mathbf{v}\|^2 = 4\sin^2(\theta/2)$ is strictly monotone in great-circle angle $\theta \in [0, \pi]$.
  - Every `CurveNode` 3D AABB is padded outward by `2e-6f` on each face (~12 m), and every great-circle threshold $d$ is converted to a chord bound padded linearly in chord length by `+1e-5` (~63.7 m) before squaring (`dist_m_to_chord2_upper`).
  - Therefore, no point with `exact_distance <= threshold` (including exact ties on the $k$-th distance) can ever be pruned by an AABB or `float32` unit-vector pre-check.
  - Best-first branch-and-bound stops only when the minimum remaining node AABB lower bound strictly exceeds `chord2_lim`.
- **Stateless Codec Error Guarantee (`codec.hpp`):**
  - On the equiangular cube face, the worst-case center-to-corner metric factor occurs at cube corners with asymptotic factor $\frac{\pi}{4}\sqrt{\frac{8}{3}} \approx 1.28255$. Selecting the smallest $k$ with $1.30 \cdot R / M_k \le e$ guarantees every point decodes within $e$ meters, verified across poles, cube corners, cube edges, antimeridian, and 9,081 random points.

## Costs & Benchmarks

Measured sequentially on **Apple M4 (10-core, 32 GB RAM, macOS, `clang++ -O3 -std=c++20 -march=native`)** on a skewed 5-metro (75%) + global uniform (25%) dataset with 3 tokens (`coffee` 80%, `ramen` 19%, `rare` 1%), 500 queries per class.

### Single-File Index Size (1,000,000 points)

- Total file size: **43,258,936 bytes** (**43.26 bytes/point**), single `mmap`-able file:
  - `id` (`uint64`): 8.00 B/pt
  - `lat`, `lon` (`double`): 16.00 B/pt (exact coordinates)
  - `ux`, `uy`, `uz` (`float32`): 12.00 B/pt (fast chord pruning)
  - `postings` (`uint32`): 4.00 B/pt
  - Global + per-token 4-ary `CurveNode` trees + token dictionary: 3.26 B/pt
- Peak RSS (1M points): **126.3 MB** during `build`, **30.5 MB** during `query` (500 `k10_any` queries).
- Index open (`mmap` + header validation): **~65–100 µs** (0.07 ms).

### 100k & 1M Ablation: Adaptive SAH-Hilbert vs Fixed S2-Hilbert vs Morton

All three modes share the exact same C++20 query engine, file format, and `mmap` reader; only the curve synthesis and tree construction differ.

| Scale | Mode | Build (s) | Bytes/pt | `k10_any` kernel p50 / p99 (µs) | `k10_coffee` p50 / p99 (µs) | `k10_rare` p50 / p99 (µs) | `k10_missing` p99 (µs) | `r1km_any` p50 / p99 (µs) | `k100_r50km_ramen` p50 / p99 (µs) |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 100k | **adaptive (default)** | 0.085 | 43.29 | **2.38 / 6.38** | **2.21 / 7.92** | **1.46 / 9.67** | 0.04 | 5.33 / 20.29 | 9.92 / 22.25 |
| 100k | hilbert | 0.039 | 42.01 | 4.29 / 10.83 | 3.79 / 8.96 | 2.04 / 13.42 | 0.04 | 5.33 / 20.83 | 10.58 / 18.83 |
| 100k | morton | 0.020 | 42.01 | 5.04 / 10.67 | 4.42 / 9.58 | 2.21 / 10.96 | 0.04 | 5.67 / 21.42 | 11.96 / 20.62 |
| 1M | **adaptive (default)** | 0.885 | 43.26 | **4.42 / 11.71** | **4.67 / 13.96** | **2.75 / 17.42** | 0.04 | 51.83 / 210.58 | 12.12 / 32.62 |
| 1M | hilbert | 0.378 | 42.00 | 6.83 / 16.58 | 5.96 / 14.25 | 3.79 / 21.00 | 0.04 | 49.38 / 210.50 | 13.08 / 24.83 |
| 1M | morton | 0.163 | 42.00 | 8.29 / 19.83 | 7.67 / 20.79 | 4.21 / 24.62 | 0.04 | 52.75 / 219.38 | 16.04 / 34.67 |

Persistent pipe round-trip (Python client -> `./run query` -> stdout flush) adds ~8–10 µs IPC overhead per query (`k10_any` at 1M: p50 = 14.7 µs, p99 = 26.6 µs).

## Counterexamples, Losses, and Limits

1. **Where Adaptive SAH-Hilbert loses to balanced S2-Hilbert:**
   - **Wide-radius tail (`k100_r50km_ramen` p99 at 1M):** Adaptive SAH-Hilbert p99 is `32.62 µs` vs `24.83 µs` for fixed S2-Hilbert (+31%), and `avg_curve_step_m` is slightly higher (`12.6 km` vs `11.2 km`). SAH greedily peels off dense clusters, producing slightly unbalanced trees (~60% more internal nodes) that help tight top-$k$ queries (`1.55x–1.80x` faster on `k10_any`) but incur extra node visits on large-radius scans that cross many urban sub-clusters.
   - **Build cost:** SAH binning + per-token SAH trees takes `0.885 s` at 1M points vs `0.378 s` (S2-Hilbert) and `0.163 s` (Morton).
2. **High-hit-count unlimited radius queries (`r1km_any`):** At 1M points, `r1km_any` returns ~1,328 matches per query on average; runtime (`51.8 µs` p50) is dominated by exact haversine evaluation and sorting the output list rather than tree traversal.
3. **Coincident points:** If $>64$ points share identical coordinates, SAH finds zero extent and falls back to index-midpoint splitting capped at depth 48 (tested with 150 coincident points).
4. **Static read-only format:** No incremental updates or deletes; rebuilding is required when data changes.
5. **Scale cap:** `uint32_t` node/posting offsets limit a single index to $2^{31} - 1$ (~2.14 billion) points.
6. **Codec trade-offs:** Base94 minimizes ASCII length (`4 / 6 / 7` chars) with 0 table bytes, but uses punctuation characters (`33..126`), has no typo check symbol, and cannot compress urban regions more than oceans because `encode`/`decode` are stateless.

## How to Reproduce

From the repository root (`/Users/eleven/dev/geotrie2`):

```bash
# 1. Compile (also invoked automatically by ./run if binary is absent)
(cd entries/curve-neon && ./prepare)

# 2. Public arena judge
python3 arena/judge.py entries/curve-neon --n 2000 --seed 42
python3 arena/judge.py entries/curve-neon --n 10000 --seed 123

# 3. Edge-case, codec stress, and shifted-distribution test suite
python3 entries/curve-neon/tests.py

# 4. Scale & curve ablation benchmarks (100k and 1M)
python3 entries/curve-neon/bench.py --n 100000 --queries 500
python3 entries/curve-neon/bench.py --n 1000000 --queries 500
```
