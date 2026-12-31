# wildcard-neon · SpheraFlat

A standalone, zero-dependency C++20 spatial search engine and spherical codec built for `entries/wildcard-neon`.

## Architectural Bet (Challenging Conventional Assumptions)

Conventional spatial engines couple four assumptions: (1) human codes use power-of-two base-32/base-64 grids over distorted projections, (2) spatial indexes use pointer-based trees with 3D AABBs or 1D space-filling curve range covers, (3) token filtering uses per-node bitmasks/bloom filters that saturate or incur false-positive traversals, and (4) internal tree bounds are computed bottom-up from child bounds (compounding slack at every level).

**SpheraFlat** challenges all four:

1. **Zero-Table Base-94 Quadratic-Cube Codec (Information-Theoretic Floor):**
   Instead of base-32/64 Hilbert prefixes, we use the full 94-character non-whitespace printable ASCII alphabet (`!`..`~`, 6.555 bits/char) over S2-style quadratic equal-area cube projection (`uv_to_st` / `st_to_uv`) with arbitrary integer face resolution $K_L = \lfloor \sqrt{94^L / 6} \rfloor$. The code length $L \in \{1..10\}$ implicitly encodes precision (0 bits of metadata overhead, 88 bytes of constant `K` table). At 10 km, 100 m, and 3 m max error, code lengths are **4, 6, and 7 characters** — matching the exact integer information-theoretic lower bound $\lceil \log_{94}(4\pi R^2 / (\pi \epsilon^2)) \rceil$ for base-94 with zero lookup tables and zero pole/dateline distortion.
2. **Cache-Line-Aligned 4-ary Spherical Bounding-Cap Tree (No AABBs, No Pointers, No Compounding Slack):**
   Every internal node packs 4 child spherical caps (`cx[4], cy[4], cz[4], rc[4]`) into a single 64-byte cache line (`CapBounds`), evaluated simultaneously in one 4-wide ARM NEON SIMD pass using Euclidean chord distance $\|\mathbf{q} - \mathbf{c}\|$ (avoiding catastrophic cancellation of $2 - 2(\mathbf{q}\cdot\mathbf{c})$ near the query point). Crucially, each internal cap is computed directly over all descendant points (picking the tighter of mean-normalized and bbox-midpoint-normalized centers), eliminating the compounding bound slack of bottom-up ball/R-trees.
3. **AoSoA 64-Point Leaves + Cold Exact Table:**
   Leaf points are stored in 16-byte-aligned 64-point AoSoA chunks (`x[64], y[64], z[64]`, 768 bytes = 12 contiguous cache lines, 1 TLB entry). SIMD screening tests squared chord distance `d2 <= thresh2` with zero `sqrt` and skips entire 4-point vectors when `vmaxvq_u32(mask) == 0`. Exact `(uint64_t id, double lat, double lon)` lives in a separate `ColdRecord[N]` array and is only fetched when a point passes the chord screen.
4. **Token-Partitioned Forest with $O(N)$ Total Storage:**
   Because each record carries one token, partitioning records by token sums to $N$ total entries regardless of token cardinality (1 token or 100,000 tokens). Tokens with $\le 256$ points are stored as flat contiguous AoSoA SIMD slabs (scanned in < 400 ns with zero tree overhead); tokens with $> 256$ points get their own 4-ary Cap Tree sharing `ColdRecord[N]`; single-token datasets alias the Global Index with zero duplication. Filtered queries touch **only** the target token's memory slice (zero false positives), while `token == '-'` uses the Global 4-ary Cap Tree directly. The entire index is a single zero-copy `mmap` file.

## Correctness Argument

1. **Spherical Cap Pruning Safety:**
   For any query unit vector $\mathbf{q}$ and leaf/subtree point $\mathbf{u}$ in cap $(\mathbf{c}, r_c)$, the 3D triangle inequality gives $\|\mathbf{q} - \mathbf{u}\| \ge \max(0, \|\mathbf{q} - \mathbf{c}\| - r_c)$. Rounding unit vectors from `float64` to `float32` perturbs each coordinate by $\le 2^{-24}$, so $\|\mathbf{u}_{f32} - \mathbf{u}_{f64}\| \le \sqrt{3}\cdot 2^{-24} \approx 1.04\times 10^{-7}$ (~0.66 m on Earth), and pairwise chord error is $\le 3\times 10^{-7}$. We pad every cap radius by `CAP_PAD = 1e-5` (~63 m) and every chord threshold by `POINT_PAD = 1e-5` (~63 m) — over $30\times$ larger than worst-case `float32` rounding error. Because chord distance $c = 2\sin(d / 2R)$ is strictly increasing on $d \in [0, \pi R]$, no point with exact spherical distance $\le r$ or $\le d_k$ (including exact ties with smaller IDs) can ever be pruned.
2. **Exact Ranking & Canonicalization:**
   Every candidate passing the SIMD chord screen is evaluated with `exact_distance()` in `double` precision, matching `arena/judge.py`'s haversine formula, date-line canonicalization (`lon == 180` $\to$ `-180`), and pole handling (`|lat| == 90`). Best-first search (`k > 0`) stops only when the min-heap's minimum lower bound strictly exceeds the padded $k$-th chord distance; unlimited search (`k == 0`) uses DFS and sorts all qualifying matches by `(exact_distance, id)`.
3. **Codec Error Bound:**
   For S2's quadratic cube projection `st_to_uv`, the maximum Jacobian half-diagonal across $[0, 1]^2$ is $1.219261 \cdot R / K \approx 7{,}767{,}910.23 / K$ meters. Selecting the smallest $L$ with conservative bound $7{,}775{,}000 / K_L \le \epsilon$ guarantees `distance(lat, lon, decode(encode(lat, lon, e))) <= e` everywhere on the sphere, including poles, date line, cube edges, and cube corners.

## Measured Costs (Apple M4, 10-core, 32 GB RAM)

* **Prepare (`./prepare`):** `0.84 s` (`clang++ -O3 -std=c++20 -mcpu=native`)
* **Codec lengths & decoder metadata:** 88-byte constant table (`CODEC_K[11]`). Mean/exact lengths across all 2,012 test points (and judge fixture):
  * `e = 10,000 m`: **4 chars** (max observed error `2,054.1 m`)
  * `e = 100 m`: **6 chars** (max observed error `22.4 m`)
  * `e = 3 m`: **7 chars** (max observed error `2.27 m`)
  * `e = 0.05 m`: **9 chars** (max observed error `0.0234 m`)
* **Public judge smoke (`n=2,000`, `seed=42`):** PASS 104 queries, 60 codes; index `111,040` bytes (`55.5 B/pt`).
* **Scale benchmarks (persistent query round-trip including Python pipe IPC + flush, 200 queries/workload):**

| Scale | Build (s) | Index Bytes (B/pt) | Open+1st (ms) | Peak RSS Build / Query |
|---|---:|---:|---:|---:|
| 100,000 | 0.0328 | 5,618,240 (56.18) | 8.06 | — |
| 1,000,000 | 0.3260 | 54,768,832 (54.77) | 9.26 | 167.1 MiB / 1.95 MiB |

| Workload (1M points) | p50 (µs) | p95 (µs) | p99 (µs) | Mean Hits |
|---|---:|---:|---:|---:|
| `k10_any` (`k=10, r=-1, -`) | 15.2 | 22.7 | 27.3 | 10.0 |
| `k10_common` (80% token) | 16.9 | 23.6 | 26.8 | 10.0 |
| `k10_rare` (1% token) | 12.0 | 17.4 | 22.8 | 10.0 |
| `k10_missing` | 5.5 | 7.8 | 11.9 | 0.0 |
| `k100_r50km_any` | 27.8 | 38.6 | 61.8 | 76.4 |
| `k10_r10Mm_rare` | 9.7 | 24.4 | 70.7 | 10.0 |
| `r1km_any_k0` (`k=0, r=1km`) | 950.7 | 2750.9 | 2864.1 | 11,609.6 |

## Counterexamples, Failure Modes, and Limits

1. **Multi-token records:** Our $O(N)$ token-partitioned forest exploits the single-token-per-record contract. If records later carried $m$ tags each, per-token AoSoA duplication would grow by $O(m \cdot N)$ and require falling back to postings or shared-order masks for common tags.
2. **Static immutable index:** No online inserts/deletes; updating requires a full rebuild (though rebuild is ~0.33 s per 1M points).
3. **Human readability of Base-94 codes:** Using all 94 printable ASCII characters (`!`..`~`) achieves the information-theoretic length floor (4/6/7 chars), but includes punctuation (`"`, `'`, `\`, `;`) that is awkward to read aloud or embed unescaped in URLs/CSV. It also has no check digit or prefix-containment hierarchy across lengths (since $K_L$ is not a power of 2).
4. **Index size vs. single-representation designs:** Storing both Global and Token-Partitioned hot AoSoA costs ~16 B/pt extra (~55 B/pt total vs ~39 B/pt without token partitioning).
5. **Very large `k=0` / huge-radius queries:** Returning $M$ matches with `k=0` is lower-bounded by $O(M \log M)$ sorting and stdout formatting (`r1km_any_k0` returns ~11.6k IDs in ~0.95 ms).
6. **32-bit leaf data offset limit:** `LeafMeta::data_byte_off` is `uint32_t`, capping a single spatial index's hot AoSoA blob at 4 GiB (~250M points in a single token or ~330M points globally).

## How to Reproduce

From the repository root:

```sh
./entries/wildcard-neon/prepare
python3 arena/judge.py entries/wildcard-neon
python3 entries/wildcard-neon/test_wildcard.py
python3 entries/wildcard-neon/test_wildcard.py --bench
```
