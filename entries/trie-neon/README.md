# GeoTrie2 · `entries/trie-neon`

**Hypothesis:** *The encoding itself is the spatial index; exact nearby search is prefix branch-and-bound.*

## 1. Architectural Bet & Revision

`trie-neon` uses a single 63-bit spherical Hilbert encoding from human-readable address all the way to on-disk storage layout and trie topology:

1. **Spherical Projection & 63-Bit Key**
   - Canonicalize coordinates (`lon == 180` → `-180`, poles `|lat| == 90` → `(0, 0, ±1)`), project onto the 6 cube faces, and apply the `atan` warp $s = \frac{1}{2} + \frac{2}{\pi}\arctan(u) \in [0, 1]$ to equalize cell radii across each face (zero lookup tables).
   - Map `(s, t)` on a $2^{30} \times 2^{30}$ grid through a 30-level (60-bit) 2D Hilbert curve bijection, forming a 63-bit key: `[face: 3 bits (62..60)][hilbert60: 60 bits (59..0)]`.

2. **Prefix-Aligned Base-64 Human Code (`encode` / `decode`)**
   - Uses an ASCII-sorted, URL-safe 64-character alphabet (`-0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_abcdefghijklmnopqrstuvwxyz`, 64 bytes total, no external tables).
   - Character 0 encodes `key >> 57` (`face` + top 3 Hilbert bits, 48 values); each subsequent character encodes the next 6 Hilbert bits.
   - Because any odd-bit prefix $b = 6c - 3$ of a 2D Hilbert curve is always two edge-adjacent sub-squares (a clean $2\times 1$ or $1\times 2$ rectangle), decoding averages the two half-square centers in `(s, t)` space and projects back to `(lat, lon)`.
   - **Exact prefix alignment:** Every 10 km code (4 chars, 21 Hilbert bits) is an exact prefix of its 100 m code (6 chars, 33 Hilbert bits), which is an exact prefix of its 3 m code (8 chars, 45 Hilbert bits). ASCII lexicographic order equals 63-bit Hilbert integer order.
   - Guaranteed worst-case center-to-corner great-circle error across all faces and both orientations:
     - **4 chars**: $\le 6.10\text{ km}$ (target `10000 m`)
     - **6 chars**: $\le 95.5\text{ m}$ (target `100 m`)
     - **8 chars**: $\le 1.51\text{ m}$ (target `3 m`)

3. **On-Disk Index: Compressed Prefix Trie + Two Pragmatic Revisions**
   - All records are sorted globally by `(hilbert_key, id)` into a single immutable, `mmap`-able binary file (`GTRIE2N1`) with hot/cold Structure-of-Arrays columns: hot `float xyz[3]` (12 B/pt) separated from cold `double lat`, `double lon`, `uint64_t id` (24 B/pt).
   - A **path-compressed binary prefix trie** (crit-bit / Patricia trie, `LEAF_SIZE = 64`) is built directly over the sorted 63-bit Hilbert keys: every internal node splits at the highest differing bit between its leftmost and rightmost keys, so trie depth is bounded by 63 even under extreme skew, and duplicate-key clusters (`keys[start] == keys[end-1]`) terminate cleanly in a single leaf.
   - **Revision 1 — Tight 3D AABBs on prefix nodes instead of pure cell-geometry bounds:** Pure prefix-cell bounds cost ~40 FLOPs per node and are loose in sparse regions (a continent-sized prefix with 2 points in one corner). Storing a 24-byte `float[6]` AABB per compressed trie node costs only ~0.75 B/pt while giving 6-compare lower bounds that tighten immediately around actual descendant points.
   - **Revision 2 — Per-token compressed prefix tries over Hilbert-ordered postings:** Because each point carries exactly one token, $\sum_t \text{df}[t] = N$. Storing `uint32_t posting_rows[N]` (4 B/pt) sorted in Hilbert row order plus a compressed prefix trie per token with $\text{df}[t] > 64$ adds only ~5.2 B/pt total across all tokens, while guaranteeing **0% token-mismatch leaf scans** for common, rare, missing, and globally-common/locally-absent queries alike.

## 2. Correctness Argument

- **Exact metric & canonicalization:** Final candidate scoring, radius filtering (`d <= radius`), and `(distance, id)` tie-breaking use the exact IEEE-754 `double` haversine formula on original `(lat, lon)` with sphere radius $R = 6{,}371{,}000\text{ m}$, canonicalizing `lon == 180` to `-180` and handling pole latitudes `|lat| == 90` directly.
- **Zero false pruning:**
  - Squared chord distance $c^2 = 4\sin^2(\theta/2)$ is strictly increasing with central angle $\theta \in [0, \pi]$.
  - Every leaf AABB is expanded outward by `1e-6f` on all 6 faces, strictly enclosing the exact `double` unit vectors of all descendants. Internal AABBs are exact unions of children.
  - AABB pruning compares `double` query vector distance against $c^2 + 10^{-10}$, and leaf `float32` `xyz` pre-filtering compares against $(c + 2\times 10^{-6})^2$ (covering worst-case `float32` rounding error $\le 3\times 10^{-7}$ with >6× margin, including `radius = 0`).
- **Exact stopping condition:** Best-first branch-and-bound pops nodes in ascending `box_min_chord2` order and terminates only when `next_node.min_chord2 > aabb_limit(max_dist)` (strict inequality), ensuring exact distance ties with smaller IDs in other subtrees are never pruned.
- **Codec safety:** `encode` selects the shortest length whose global enclosing bound is $\le \text{max\_error}$, and verifies `exact_distance(input, decode(code)) <= max_error` as defense-in-depth.

## 3. Measured Costs & Performance

Measured sequentially on Apple Silicon (`arm64`, Apple Clang 21 `-O3 -std=c++20 -march=native`), persistent round-trip latency including Python pipe IPC, text parsing, formatting, and flush:

- **Prepare (`./prepare`):** `0.93 s` (single-file C++20 compilation, zero external dependencies).
- **Smoke judge (`arena/judge.py`):**
  - `n=2,000, seed=42`: PASS (104 queries, 60 codes), build `0.037 s`, index `90,032 B`, mean chars `{3: 8, 100: 6, 10000: 4}`.
  - `n=20,000, seed=99`: PASS (104 queries, 60 codes), build `0.017 s`, index `875,992 B` (`43.80 B/pt`).
- **Scale benchmarks (`tests/test_geotrie.py --bench`, 200 queries/workload, 75% city cluster + 25% uniform sphere):**

| Metric / Workload | N = 100,000 | N = 1,000,000 |
|---|---:|---:|
| Raw TSV input | 3.65 MB | 37.48 MB |
| Build time | 0.043 s | 0.335 s |
| Index size | 4.36 MB (43.64 B/pt) | 43.66 MB (43.66 B/pt) |
| Open + 1st query RT | 7.54 ms | 8.27 ms |
| `k=10` plain (`-`) p50 / p95 / p99 | 12.6 / 18.2 / 24.7 µs | 17.2 / 23.7 / 32.0 µs |
| `k=10` common (`coffee`) p50 / p95 / p99 | 12.6 / 15.9 / 20.2 µs | 16.4 / 22.5 / 29.5 µs |
| `k=10` rare (`rare`) p50 / p95 / p99 | 10.7 / 14.0 / 15.3 µs | 12.9 / 19.4 / 22.6 µs |
| `k=10` missing p50 / p95 / p99 | 6.4 / 9.3 / 9.8 µs | 6.0 / 8.8 / 10.5 µs |
| `k=100, r=50km` (`-`) p50 / p95 / p99 | 21.2 / 28.6 / 31.8 µs | 25.6 / 30.6 / 34.5 µs |
| `k=0, r=1km` (`-`) p50 / p95 / p99 | 78.0 / 208.6 / 247.7 µs | 771.4 / 2192.0 / 2488.1 µs |

## 4. Counterexamples, Failure Modes & Limitations

1. **Multi-token records (future schema shift):** Per-token prefix tries exploit the single-token-per-point invariant ($\sum_t \text{df}[t] = N$). If future places have $m$ tags each, `posting_rows` and per-token tries would grow by $m\times$; at large $m$, hybrid branch bitmasks / Bloom filters would be needed for common terms.
2. **Cube-face seam locality:** Hilbert curves are continuous within each of the 6 cube faces, but not stitched across face seams; queries sitting directly on a face edge (e.g. `lon = ±45°, ±135°`) traverse two face subtrees. Tight 3D AABBs still prune correctly and fast, but two branches are opened instead of one.
3. **Dense unlimited-`k` queries:** For `k=0, r=1km` in a 1M-point dense city cluster (~15k+ hits), runtime is dominated by exact haversine evaluation, sorting, and ASCII formatting of tens of thousands of IDs (~0.8–2.5 ms).
4. **Static immutable index & build RAM:** Updates require rebuilding the file. `cmd_build` buffers the raw input and working vectors in memory (~120 MB peak at 1M points); for 100M+ points, streaming/external sort would be required.
5. **No typo detection or population weighting in codes:** Codes are fixed-length per precision tier (`4 / 6 / 8` chars) with no check digit and no density-adaptive shortening (deliberately avoiding decoder tables and hotspot-shift regressions).
6. **32-bit row indices:** `posting_rows` and `TrieNode` indices use `uint32_t`, capping a single index file at $2^{32}-1$ (~4.29B) points.

## 5. How to Reproduce

From the repository root:

```sh
entries/trie-neon/prepare
python3 arena/judge.py entries/trie-neon
python3 entries/trie-neon/tests/test_geotrie.py
python3 entries/trie-neon/tests/test_geotrie.py --bench
```
