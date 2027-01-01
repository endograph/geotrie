# Generation 4 · `neon`

An independent, single-threaded, immutable C++20 nearby-search engine implementing `arena/gen4/api.h` for Apple arm64 (NEON SIMD, with scalar fallback).

## Architecture

`gen4/neon/entry.cpp` combines **packed SIMD bounding hierarchies (BVH4)**, **shared 24-bit modular stereographic rows (`Row4`) with a certified cube-face Atlas**, and **filter-aware term routing** in one immutable index—with no query caching, batching, threads, fixture detection, mutation, or build-time cache warming.

### 1. Filter-Aware Routing
Queries are dispatched via an open-addressing flat hash table (`TermSlot`, 24 B/slot, FNV-1a + Murmur64 finalizer, pointing directly into the caller's immutable `Tags::words` strings):
- **Unfiltered (`term.empty()`)** or **universal term (`df == n`)**: routed to `main_idx` (0 extra bytes for universal terms).
- **Absent term**: rejected in a single hash probe (`0–42 ns`).
- **Rare term (`df <= 64`)**: routed to a flat `SmallTermPool` (single leaf-local 16-bit quantized NEON scan; avoids per-term `SubIndex` vector overhead and heap fragmentation).
- **Medium / locally clustered term (`64 < df < 10% of n`)**: routed to a dedicated per-term **128-byte cache-line-aligned 4-way BVH4** with conservatively rounded float32 AABBs and leaf-local 16-bit quantized `HotBlock4`s (10 B/pt hot, 4 B/pt cold `orig_idx`).
- **High-frequency term (`df >= 4096` and `df >= 10% of n`)**: routed to a per-term **Shared-Row Certified Atlas** backed by a cold-only exact BVH4 fallback (drops `HotBlock4`s to save 10 B/pt).

### 2. Certified Shared-Row Cube-Face Atlas
- **Row layout (`Row4`, 40 B = 10 B/pt)**: Points are partitioned into two overlapping hemispheres (`z >= -0.05` North, `z <= +0.05` South, ~5% overlap to avoid equator seam branching), ordered by a recursive widest-axis 2D KD-tree aligned to 4-point row boundaries, and stored as 24-bit modular stereographic `(s, t)` coordinates (`period = 2.2 / 8 = 0.275`, `step = 1.639e-8`, conservative 3D error radius `2.7e-8`) plus `uint32_t id[4]`.
- **Directory**: A `6 × G × G` cube-face root grid (`G = 64` at 100K, `128` at 1M) descending into 4-byte binary midpoint split nodes (`axis`, `shift`, `child_pair_base`). Populated cells get 80% of the node budget; empty cells (e.g. off-road) get the remaining 20%.
- **Inline run records**: Each certified cell stores its hemisphere, run count, and run descriptors `(len, start_row)` contiguously in `records` (≤ 16 rows / ≤ 64 points), issuing parallel `__builtin_prefetch` on all runs before the query's stereographic projection.
- **NEON evaluation**: Unpacks 4 × 24-bit modular integers via a single `vqtbl1q_u8` (`tbl`), computes signed 24-bit modular differences, evaluates squared chord distances using `vrecpeq_f32` + Newton refinement, extracts the top-12 via a zero-mask parallel 16-element bitonic sort/merge tree (`vtrn1q_u32`), and verifies adjacent error intervals in NEON registers.

### 3. Exactness Guarantees
- **Candidate completeness (4-corner cone dominance)**: Every unit query `q` inside a cube-face rectangle `C` is a non-negative linear combination of `C`'s 4 normalized corners `V[0..3]` (padded by `1e-11` for projection rounding). A point `p` is excluded from `C` only when 10 distinct witness points strictly beat `p` at all 4 corners (`dist2(V[k], w) + 1e-12 < dist2(V[k], p)`). Because any radius-filtered top-10 is a subset of the unfiltered top-10, the same certified cell answers both `nearest` and finite-`radius` queries exactly.
- **No modular wraparound**: Every lane of every row included in a certified cell is explicitly verified at build time to lie within `0.46 × period` (`0.1265`) of all 4 cell corners.
- **Conservative refinement**: Both the Atlas (`STEREO_ERR_R = 2.7e-8`) and BVH4 (`leaf.err_r` computed from exact max quantization error + `1e-6 * diag`) check interval separation (`hi[i] < lo[i+1]`) and `radius2` straddling; any ambiguity refines with exact IEEE-754 `dist2(q.center, orig_pts[orig_idx])` (with `-ffp-contract=off`) and breaks ties by smaller `uint32_t id`. Non-unit queries or uncertified cells fall back transparently to exact BVH4.

---

## Verification & Methodology

- **Hardware**: Apple M4 (`arm64`), 128-byte cache lines, 16 MB L2, Apple clang 21.0.0 (`-O3 -mcpu=native -std=c++20 -ffp-contract=off`), macOS.
- **Adversarial & edge-case exactness**: `gen4/neon/test.cpp` checks **17,724 queries** against a brute-force `O(n)` oracle across `n ∈ {10, 11, 63, 64, 65, 257, 4096}`, covering cube-face seams, poles, equator/hemisphere overlap seams (`z = ±0.04, ±0.05`), 15-way coincident duplicates, 30-way equidistant rings, arbitrary IDs (`0`, `1`, `0x7FFFFFFF`, `0x80000000`, `0xFFFFFFFF`), duplicate tokens on the same point, negative/`-0.0`/`0.0`/exact-boundary/`+inf`/`NaN` radii, `SMALL_TERM_MAX` boundary (`df = 64` vs `65`), universal (`df = n`), locally clustered, absent/prefix/superstring terms, off-road origins, and non-unit queries. Passed **17,724 / 17,724** under `-fsanitize=address,undefined` with zero errors or leaks.
- **Official benchmark**: `sh arena/gen4/run.sh neon <n> 42 <shape>` run serially (one CPU at a time) on `sphere`, `urban`, and `roads` at `n = 100,000` and `n = 1,000,000`. All query kinds are randomly interleaved by the driver; 2,000 warmup queries per kind precede 10,000 individually timed queries. The M4 clock ticks in ~42 ns increments.

```sh
# Adversarial exactness under ASan + UBSan
clang++ -O2 -g -fsanitize=address,undefined -std=c++20 -ffp-contract=off \
    -Iarena/gen4 -Iarena/gen2 gen4/neon/test.cpp gen4/neon/entry.cpp -o gen4/neon/test_asan
./gen4/neon/test_asan

# Official benchmark (100K or 1M; sphere, urban, or roads)
sh arena/gen4/run.sh neon 100000 42 sphere
sh arena/gen4/run.sh neon 1000000 42 sphere

# Paired design comparison (Full Neon vs Single-Tree Bloom-BVH4)
clang++ -O3 -mcpu=native -std=c++20 -ffp-contract=off \
    -Iarena/gen4 -Iarena/gen2 gen4/neon/ablation.cpp gen4/neon/entry.cpp -o gen4/neon/ablation
./gen4/neon/ablation 100000 42
```

---

## Measured Results (Official Driver, Seed 42)

Ratios compare `entry` against the **fastest nanoflann leaf size (`8 / 16 / 32 / 64`)** for each metric individually.

### 100,000 Points

| Shape | Build (ms) | Extra B/pt (`entry` / `nano16`) | `nearest` p50 / p99 (ns) | `nearest` speedup | `radius` p50 / p99 | `common` p50 / p99 | `local` p50 / p99 | `rare` p50 / p99 | `offroad` p50 / p99 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **sphere** | 777 | **109.6** / 209.4 | 166 / 292 (vs 750 / 1333) | **4.52× / 4.57×** | 167 / 291 (vs 209 / 1208) | 167 / 250 (vs 167 / 1084) | 125 / 750 (vs 250 / 875) | 42 / 250 (vs 208 / 542) | — |
| **urban** | 1,709 | **126.0** / 202.3 | 250 / 1041 (vs 875 / 1458) | **3.50× / 1.40×** | 250 / 750 (vs 709 / 1417) | 500 / 1000 (vs 625 / 1250) | 625 / 1292 (vs 708 / 1500) | 83 / 333 (vs 208 / 500) | — |
| **roads** | 693 | **111.1** / 213.4 | 208 / 458 (vs 542 / 958) | **2.61× / 2.09×** | 208 / 417 (vs 458 / 916) | 208 / 375 (vs 334 / 834) | 458 / 1083 (vs 500 / 1083) | 125 / 667 (vs 292 / 667) | 208 / 1333 (vs 542 / 958) |

### 1,000,000 Points

| Shape | Build (s) | Extra B/pt (`entry` / `nano16`) | `nearest` p50 / p99 (ns) | `nearest` speedup | `radius` p50 / p99 | `common` p50 / p99 | `local` p50 / p99 | `rare` p50 / p99 | `offroad` p50 / p99 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **sphere** | **10.45** | **106.4** / 179.4 | 375 / 666 (vs 1625 / 2875) | **4.33× / 4.32×** | 375 / 625 (vs 750 / 2417) | 292 / 542 (vs 625 / 2208) | 458 / 1375 (vs 834 / 1875) | 375 / 1208 (vs 625 / 1291) | — |
| **urban** | **14.65** | **117.0** / 202.9 | 500 / 1750 (vs 1792 / 3083) | **3.58× / 1.76×** | 500 / 1666 (vs 1584 / 3000) | 458 / 1416 (vs 1375 / 2625) | 1041 / 1958 (vs 1667 / 3208) | 500 / 1250 (vs 750 / 1291) | — |
| **roads** | **5.48** | **105.4** / 180.9 | 375 / 1292 (vs 1125 / 1709) | **3.00× / 1.32×** | 375 / 1083 (vs 1041 / 1667) | 334 / 667 (vs 958 / 1666) | 833 / 1416 (vs 1209 / 2000) | 500 / 1417 (vs 667 / 1417) | 1291 / 1875 (vs 1250 / 1875) |

- **Targets met**: 100% exactness across all workloads and adversarial tests; extra memory strictly **≤ 128 B/pt** (105.4–117.0 B/pt at 1M, ~1.7× smaller than `nano16`); build time strictly **≤ 30 s/M** (5.48–14.65 s at 1M); faster than tuned nanoflann on almost every query type (`absent` is `0 / 42 ns`).
- **Target missed**: **Did NOT reach the 10× p50 / p99 target on unfiltered `nearest`** (achieved 3.0–4.5× p50 and 1.3–4.6× p99). See *Limitations* below for the root-cause breakdown.

---

## Design Comparison (Ablation: Filter-Aware Routed Atlas vs Single-Tree Bloom-BVH4)

`gen4/neon/ablation.cpp` runs a paired, same-process comparison at `n = 100,000` (seed 42, 6,000 interleaved queries per kind, cross-checked bit-for-bit) between:
1. **`neon_atlas_routed` (delivered)**: Shared-Row Certified Atlas + per-term BVH4s + `SmallTermPool`.
2. **`bloom_bvh4` (alternative)**: Single 128-byte packed SIMD BVH4 with 64-bit per-child Bloom masks + flat exact posting scans for rare terms (`df <= 512`), no Atlas and no per-term trees.

| Shape | Design | Build (ms) | Extra B/pt | `nearest` p50/p99 | `radius` p50/p99 | `common` p50/p99 | `local` p50/p99 | `rare` p50/p99 | `offroad` p50/p99 |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| **sphere** | `neon_atlas_routed` | 764 | 109.6 | **167 / 375** | **167 / 375** | **208 / 375** | **208 / 917** | 125 / 375 | — |
| **sphere** | `bloom_bvh4` | **16** | **37.2** | 666 / 1084 | 166 / 1000 | 208 / 1708 | 333 / 1250 | **83 / 250** | — |
| **urban** | `neon_atlas_routed` | 1,685 | 125.9 | **375 / 1250** | **375 / 917** | **542 / 1125** | 750 / 1583 | 209 / 500 | — |
| **urban** | `bloom_bvh4` | **20** | **33.0** | 708 / 1084 | 583 / 1083 | 875 / 1833 | **625 / 1250** | **166 / 334** | — |
| **roads** | `neon_atlas_routed` | 703 | 111.1 | **250 / 458** | **250 / 417** | **250 / 375** | 541 / 1083 | 208 / 708 | **250** / 1084 |
| **roads** | `bloom_bvh4` | **16** | **31.9** | 458 / 750 | 375 / 750 | 458 / 1000 | **458 / 875** | **125 / 542** | 458 / **709** |

**Key takeaway**: Filter-aware routing + Shared-Row Atlas wins decisively on `nearest` (up to 4.0×), `radius` (up to 2.7× p99), and `common` (up to 4.6× p99), at a ~3.3× memory and ~50× build cost. Notably, `bloom_bvh4` beat `neon_atlas_routed` on `urban`/`roads` `local` (64-bit Bloom masks prune non-matching geographic zones inside a single L2-resident tree) and on `rare` (direct exact double scan over ~24 postings avoids `HotBlock4` quantization overhead). A next iteration should combine `bloom_bvh4`-style flat exact scans for tiny posting lists (`df <= 32`) with the Shared-Row Atlas.

---

## Limitations & Why 10× Was Not Reached

1. **Cache pressure hypothesis**. Estimated hot rows (~11 MB), common-term atlases (~11 MB) and per-term BVH4s (~35 MB) together exceed the M4's 16 MB L2. Median sphere latency rose from 166 ns at 100K to 375 ns at 1M in the original trial. No hardware counters were recorded, so the time attributable to memory stalls is unknown.
2. **Candidate count**. Test tighter row clustering and a smaller sorting network to reduce the average number of rows processed from about 14 toward 8. Measure the impact on fallback frequency as well as latency.
3. **Off-road & dense urban p99**: On 1M `roads`, off-road origins (`+0.00025` from a dense line) often exceed `MAX_CELL_ROWS = 16` or the empty-cell node budget and fall back to exact double BVH4 (`1291 / 1875 ns`). On 1M `urban`, dense city centers occasionally hit the Atlas node budget (`p99 = 1750 ns`).
4. **Worst-case degeneracy**: Highly equidistant point clouds (> 64 ties) trigger the exact double BVH4 fallback (`O(n)` worst case if all `n` points are equidistant).

---

## Scaling to 10M Points (projections)

- **Memory**: Linear at ~105–117 B/pt (~1.05–1.17 GB extra at 10M, plus 320 MB caller `Point` input). All indices (`uint32_t` node/row/record indices) safely support 10M+ points (`2^24 = 16.7M` rows per hemisphere = 67M points per hemisphere; `2^25 = 33.5M` Atlas nodes).
- **Build time**: `O(n log n)` for BVH4 + `O(cells × log n)` for Atlas certification; at ~10 s per 1M points, 10M single-threaded would take ~110–160 s. To hit ≤ 30 s/M at 10M, `try_certify` should reuse corner BVH queries across adjacent cells or lower `MAX_CELL_ROWS` budget on cold cells.
- **Query latency at 10M**. Compare a single contiguous candidate run per cell against the current shared rows under mixed queries. The potential benefit is fewer scattered reads at the cost of duplicated candidates. Keep the filtered index fixed for this comparison.
