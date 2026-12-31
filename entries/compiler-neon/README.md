# compiler-neon

A standalone C++20 spatial index **compiler** and table-free base-94 geographic address codec for GeoTrie2.

## Architectural Bet

Instead of committing to one fixed index structure for all datasets, regions, and token selectivities, `./run build` inspects the input data and **compiles** a tailored, single-file, `mmap`-ready physical layout along two orthogonal axes:

1. **Per-token access path compilation (global):**
   - `POSTING_FLAT` (`count <= 256`): contiguous `PointRecord[]` slice scanned linearly with zero tree overhead.
   - `POSTING_SPATIAL` (`256 < count <= 0.35 * N`): dedicated compiled spatial index for medium/rare tokens. Because each input point has exactly one token, the sum of all dedicated token slices is strictly bounded by `<= N` extra records even under many-token Zipfian or uniform token distributions.
   - `MAIN_FILTERED` (`count > 0.35 * N`): queries the main spatial index with 64-bit `token_mask` branch/cell pruning (bits `0..62` assigned to the 63 most frequent tokens, bit `63` for all others) without duplicating high-frequency tokens.
   - Missing tokens terminate in $O(\log T)$ binary search over the sorted token table.

2. **Per-region spatial layout compilation (local):**
   - A top-down coarse 3D BVH partitions points on the unit sphere $S^2 \subset \mathbb{R}^3$ into regions of size `clamp(N/16, 256, 4096)`.
   - For each region, the compiler measures bounding-box extent, 3D chord diameter (`diag`), 2D grid occupancy (`fill_ratio`), and peak cell load imbalance (`max_cell / mean_non_empty`), then compiles one of three layouts:
     - `FLAT_LEAF`: contiguous array for tiny (`<= 64`) or co-located (`max_extent < 2e-6`) regions.
     - `GRID_CELLS`: uniform 2D grid over the two largest 3D axes (`nu x nv`, targeting ~16 pts/cell) with exact 3D AABB and 64-bit `token_mask` per cell. Chosen when `fill_ratio >= 0.45`, `max_cell <= max(64, 4 * mean_non_empty)`, and `diag <= 1.2`. Executed via $O(1)$ rectangle clipping for range queries (`k=0`) and Chebyshev ring expansion with exact lower-bound early termination for kNN (`k>0`).
     - `BVH_TREE`: compact array-packed 3D AABB BVH (leaf size 24) for skewed, clustered, sparse, or high-curvature regions. Executed via stack DFS for range queries and best-first min-heap traversal for kNN.

3. **Self-contained, table-free address codec (`encode` / `decode`):**
   - Uses an equal-area 128-band latitude-ring sphere covering encoded in base-94 printable ASCII (`!`..`~`, ASCII 33..126) with **0 bytes** of external decoder tables.
   - Code length uniquely selects the precision tier:
     - `4` chars (`<= 10,000 m`), `5` chars (`<= 500 m`), `6` chars (`<= 100 m`), `7` chars (`<= 3 m`), `8` chars (`<= 0.35 m`), `9` chars (`<= 0.036 m`).
   - Lengths `4 / 6 / 7` for `10000m / 100m / 3m` match the exact base-94 sphere-covering information-theoretic minimum everywhere on Earth, independent of distribution shift.

## Correctness Argument

- **Canonicalization & exact metric:** Inputs are canonicalized (`lon == 180 -> -180`, `|lat| == 90 -> lon = 0`). Every point stores exact `double lat, lon` alongside `float x, y, z` unit-sphere coordinates. All candidate distances and tie-breaking (`(distance, numeric id)`) use the exact double-precision Haversine formula matching `arena/judge.py` (`R = 6,371,000 m`).
- **No false pruning:**
  - Every `float` AABB is padded outward by `5e-7f` per axis (~3 m), strictly enclosing the exact `double` unit vectors of all contained points.
  - Great-circle distance limits (`radius` or current $k$-th heap distance) are converted to squared 3D chord bounds using `chord = 2 * sin(theta / 2) + 1e-6` (~6.4 m margin), ensuring that float rounding and equal-distance ID ties are never pruned.
  - In `GRID_CELLS` ring expansion, ring `R` terminates only when the conservative 1D axis distance `min(du_lo, du_hi, dv_lo, dv_hi) - 1e-5` squared exceeds `max_d2`.
- **Codec error bound:** Each tier computes ring height $\Delta\phi$ and per-band column counts $N_b$ from conservative `safe_err_m < nominal_err_m` using the worst-case (equator-ward) $\cos^2\phi$ in each band, guaranteeing `haversine_distance(p, center) <= safe_err_m < max_err_m` globally including poles and the date line.

## Measured Costs & Ablation Results

Measured on Apple Silicon (`arm64`, `clang++ -O3 -std=c++20`) using `tests/test_suite.py --bench` (persistent process round-trip latency including Python pipe IPC):

| Workload | Mode | Build (s) | Index Size | p50 (µs) | p95 (µs) | p99 (µs) | Compiled Regions (F/G/B) |
|---|---|---:|---:|---:|---:|---:|---|
| `city_uniform` (100k, Q=500) | `auto` | 0.024 | 5.37 MB | 10.8 | 65.9 | 172.1 | 0 / 13 / 44 |
| `city_uniform` (100k, Q=500) | `bvh` | 0.025 | 5.46 MB | 11.0 | 63.8 | 190.9 | 0 / 0 / 57 |
| `city_uniform` (100k, Q=500) | `grid` | 0.017 | 5.11 MB | 11.4 | 70.4 | 184.8 | 0 / 57 / 0 |
| `city_uniform` (100k, Q=500) | `no_token_index` | 0.021 | 4.48 MB | 11.4 | 67.8 | 176.7 | 0 / 9 / 23 |
| `uniform` (100k, Q=500) | `auto` | 0.022 | 5.22 MB | 10.0 | 14.4 | 17.7 | 0 / 40 / 25 |
| `uniform` (100k, Q=500) | `bvh` | 0.027 | 5.47 MB | 10.2 | 14.5 | 16.4 | 0 / 0 / 65 |
| `multi_cluster` (100k, Q=500) | `auto` | 0.025 | 5.43 MB | 11.2 | 31.0 | 45.2 | 0 / 9 / 53 |
| `multi_cluster` (100k, Q=500) | `bvh` | 0.026 | 5.47 MB | 11.2 | 31.9 | 48.6 | 0 / 0 / 62 |
| `multi_cluster` (100k, Q=500) | `grid` | 0.017 | 5.11 MB | 11.5 | 41.5 | 56.5 | 0 / 62 / 0 |
| `city_uniform` (1M, Q=500) | `auto` | 0.219 | 52.47 MB | 11.7 | 874.8 | 2055.0 | 0 / 213 / 131 |

Codec (`tests/test_suite.py`, 9,030 round-trips across poles, date line, and random sphere):
- `e = 10000 m`: always **4 chars**, max observed error `9994.917 m`
- `e = 100 m`: always **6 chars**, max observed error `98.996 m`
- `e = 3 m`: always **7 chars**, max observed error `2.975 m`

## Counterexamples, Limits & Failure Modes

1. **Unbounded dense range queries (`k=0`, large `r` in a dense city):** At 1M points (`city_uniform`), a `1 km` range query inside the city core returns tens of thousands of points; latency (~2 ms at p99) is dominated by sorting and formatting stdout rather than spatial pruning.
2. **64-bit `token_mask` saturation under high-cardinality `MAIN_FILTERED` tokens:** Only the top 63 tokens get dedicated mask bits (bit 63 is shared). While tokens with `count <= 0.35 * N` normally receive dedicated `POSTING_FLAT` or `POSTING_SPATIAL` plans (bypassing `token_mask` entirely), if an adversary constructs a dataset with many tokens near the `0.35 * N` boundary or disables token indexing, bit 63 loses pruning selectivity.
3. **Storage overhead of dedicated token indexes:** Each point is 40 bytes in the main index; duplicating tokens with `count <= 0.35 * N` adds up to `~1.0x` extra point storage in the worst case (when all tokens are `< 35%`, e.g., 100 uniform tokens -> ~90–100 bytes/point total). For skewed workloads like `80/19/1`, overhead is only ~20% (~52.5 bytes/point total).
4. **In-memory build:** `./run build` reads the full TSV input into RAM (~2–3x index size peak memory during build). `./run query` uses read-only `mmap` with minimal heap overhead.
5. **Codec base-94 characters:** The codec uses all 94 printable non-whitespace ASCII characters (`!`..`~`) to hit the 4/6/7-character lower bound; it is optimized for machine-clean ASCII length rather than human voice dictation or URL-safe base32.

## How to Reproduce

From the repository root (`/Users/eleven/dev/geotrie2`):

```sh
# 1. Compile ./run
./entries/compiler-neon/prepare

# 2. Run the public smoke judge
python3 arena/judge.py entries/compiler-neon
python3 arena/judge.py entries/compiler-neon --n 10000 --seed 123

# 3. Run unit, adversarial, and codec stress tests
python3 entries/compiler-neon/tests/test_suite.py

# 4. Run 100k & 1M scale + layout ablation benchmarks
python3 entries/compiler-neon/tests/test_suite.py --bench
```
