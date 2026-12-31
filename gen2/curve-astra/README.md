# curve-astra

Exact nearest ten on ARM64. The 100k development run **misses 10×**. Median gains were 3.7–5.0×. Road p99 regressed.

## Layout and query

Curve Opus's fitted cuts kept plain queries down to 1.71 blocks on average in its generation 1 sphere trial, but each block still held 64 rows and locating the right blocks required a search. Trie Opus's measured boxes helped much more than deriving bounds from addresses, yet a prefix could still split nearby points. Here the spatial order serves the fallback. The fast path pays memory at build time to overlap neighborhoods across cuts.

1. Recursively split the widest XYZ axis near a large gap in the middle quarter of ranks. Keep tight double boxes and reorder a private copy into contiguous leaves of up to 20 points. A two-hemisphere XY table jumps over splits shared by a projected square. Follow the remaining float cuts to just one leaf. This is a prediction and can be wrong without affecting correctness.
2. For each leaf box midpoint c, precompute its nearest 73 points. Store the first 32 in a contiguous structure of arrays, the next 40 as indices, and the distances to the first excluded point after 32, 40, …, 72 candidates. A missing boundary is infinity.
3. Evaluate 32 double squared distances in API order. A NEON sorting network uses monotone nonnegative float keys with five low bits replaced by the slot. Check the ten adjacent pairs through rank 11 for equal distance buckets. Any ambiguity goes to full double search with ID tie breaks. Otherwise the ten slots are in exact order.
4. If the distance from q to c plus the current tenth distance is strictly below a stored boundary, the triangle inequality excludes every later candidate. The comparison adds 1e-13 to the left. For unit inputs all component differences are bounded by 2, and the norm of the rounded differences, three squares, two additions and square root differs from the real norm by under 1e-14 in double, including underflow at tiny distances. The margin covers all three norms and their sum. Scan additional groups of eight only as needed.
5. If no certificate applies, restart from the root with the packet's tenth squared distance as an upper bound, or use near-first heap search for very distant origins. Clamping to measured XYZ boxes gives monotone lower bounds in the same arithmetic. Equality stays eligible at query time. No query state survives.

## Evidence

From repo root on Apple Silicon with the arena header installed, run
```sh
sh arena/gen2/run.sh curve-astra 100000 42
cd gen2/curve-astra
sh test.sh -DTREE_ONLY
sh test.sh -DNO_GRID
sh test.sh
export TMPDIR="$PWD"
clang++ -O2 -std=c++20 -mcpu=native -ffp-contract=off -fsanitize=address,undefined -I../../arena/gen2 check.cpp -o check
./check
clang++ -O3 -std=c++20 -mcpu=native -ffp-contract=off -I../../arena/gen2 measure.cpp ../../arena/gen2/control.cpp -o measure
./measure
```

The public run passed the tie gate, all 36,000 independent queries and the repeated timed pass. Times below are ns, with the best nanoflann leaf size selected separately per percentile. See public.csv.

| Shape | Build ms | Entry p50 / p99 | Nano p50 / p99 | Entry mean | Extra B/row |
|---|---:|---:|---:|---:|---:|
| Sphere | 54.0 | 166 / 959 | 708 / 1250 | 190 | 126.41 |
| Urban | 50.5 | 167 / 1125 | 833 / 1375 | 245 | 124.66 |
| Roads | 40.7 | 125 / 1000 | 458 / 708 | 139 | 125.32 |

Separate same-seed ablation, mean ns per call. All variants build the same index. TREE_ONLY searches measured boxes without packets. NO_GRID routes from the root to a packet. Host contention and 42 ns clock ticks make small differences unreliable.

| Shape | tree.csv | no-grid.csv | routed.csv |
|---|---:|---:|---:|
| Sphere | 724 | 289 | 181 |
| Urban | 696 | 470 | 271 |
| Roads | 570 | 176 | 164 |

The sanitizer test compared 100,000 random selection networks to full sort and 33,000 queries to exhaustive double/ID ranking across sizes 10–10,007, including tiny clusters, poles, seam crossings, coincident sites and exact site origins. No failures. The memory helper includes the arena driver with a renamed main to reuse its sampler, which can produce a missing-return warning in the unused renamed function.

## Costs and limits

With m leaves and grid side s, extra steady allocation is about 32n + 1288m + 8s² bytes plus vector metadata and allocator overhead. The table above uses vector capacities and the index object, excluding allocator overhead. The caller's live array adds 32 B/row for totals of 158.41, 156.66 and 157.32 B/row. No references to that array remain after build. Temporary construction also uses a permutation and growing vectors. Unusually small leaves can exceed the memory target. Million-row measurements are left to the parent run.

A far origin, a sparse gap or a tie can force a second search. Worst-case query cost is linear, including identical points. Neighborhood construction can approach quadratic if box pruning fails repeatedly. For filters, keep per-leaf token summaries and a packet eligibility mask. Use the tenth **eligible** distance in the certificate, searching the filtered tree if fewer than ten qualify or the bound fails. Rare filters would benefit from their own spatial postings.
