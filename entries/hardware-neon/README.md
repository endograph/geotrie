# GeoTrie2 · `hardware-neon`

A standalone C++20 / ARM64 NEON spatial search engine and zero-table spherical geocoder built from first principles around cache lines, SIMD width, branch elimination, and zero-copy `mmap` execution.

## Architectural Bet

1. **128-Byte Cache-Line-Aligned 4-ary BVH (`QBVHNode`)**:
   - Apple Silicon has 128-byte cache lines and 128-bit (4×`float32`) NEON registers.
   - Each `QBVHNode` packs the 3D unit-sphere AABBs (`min_x/max_x/min_y/max_y/min_z/max_z` in SoA layout) and `(child, count)` metadata for **4 children into exactly 128 bytes** (`static_assert(sizeof(QBVHNode) == 128)`).
   - One cache-line fetch + ~12 branchless NEON instructions (`vsubq_f32`, `vmaxq_f32`, `vfmaq_f32`) computes exact squared chord lower bounds to all 4 children simultaneously.
   - Tree depth is halved relative to binary trees ($\log_4(N/32) \approx 7.5$ at $N=1\text{M}$).
   - Built top-down with 16-bin Surface Area Heuristic (SAH) on the longest axis (median fallback for degenerate/duplicate coordinates), cleanly separating dense city clusters from sparse global points.

2. **Hot/Cold Split & Hardware Deinterleaving (`vld3q_f32`)**:
   - Hot leaf coordinates are stored in spatial leaf order as contiguous `Vec3f { float x, y, z; }` (12 bytes/point, 3 contiguous cache lines per 32-point leaf, 1 TLB entry per leaf).
   - Leaf scanning uses ARM64 NEON `vld3q_f32` to deinterleave 4 points into SoA registers in a single instruction, computes 4 squared chord distances with FMA, and skips entire 4-point chunks via `vmaxvq_u32(vcleq_f32(d2, vthr)) == 0`.
   - Cold exact data (`double lat[N]`, `double lon[N]`, and compact `uint32_t` or `uint64_t` `id[N]`) is only touched for candidates that pass the tight float32 chord filter.

3. **Disjoint Per-Token Adaptive Routing (Zero Token Checks in Hot Loops)**:
   - Because each place carries a single token, per-token subsets partition the $N$ points with **zero duplication across tokens** ($\sum_t |P_t| = N$).
   - Tokens with `count == N` alias the global QBVH (0 extra bytes).
   - Rare tokens (`count <= 128`) store a flat contiguous `Vec3f` slice scanned directly with NEON.
   - Larger tokens (`count > 128`) get their own dedicated 4-ary QBVH over only that token's points.
   - Token lookup is binary search over 64-bit FNV-1a hashes (verified by `memcmp`).
   - Result: zero Bloom-filter false positives, zero wasted visits on globally common / locally absent tokens, and zero token comparisons in any inner geometry loop.

4. **Zero-Copy `mmap` & Zero Hot Allocations**:
   - Single persistent binary file (`GTHW` v1) with all sections 128-byte aligned.
   - `query` maps the file read-only and reuses a single `QueryWorkspace` (top-`k` max-heap, BFS min-heap, DFS stack, ASCII output buffer) across all queries.
   - `k=1` uses a register-only fast path; `k=0` (unlimited radius) uses a heap-free DFS.

5. **Zero-Table 6-Face Gnomonic Cube Code in Base-94 (`encode` / `decode`)**:
   - Uses all 94 printable non-whitespace ASCII characters (`!`..`~`, 33..126).
   - Code length $L \in \{1..9\}$ self-describes precision with zero header bits and **0 bytes of decoder tables** ($S(L) = \lfloor\sqrt{94^L / 6}\rfloor$ computed in `constexpr` integer arithmetic).
   - Achieves the information-theoretic minimum uniform-sphere character count in base-94 for all three target precisions: **4 chars** (10 km), **6 chars** (100 m), **7 chars** (3 m).

## Correctness Argument

1. **Exact Pruning Guarantee**:
   - Every point's float32 unit vector $(p_x, p_y, p_z)$ satisfies $\text{min}_a \le p_a \le \text{max}_a$ for $a \in \{x, y, z\}$. By monotonicity of IEEE-754 float32 subtraction, `max`, multiplication, and FMA on non-negative terms, $d^2_{\text{box}}(q, B) \le d^2_{\text{f32}}(q, p)$ holds exactly for every point $p \in B$.
   - Each float32 unit-vector component differs from exact double precision by at most $2^{-24} \approx 5.96 \times 10^{-8}$, so $\|u_{\text{f32}} - u_{\text{f64}}\|_2 \le \sqrt{3}\cdot 2^{-24} \approx 1.04 \times 10^{-7}$ and $|c_{\text{f32}} - c_{\text{f64}}| \le 2.08 \times 10^{-7}$.
   - All pruning comparisons use `thresh_c2 = (c_limit + 2.0e-6)^2` (~10× the worst-case rounding error, ~12.7 m chord slack). Therefore no true candidate within `radius` or within the current $k$-th exact distance (including exact-distance ties) can ever be pruned.
2. **Exact Ranking & Canonicalization**:
   - Every surviving candidate is scored using IEEE-754 `double` canonical haversine (`R = 6371000 m`), canonicalizing longitude `+180 == -180` and pole longitudes (`|lat| == 90`), with strict `(distance, numeric_id)` ordering.
3. **Guaranteed `encode`/`decode` Error Bound**:
   - On a unit cube face $(u, v) \in [-1, 1]^2$, the gnomonic projection $\hat{p}(u, v) = (1, u, v)/\sqrt{1 + u^2 + v^2}$ has $\|\partial_u \hat{p}\|, \|\partial_v \hat{p}\| \le 1$ everywhere (maximum 1.0 at face centers, strictly smaller toward edges/corners).
   - Thus every point in an $S \times S$ face cell is within great-circle distance $R\sqrt{2}/S$ of the cell center:
     - $L=4, S=3{,}607 \implies d_{\max} \le 2{,}498\text{ m} \le 10{,}000\text{ m}$
     - $L=6, S=339{,}084 \implies d_{\max} \le 26.57\text{ m} \le 100\text{ m}$
     - $L=7, S=3{,}287{,}546 \implies d_{\max} \le 2.741\text{ m} \le 3\text{ m}$
   - No pole or date-line singularities exist because poles lie at the centers of faces $\pm z$ and the date line lies at the center of face $-x$.

## Measured Costs (Apple M4, macOS ARM64, clang 21)

Dataset: 75% city Gaussian cluster (SF) + 25% uniform sphere; tokens 80% `coffee`, 19% `ramen`, 1% `rare` (same distribution as `arena/judge.py`). Timings are interactive persistent pipe round-trips from Python (`bench.py`), including pipe I/O.

| Metric | $N = 100{,}000$ | $N = 1{,}000{,}000$ |
|---|---:|---:|
| Build time | 0.051 s | 0.589 s |
| Index size | 5.39 MB (53.9 B/pt) | 53.59 MB (53.6 B/pt) |
| Build peak RSS | 18.51 MB | 173.28 MB |
| Process open + 1st query | 2.39 ms | 2.82 ms |
| Batch 1000× (`k=10, all`) | 8.8 µs/q (RSS 5.19 MB) | 7.7 µs/q (RSS 16.43 MB) |
| `k=1, all` (p50 / p95 / p99) | 8.0 / 11.0 / 12.9 µs | 9.7 / 14.0 / 16.7 µs |
| `k=10, all` (p50 / p95 / p99) | 7.4 / 11.2 / 15.1 µs | 9.6 / 13.6 / 15.9 µs |
| `k=10, coffee` (80%) | 9.5 / 12.4 / 14.6 µs | 12.0 / 15.7 / 17.0 µs |
| `k=10, ramen` (19%) | 9.1 / 11.2 / 12.4 µs | 10.8 / 13.6 / 15.7 µs |
| `k=10, rare` (1%) | 8.5 / 10.0 / 11.3 µs | 9.0 / 12.2 / 12.9 µs |
| `k=10, missing` | 6.5 / 7.7 / 8.4 µs | 6.8 / 7.8 / 8.3 µs |
| `k=100, r=50km, all` | 18.6 / 22.7 / 23.5 µs | 22.3 / 26.9 / 27.9 µs |
| `k=0, r=1km, all` (~30k+ hits @ 1M) | 65.3 / 172.8 / 199.7 µs | 583.5 / 1776.0 / 1943.8 µs |

`encode` / `decode` (0 bytes decoder tables; 6,048-point stress test):
- `3 m`: **7 chars**, max observed error `2.741 m`
- `100 m`: **6 chars**, max observed error `26.57 m`
- `10000 m`: **4 chars**, max observed error `2364.4 m`

## Counterexamples, Failure Modes, and Limits

1. **Multi-token records (future schema change)**: The ~53.6 B/pt index size relies on each place having a single token (disjoint partitioning). If records carried $M$ tags each, per-token QBVHs would grow by $\sim 17 M$ bytes/point; multi-tag datasets would need a hybrid (per-token trees only for frequent selective tokens + Bloom/inverted postings for the rest).
2. **Dense `k=0` radius scans**: At 1M points in a tight Gaussian cluster, `k=0, r=1km` matches tens of thousands of points; latency (~0.6–1.9 ms) is dominated by exact double-precision `sin`/`cos`/`asin` per hit, `std::sort`, and ASCII formatting rather than tree traversal.
3. **Float32 chord slack (~12.7 m)**: If thousands of distinct points sit in an annulus within 12.7 m of the $k$-th boundary (e.g., dense duplicates or a tight synthetic ring), all of them pass the SIMD float32 filter and fall through to double-precision refinement. Correctness is unaffected, only speed degrades toward scalar refinement.
4. **Point count cap**: Internal leaf/point indices use 31-bit unsigned offsets (`LEAF_BIT` occupies bit 31), capping a single index file at $2^{31}-1$ (~2.14 billion) points.
5. **Uniform-entropy human codes**: The base-94 gnomonic cube code uses all printable ASCII symbols (including punctuation) and uniform precision across land and ocean. It cannot shorten hotspot addresses below the uniform-sphere entropy bound, is not designed for voice dictation or typo detection, and has a floor of $L=9$ (~0.029 m) if sub-centimeter precision is requested.
6. **Non-ARM64 portability**: On x86_64/other CPUs, NEON intrinsics cleanly fall back to portable 4-wide loops, though without explicit AVX2 intrinsics.

## How to Reproduce

From the repository root (`/Users/eleven/dev/geotrie2`):

```sh
# 1. Compile ./run from source
./entries/hardware-neon/prepare

# 2. Run public smoke judge
python3 arena/judge.py entries/hardware-neon

# 3. Run unit & edge-case tests (poles, date line, 64-bit IDs, duplicates, stress encode/decode, streaming flush)
python3 entries/hardware-neon/test_hardware_neon.py -v

# 4. Run 100k & 1M scale benchmark
python3 entries/hardware-neon/bench.py --sizes 100000 1000000
```
