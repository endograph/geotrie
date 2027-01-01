# Curve Lab — `neon`

Deterministic, hardware-aware, data-adaptive spatial order implemented in
[entry.cpp](entry.cpp) (C++20,
zero mutable global state, single-threaded, `<= 36 KiB observed` per model).

## 1. Design & Algorithm

Every bijection between `[0, 2^32 - 1]^2` and `[0, 2^64 - 1]` whose every
`depth`-bit prefix (`0..64`) covers an exact axis-aligned rectangle of area
`2^(64 - depth)` is isomorphic to a binary dyadic BSP tree where each internal
node chooses `(axis in {X, Y}, polarity in {0, 1})`.

`neon` compiles a **Seam-Weighted Quad-DP** tree into a compact 4-byte flat
node array accelerated by **pre-folded L1-resident prefix tables** and
**compile-time 4-level Hilbert LUTs**:

1. **Adaptive Quadtree & Seam Weighting (`compile`)**:
   - Partitions the input points best-first (max-heap by point count, deterministic
     tie-breaking, capped at `4096` quad nodes / `leaf_min = max(64, n / 1500)`).
   - At each internal square, measures the 4 internal seam weights
     (`bottom: BL-BR`, `top: TL-TR`, `left: BL-TL`, `right: BR-TR`) by combining
     training disk crossings (`disk_intersects_box` on both sides of the seam)
     with data seam-band density (`|coord - mid| <= r_band`) for distribution-shift
     robustness. Seams touching an empty quadrant receive weight `0`.

2. **Exact Bottom-Up 8-State Quad-DP (`run_quad_dp`)**:
   - Evaluates all 8 directed U-shape quadrant orderings (all 4 broken-seam
     choices x 2 traversal directions), enforcing honest entry/exit corners
     (`kStateIn[s0] == kStateIn[st]`, `kStateOut[s3] == kStateOut[st]`) via an
     exact 3-step 8-state Viterbi chain across `q[0] -> q[1] -> q[2] -> q[3]`.
   - Exact edge-adjacent Hilbert touches (`L1 = 1` on the 4x4 corner grid) have
     penalty `0`; discontinuous jumps incur penalty `2.5x` (`L1 = 2`) or `5.0x`
     (`L1 = 3`) times the crossed seam weight, so discontinuities are taken
     primarily across empty or very sparse seams.

3. **Peephole Hilbert Subtree Collapsing**:
   - A bottom-up pass collapses any internal quad node whose 4 children are
     leaves matching the exact standard Hilbert child orientations into a single
     fast LUT leaf. On uniform data, the entire tree collapses to **1 node**
     (`32,796` bytes including prefix tables).

4. **Hardware-Aware Pre-Folded L1 Prefix Tables & 4-Level Hilbert LUTs**:
   - `enc_lut[4096]` (`64 x 64` grid, `16 KiB`) and `dec_lut[4096]` (top 12 key
     bits, `16 KiB`) pre-fold **all** paths to exact depth 12 (`cx = cy = 6`),
     including pre-encoding/decoding through Hilbert leaves encountered above
     depth 12.
   - When `bit 31` (`kLeafBit`) is set in `enc_lut` or `dec_lut`, `encode` /
     `decode` / `bounds(depth >= 12)` perform **zero** `nodes[]` loads and jump
     directly into a specialized unrolled 26-bit 4-level Hilbert LUT tail
     (`enc4`/`dec4`, `2 KiB` each in `.rodata`).

## 2. Measured Performance & Comparison

Measured on Apple M4 (`arm64`, single CPU, `clang++ -std=c++20 -O3 -mcpu=native
-ffp-contract=off`) via `sh arena/curves/run.sh neon 50000 42`:

| Shape   | Curve   | Queries | Compile (ms) | Bytes  | Encode (ns) | p95 Pages | p95 Runs | p95 Search (ns) | p95 span16 |
|---------|---------|---------|-------------:|-------:|------------:|----------:|---------:|----------------:|-----------:|
| uniform | morton  | matched |            0 |      0 |        1.35 |         9 |        4 |            1292 |          1 |
| uniform | hilbert | matched |            0 |      0 |       29.89 |         6 |        3 |             958 |          1 |
| uniform | **neon**| matched |         1.29 | 32,796 |    **4.65** |     **6** |    **3** |         **917** |      **1** |
| uniform | morton  | shifted |            0 |      0 |        1.35 |        18 |        6 |            2750 |          1 |
| uniform | hilbert | shifted |            0 |      0 |       29.89 |        14 |        4 |            2166 |          1 |
| uniform | **neon**| shifted |         1.29 | 32,796 |    **4.65** |        15 |    **4** |        **2125** |      **1** |
| cities  | morton  | matched |            0 |      0 |        1.35 |        35 |        7 |            4625 |          1 |
| cities  | hilbert | matched |            0 |      0 |       29.76 |        34 |        5 |            4167 |          1 |
| cities  | **neon**| matched |         2.91 | 33,444 |    **4.51** |    **33** |    **5** |            4250 |      **1** |
| cities  | morton  | shifted |            0 |      0 |        1.35 |        40 |        6 |            5167 |          1 |
| cities  | hilbert | shifted |            0 |      0 |       29.76 |        38 |        5 |            4708 |          1 |
| cities  | **neon**| shifted |         2.91 | 33,444 |    **4.51** |    **38** |    **5** |            4791 |      **1** |
| roads   | morton  | matched |            0 |      0 |        1.36 |         7 |        4 |             917 |          1 |
| roads   | hilbert | matched |            0 |      0 |       30.14 |         5 |        2 |             750 |          1 |
| roads   | **neon**| matched |         1.93 | 35,748 |    **4.48** |     **5** |    **2** |         **708** |      **1** |
| roads   | morton  | shifted |            0 |      0 |        1.36 |        15 |        6 |            1916 |          1 |
| roads   | hilbert | shifted |            0 |      0 |       30.14 |        13 |        4 |            1625 |          1 |
| roads   | **neon**| shifted |         1.93 | 35,748 |    **4.48** |    **13** |    **4** |        **1625** |      **1** |
| coast   | morton  | matched |            0 |      0 |        1.34 |        25 |        7 |            3417 |          1 |
| coast   | hilbert | matched |            0 |      0 |       29.80 |        21 |        5 |            2792 |          1 |
| coast   | **neon**| matched |         2.49 | 33,540 |    **4.45** |        22 |    **5** |            2959 |      **1** |
| coast   | morton  | shifted |            0 |      0 |        1.34 |        41 |        8 |            5334 |          1 |
| coast   | hilbert | shifted |            0 |      0 |       29.80 |        38 |        6 |            4791 |          1 |
| coast   | **neon**| shifted |         2.49 | 33,540 |    **4.45** |    **38** |    **6** |            4917 |      **1** |

Additional standalone codec costs from [test_bench.cpp](test_bench.cpp) (`n = 50,000`):
- **Encode**: `4.4–4.6 ns/op` (**6.5x faster** than the driver's iterative Hilbert)
- **Decode**: `6.6–6.7 ns/op`
- **Bounds (all depths 1..64)**: `8.2–9.4 ns/op`
- **Model footprint**: `32.0–35.0 KiB` (28x below the `1 MiB` target)
- **Compile time**: `1.3–2.9 ms`

## 3. Measured Ablation: Discontinuity Penalty (`corner_step_penalty`)

We ablated the Quad-DP discontinuity penalty `pen` (for `L1 = 2` corner jumps;
`L1 = 3` is `2 * pen`) on `n = 50,000, seed = 42` (`arena/curves/driver.cpp`):

| `pen` setting           | `cities` (m/s pg, run) | `roads` (m/s pg, run) | `coast` (m/s pg, run) | Avg Bytes |
|-------------------------|------------------------|-----------------------|-----------------------|----------:|
| `0.5` (aggressive)      | 34/39, 5/5             | 5/13, 3/4             | 21/39, 6/6            |    34,722 |
| `1.5` (moderate)        | 33/38, 5/5             | 5/13, 2/4             | 22/38, 5/6            |    33,930 |
| **`2.5` (selected)**    | **33/38, 5/5**         | **5/13, 2/4**         | **22/38, 5/6**        | **33,882**|
| `100.0` (empty-seam)    | 34/38, 5/5             | 5/12, 2/4             | 22/38, 5/5            |    33,624 |

**Takeaway**: Aggressive local discontinuities (`pen = 0.5`) save 1 page on
`coast` matched (`21`) but break continuity across populated seams, hurting
`p95_runs` (`roads` `2 -> 3`, `coast` `5 -> 6`) and `cities` under shift
(`38 -> 39`). Higher penalties (`2.5–100`) restrict discontinuities to empty or
near-empty seams, preserving Hilbert's low run counts and shift stability.

A second hardware ablation (pre-folding depth-12 Hilbert leaves directly into
`enc_lut`/`dec_lut` vs stopping at the tree leaf) reduced `encode_ns` from
`7.9–11.2 ns` down to `4.45–4.65 ns` (**~2.2x speedup**) and `decode_ns` from
`11.2 ns` to `6.6 ns`.

## 4. Verification & Independent Tests

[test_bench.cpp](test_bench.cpp)
verifies:
- **Inversion & bijection**: all corners/edges (`0, 1, 2, 2^31-1, 2^31, 2^32-2,
  2^32-1`), input samples, and `50,000` random 64-bit keys across empty space.
- **Prefix coverage & boundaries**: all 65 depths (`0..64`), exact area
  `2^(64 - depth)` in 128-bit arithmetic, unused low-bit invariance, sibling
  complementarity (flipping bit `64 - depth` yields the exact complementary half),
  and exhaustive enumeration of all `2^(64 - d)` points for `d = 58..63`.
- **Edge cases & determinism**: `n = 0`, `n = 1`, 200 duplicate points,
  identical recompilation byte-for-byte, and `bytes(m) <= 1 MiB`.

## 5. Limitations

- **Square-prefix rigidity (`p95_span16 = 1`)**: Restricting the Quad-DP to
  balanced `2x2` square splits guarantees optimal depth-16 prefix resolution
  (`p95_span16 = 1`), but prevents cutting elongated 1D corridors purely along
  their major axis (`X, X, X` or `Y, Y, Y`). Earlier prototypes with unbounded
  non-square splits cut single-corridor `p95_pages` by 27% and `p95_runs` by
  67%, at the cost of `p95_span16 = 8–16`.
- **Modest locality gains over Hilbert**: Across multiple seeds, square-prefix
  Quad-DP tracks Hilbert within ±1 page/run on `uniform`, `cities`, `roads`,
  and `coast`, delivering its largest advantage in encoding throughput (6.5x
  faster than iterative Hilbert) and `O(1)` L1-cached prefix bounds.

## 6. Serialization, Versioning & Extension to Earth

### Serialization & Versioning
Because `enc_lut` and `dec_lut` are deterministic functions of `nodes`, an
immutable on-disk format only needs to persist the compact `nodes` vector:
- **Header (16 bytes, little-endian)**: `magic[4] = "NEON"`, `uint16_t version = 1`,
  `uint16_t flags`, `uint32_t node_count`, `uint32_t crc32`.
- **Payload**: `node_count * 4` bytes of packed `uint32_t` nodes (typically
  `4 bytes` on uniform data up to `~3 KiB` on complex datasets — < 4 KiB on disk).
- **Deserialization**: validate magic/version/CRC, bounds-check every
  `child0_idx + 1 < node_count` and acyclicity (DAG/tree check), then call
  `compile_prefix_tables()` (~0.05 ms) to reconstruct the `32 KiB` L1 LUTs.
  Forward-incompatible changes bump `version`; optional new leaf modes use `flags`.

### Extension to Earth
The 32-bit planar domain is directly reusable as a **cubed-sphere face** (e.g.,
S2 quadratic/tangent projection onto the 6 faces of a unit cube):
- **Key layout**: top 3 bits encode `face in {0..5}` (64-bit key = `(face << 61)
  | face_key`, using 30.5 bits per axis, or a 61-bit per-face key; alternatively
  a 64-bit per-face key paired with a 1-byte face ID in a 72-bit index key).
- **Per-face models**: compile 6 independent `Model*` instances (one per face,
  total `~200 KiB`), naturally adapting ocean faces (collapsing to 1 node) vs
  continental faces.
- **Cross-face continuity**: order the 6 cube faces along a Hamiltonian cycle on
  the cube (like S2) and fix each face's root DP boundary constraint `(in_corner,
  out_corner)` to match the shared cube-edge corners of its predecessor and
  successor faces, minimizing contiguous runs across face boundaries.
