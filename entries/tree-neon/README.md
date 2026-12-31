# `entries/tree-neon` — Multidimensional Spherical QBVH

## Architectural Bet

Bet on a **multidimensional hierarchy directly in $\mathbb{R}^3$ on the unit sphere $S^2$**, completely free from one-dimensional space-filling curve ordering constraints and fixed-grid projection seams.

1. **4-ary Surface-Area BVH (`QBVH`) in 3D unit-vector space:**
   - Every point $(\phi, \lambda)$ maps to a 3D unit vector $(x, y, z) \in S^2 \subset \mathbb{R}^3$. Poles ($\pm 90^\circ$) and the date line ($\pm 180^\circ$) are ordinary points in $\mathbb{R}^3$ with zero seam discontinuities or projection distortion.
   - Construction builds a top-down binary BVH using **16-bin Surface Area Heuristic (SAH)** splits along the longest axis (separating dense city clusters from sparse global tails instead of cutting through clusters like median splits or fixed grids), then collapses pairs of binary levels into **128-byte cache-line-aligned 4-ary `QBVHNode`s** in SoA layout (`min_x[4]..max_z[4]`).
   - On ARM64 (Apple Silicon), each internal node evaluates all 4 child 3D AABB lower bounds in **12 NEON instructions**. Leaf blocks (`LEAF_SIZE = 32`) store `x, y, z` in flat SoA `float32` arrays for 4-wide NEON chord-distance filtering; exact `float64` `(lat, lon)` and `id` are touched only for candidates passing the conservative chord filter.

2. **Adaptive Per-Token Partitioning (Single-Token Disjointness):**
   - Because each place carries a single token, per-token point sets are pairwise disjoint ($\sum_t c_t = N$).
   - The single mmap'd index file stores one global QBVH (for `token == '-'`) plus an open-addressing hash table mapping each token to either:
     - a **flat contiguous SoA slice** for rare tokens ($c_t \le 128$, scanned directly with NEON in $< 1\,\mu\text{s}$),
     - a **dedicated per-token QBVH** for frequent tokens ($c_t > 128$, referencing the shared cold `exact_lat/lon/id` arrays via 32-bit `gidx`), or
     - a **zero-copy alias to the global QBVH** when the dataset has only one unique token.

3. **Table-Free Spherical Zonal Hierarchy Codec (`encode`/`decode`):**
   - Uses printable ASCII base-94 (`!`..`~`, chars 33..126) with precision encoded implicitly by code length $L \in [1, 9]$.
   - Each length $L$ partitions latitude into $R_{\text{lat}}$ bands grouped into $\le 256$ zones with piecewise-constant longitude cell counts $C_z = \lceil 2\pi \cos\phi_{\text{eq}}(z) / \Delta\phi \rceil$, maximizing $R_{\text{lat}}$ subject to $\text{total\_cells} \le 94^L$.
   - Requires **0 bytes of static lookup tables** (zone prefix sums are computed analytically at startup in $< 1\,\mu\text{s}$) and achieves the **exact information-theoretic minimum character count** in base-94 for all three target precisions: **4 chars (10 km)**, **6 chars (100 m)**, **7 chars (3 m)**.

## Correctness Argument

1. **Exact spherical distance & canonicalization:**
   - All final candidate filtering (`d <= radius`) and ranking (`(dist, id)` ascending) use `exact_distance()` in `double` precision on stored original `(lat, lon)` coordinates, matching the reference Haversine formula with date-line (`180 == -180`) and pole (`|lat| == 90`) canonicalization.
2. **Sound float32 pruning (zero false negatives):**
   - During build, every `float32` AABB bound is rounded strictly outward (`nextafter` toward $-\infty$ for `min`, $+\infty$ for `max`), guaranteeing every descendant's exact `double` unit vector lies inside its ancestor boxes.
   - Any exact distance threshold $D$ is converted to a float32 squared chord-distance upper bound $(2\sin(D / 2R) + 2\times 10^{-6})^2$. Because the worst-case 3D float32 rounding error for unit vectors is $\le 2\sqrt{3}\cdot 2^{-24} \approx 2.1\times 10^{-7}$, the $2\times 10^{-6}$ (~12.7 m) margin is $\sim 10\times$ larger than worst-case rounding error.
   - Best-first `k`-NN stops only when `lower_d2 > thresh_c2` (strictly greater), so ties in distance are never pruned before checking smaller numeric IDs.
3. **Codec error bound:**
   - Within any cell of angular height $\Delta\phi = \pi / R_{\text{lat}}$ and longitude width $\Delta\lambda_z = 2\pi / C_z \le \Delta\phi / \cos\phi_{\text{eq}}(z)$, the great-circle distance from cell center to any point in the cell satisfies $d \le R \cdot \Delta\phi / \sqrt{2}$. Level selection adds a $1.001\times$ safety margin.

## Measured Costs

Measured sequentially on Apple M4 (10-core ARM64, 32 GiB RAM, macOS, Apple Clang `-O3 -std=c++20 -mcpu=native`).
Synthetic workload: 75% city cluster + 25% uniform sphere; tokens `coffee` (80%), `ramen` (19%), `rare` (1%), `tiny` (40 pts), `missing` (0 pts).

- **Prepare (`./prepare`):** `0.93 s` (single C++20 binary, zero external dependencies).
- **Encode / Decode (3,000 uniform sphere points):**
  - `3 m`: **7 chars** (max error `1.969 m`, p95 `1.680 m`), `3.3 us/pt` encode, `3.4 us/pt` decode
  - `100 m`: **6 chars** (max error `19.114 m`, p95 `16.279 m`), `3.1 us/pt` encode, `3.5 us/pt` decode
  - `10,000 m`: **4 chars** (max error `1827.19 m`, p95 `1555.94 m`), `3.3 us/pt` encode, `3.3 us/pt` decode

| Scale | Build (s) | Peak RSS (MiB) | Index Size (B/pt) | Cold Open + 1st Query |
|---:|---:|---:|---:|---:|
| 100,000 | 0.081 | 21.9 | 5,391,744 B (53.92) | 8.35 ms |
| 1,000,000 | 0.410 | 194.9 | 53,606,656 B (53.61) | 8.12 ms |

**Persistent round-trip query latency** (includes Python pipe write/flush + OS IPC + parse + query + format/flush + readline; `missing_k10` ≈ 6.5 us is the IPC floor):

| Workload | 100k p50 / p95 / p99 (us) | 1M p50 / p95 / p99 (us) |
|---|---:|---:|
| `all_k1` (`k=1, r=-1, -`) | 7.5 / 11.5 / 13.5 | 9.6 / 14.3 / 16.4 |
| `all_k10` (`k=10, r=-1, -`) | 8.0 / 10.6 / 11.9 | 9.4 / 13.9 / 15.5 |
| `common_k10` (`coffee`, 80%) | 8.2 / 11.5 / 15.3 | 10.4 / 14.8 / 16.7 |
| `medium_k10` (`ramen`, 19%) | 8.2 / 12.0 / 14.1 | 9.4 / 13.1 / 16.2 |
| `rare_k10` (`rare`, 1%) | 7.9 / 11.9 / 13.2 | 8.3 / 12.3 / 16.0 |
| `tiny_k10` (`tiny`, 40 pts) | 7.0 / 8.9 / 9.5 | 6.9 / 9.5 / 10.6 |
| `missing_k10` (`missing`, 0 pts) | 6.5 / 7.2 / 7.6 | 6.5 / 7.9 / 8.7 |
| `range_1km` (`k=0, r=1000, -`) | 52.5 / 147.5 / 167.0 | 534.0 / 1646.7 / 1732.3 |
| `range_50km_k100` (`k=100, r=50km, ramen`) | 17.0 / 22.9 / 25.9 | 19.3 / 25.9 / 29.5 |

## Counterexamples, Failure Modes & Limits

1. **Duplicate coordinates / ultra-dense micro-clusters:** If $> 10{,}000$ points share the exact same coordinates (or sit within the 12.7 m float32 safety margin), the float32 filter cannot distinguish them and every point in those leaves falls through to `exact_distance()`. Worse, if all points in a node are identical, SAH splits fall back to arbitrary median splits with overlapping boxes.
2. **Large unlimited range queries (`k=0`, large `radius`):** When a query matches tens of thousands of points (e.g., `range_1km` inside a 750k-point city cluster), runtime is dominated by `exact_distance()` + `std::sort` + formatting tens of thousands of IDs, not tree traversal.
3. **Storage overhead of dual SoA xyz arrays:** Storing `(x, y, z)` once in global spatial order (12 B/pt) and once in per-token spatial order (16 B/pt with `gidx`) brings index size to ~53.6 B/pt (57.6 B/pt if IDs exceed 32 bits). Under a strict storage budget or multi-token-per-point schemas (not in generation 1), per-token duplication would need to be replaced by a budget-capped hybrid with global-tree token bitmasks.
4. **High-cardinality vocabulary:** If every point has a unique token ($N$ distinct tokens), the hash table (~64 B/token) plus strings adds significant overhead compared to a small vocabulary.
5. **Codec scope & human ergonomics:** Base-94 printable ASCII maximizes information density (`7/6/4` chars) at the cost of shell/URL punctuation characters and no typo check symbol or parent-prefix truncation property. Requested errors below ~2.5 cm (`max_error_m < 0.025`) exceed the 9-character `uint64_t` limit.
6. **Point count limit:** `uint32_t` node/point indices cap a single index at $2^{31} - 1$ (~2.14B) points.

## How to Reproduce

From repo root `/Users/eleven/dev/geotrie2`:

```sh
# 1. Build native binary
(cd entries/tree-neon && ./prepare)

# 2. Run public smoke judge
python3 arena/judge.py entries/tree-neon
python3 arena/judge.py entries/tree-neon --n 20000 --seed 123

# 3. Run standalone unit & stress tests
(cd entries/tree-neon && python3 -m unittest discover -s tests -v)

# 4. Run 100k & 1M scaling benchmarks
python3 entries/tree-neon/bench.py --sizes 100000 1000000 --queries 200
```
