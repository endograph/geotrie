# GeoTrie2 for moving points

Can a live index beat a persistent SQLite R-tree on writes, searches and disk at the same time? How much does it cost over writing plain rows?

## Results

Across the [first run](first.md) and [repeat](repeat.md), median paired speedups over SQLite R-tree were 15.4× for median search and 2.87× for median write transaction latency. Checkpointed disk fell 71%, or 43% counting sampled peak database plus WAL. These are medians of 36 ratios across 18 distinct configurations tested twice.

Median transaction latency won 36/36 comparisons, p99 won 35/36, and write rate won 34/36. One repeat had a roughly 11× worse p99 than R-tree. Run again on an isolated host before making throughput or tail guarantees.

Against plain rows, median per-move time before commit increased 31% by paired ratio. Median whole transaction time increased about 1%. The tree used about 35 extra bytes per point in RAM. Median reopen through first query took 7.53 ms versus 0.48 ms for R-tree. This is promising for a resident working set with one writer. Test concurrent readers, recovery and a memory budget next.

## Design

SQLite owns the durable state. Store the latest integer coordinates once under a dense point ID. Build the spatial index in RAM when opening the database. Each ID has a direct reference to its leaf and slot. A move within the leaf overwrites one point. A longer move removes the old point by swapping in the last row, then inserts along the new path. Split above 64 points and merge at 24 to avoid repeatedly rebuilding a cell near the threshold. No global repacking during writes.

This quadtree follows pairs of coordinate bits, equivalent to Morton prefixes. It needs no global sorted array. Search visits the containing quadrant first, pruning any cell whose closest possible point exceeds the current distance bound. After ten hits, the tenth distance tightens the bound. Equal distances remain eligible so lower IDs can win. Coincident points in a minimum-size cell can still force a linear scan.

## Measurement contract

- Apple M4, system SQLite, 100,000 initial points on a 104.8576 km square with integer decimeters. Exact planar top ten inside an inclusive 100 m, 500 m or 2 km radius, ordered by squared distance then ID. No spherical distances, polygons or text filters.
- 80% moves, 10% deletes, 10% new positions reusing deleted IDs. Local moves shift each axis by up to 30 m. Cluster traffic draws 90% of initial positions, new points and query centers from 16 patches of 4 km per side. Jump traffic relocates points uniformly across the square. Other local traffic starts uniformly.
- 1,000 transactions of 64 changes with 16 searches after each, or 3,000 individual commits each followed by one search. Each run rotates engine order across three seeds. The repeat uses the same traces. These are synthetic, serial, warm-cache trials on a shared machine with variable load. Treat timing variations, especially tails, as provisional.
- All use SQLite WAL, synchronous FULL, a 16 MiB cache target and automatic checkpoint at 1,000 pages. Plain and hybrid use the same primary-key table. R-tree stores points directly in rtree_i32 using INSERT OR REPLACE. We time both box filtering and distance-ordered traversal for every R-tree search, in that order, using the faster percentile for each comparison. Hybrid searches avoid SQL entirely. Plain scans only sampled queries. The engines do different amounts of interleaved read work.
- Write rate divides mutations by total transaction time plus a final truncating checkpoint, excluding searches and validation. Transaction latency includes begin through commit. Individual mutation timings exclude commit. Disk measures the checkpointed main file. Peak samples main file plus WAL after commits, excluding shared memory. RAM counts hybrid tree structures and vector capacity only, excluding SQLite caches and allocator overhead. Reopen includes the first search with a warm filesystem.
- Every indexed search must agree across all three search paths. Every 101st query is also checked by scanning the live state. After reopening we verify all stored rows, a search and 20 zero-radius probes. The separate randomized test compares against an independent full sort.
- Single owner and no concurrent readers. The tree changes before commit. A failed transaction must discard the tree and reopen. This harness exits on error. It does not test crash recovery, multiple writers, reader isolation, sustained saturation or data exceeding RAM. Sparse IDs would need an extra mapping.

## Reproduce

Run in this directory with Clang C++20, SQLite with R-tree support, and Python 3.

```sh
clang++ -std=c++20 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all test.cpp -o /tmp/geotrie2-mutable-test
/tmp/geotrie2-mutable-test
sh run.sh > /tmp/batch.csv
sh run.sh 100000 1 3000 > /tmp/single.csv
python3 report.py /tmp/batch.csv /tmp/single.csv
```

Arguments are initial point count, changes per transaction and transaction count. Raw CSV files retain both query strategies and per-operation timings.

## Concurrent memory trial

Run `sh live.sh > live.csv` for two million points or `sh live.sh 100000 100 > smoke.csv` for the short check. Each row comes from a fresh process on the same M4. We stream uniform points from seed 42, then issue 1,000 transactions of 64 uniformly random relocations. Two continuously running threads search for the nearest ten inside 100 m, 500 m or 2 km. The plain control only writes. Static nanoflann only builds a 2D tree with leaf size 16 over the same initial integer points and IDs. It exposes coordinates as doubles without storing an extra copy. Zeroes in inapplicable columns mean unmeasured.

Each SQLite connection targets 16 MiB or 1 MiB of page cache. R-tree has one writer and two reader connections using distance-ordered traversal. The hybrid only needs a writer connection. Readers take a shared lock on the RAM tree. The writer commits the database, then takes the exclusive lock and publishes all 64 changes before acknowledging the transaction. Readers can see the prior batch until publication. This requires exclusive ownership of the database. A failure between commit and publication requires reopening.

- Resident bytes are whole-process RSS just after readers join with connections still open. Peak RSS includes initial loading through the end of traffic. Both exclude subsequent verification. The cache setting is per connection, not a process cap. OS file cache is uncontrolled. SQLite page-cache counters and tree allocations are components, not additional to RSS.
- Tree bytes include storage for the point coordinates and IDs. For nanoflann we use its reported index memory plus point array capacity. For the hybrid we sum tree and slot capacities. These estimates exclude allocator overhead. Earlier global text benchmarks stored different coordinates and additional term indexes.
- Read and write rates cover the same wall-clock write window including automatic checkpoints, excluding the final manual checkpoint. Readers run flat out, so request counts differ. Query percentiles use reservoir samples of up to 65,536 per reader. Final validation checks 16 top-ten queries against scans of the committed rows. It does not verify every intermediate snapshot. This is a single run per configuration, with one writer, two readers and no crash injection.

### Two million points

| Engine | Cache target | Resident MiB | Peak MiB | Writes/s | Queries/s | Transaction p50 µs | Search p50 µs |
|---|---:|---:|---:|---:|---:|---:|---:|
| Hybrid | 16 MiB | 100.0 | 112.6 | 39,200 | 2,458,666 | 436 | 0.667 |
| R-tree | 16 MiB | 56.4 | 88.0 | 5,879 | 99,899 | 3,770 | 17.292 |
| Plain | 16 MiB | 19.7 | 35.7 | 33,273 | — | 427 | — |
| Hybrid | 1 MiB | 84.4 | 112.6 | 35,987 | 2,395,044 | 432 | 0.667 |
| R-tree | 1 MiB | 10.0 | 87.9 | 5,203 | 69,381 | 6,052 | 20.792 |
| Plain | 1 MiB | 4.2 | 35.7 | 38,147 | — | 374 | — |
| Static nanoflann | — | 54.2 | 54.2 | — | — | — | — |

The hybrid tree alone used 35.3 B/point versus 24.6 for static nanoflann including point storage. Of the hybrid total, 16 B/point goes to the dense ID lookup on this machine. An 8-byte leaf ID and offset pair could save 15.3 MiB at this scale before any overhead for mapping leaf IDs. Test this before assuming it preserves write speed.

## Compact lookup experiment

The original lookup stores a pointer and a row number per ID. The compact lookup stores a 26-bit block number and a 6-bit row offset. A block directory maps each 64-row group to its leaf and starting row. Zero means absent. At minimum cell size even thousands of coincident points can occupy the same leaf, so it chains additional blocks as needed. Empty blocks go onto a free list. The live directory is limited to 67,108,863 blocks. Its allocated capacity reflects the historical high-water mark and is included in reported bytes. The point data, precision and query traversal stay unchanged.

Build with `-DGT_COMPACT` to opt in. From this directory run

```sh
sh compact.sh > compact.csv
clang++ -std=c++20 -O3 updates.cpp -o /tmp/gt2-updates
/tmp/gt2-updates > updates.csv
python3 compare.py
```

Four rounds alternate which layout runs first. Each concurrent trial repeats the two-million-point live workload above with a fresh database. The separate memory-only trial times 500,000 moves of distinct shuffled IDs starting from two million uniform points, either up to 30 m on each axis or to random positions across the square. Build and verification are outside that timer. The memory comparison with static nanoflann uses the initial points in live.csv. Whole-process measurements include the cost of SQLite and concurrent traffic only for the mutable trees.

### Why store the cell mask?

The first compact prototype saved memory but added a directory lookup. In that run, short moves took 3.1% longer and random moves 6.9% longer than the original. See the preliminary [memory-only](blocks-updates.csv) and [live](blocks.csv) results.

A leaf above minimum size never has a second block. Its starting row is always zero. We use that field for the cell side minus one, an odd bit mask. Minimum-size leaves use even starting rows (multiples of 64) and an implicit mask of zero. If all changed coordinate bits fit the mask, overwrite the point directly. Otherwise remove and reinsert it. This skips a full traversal to find out whether a point crossed the leaf boundary.

With the mask, median time per move across four runs fell from 33.69 to 24.53 ns for short moves and from 297.97 to 278.35 ns for random relocations. Allocation after 500,000 random moves rose to 26.10 B/point as leaf vectors grew, compared with 24.39 after the 64,000 live updates. The static nanoflann comparison is specific to the live trial.

### Concurrent results with the mask

Medians over four trials per layout and cache setting. Index allocation fell 31% from 35.34 to 24.39 B/point including the directory. The static reference used 24.61 B/point. The original remains the default control.

| SQLite cache | Layout | Resident MiB | Writes/s | Reads/s | Transaction p50 / p99 µs | Search p50 / p99 µs |
|---|---|---:|---:|---:|---:|---:|
| 1 MiB | Original | 84.4 | 39,651 | 2,612,805 | 399 / 20,733 | 0.625 / 2.958 |
| 1 MiB | Compact | 64.5 | 39,903 | 2,755,825 | 401 / 20,556 | 0.625 / 2.647 |
| 16 MiB | Original | 99.5 | 39,785 | 2,543,505 | 416 / 20,669 | 0.646 / 3.708 |
| 16 MiB | Compact | 80.0 | 39,213 | 2,417,996 | 422 / 20,749 | 0.646 / 3.729 |

Throughput changes vary in direction. Four rounds on a shared host cannot establish equivalence. Both layouts passed 7,694 comparisons each under AddressSanitizer and UndefinedBehaviorSanitizer, including moves across power-of-two boundaries and coincident points.

## Sustained churn

The compact tree's row vectors grew geometrically and retained their largest allocation even after points moved elsewhere. In the first seed, ten million moves increased reserved row storage by 15.9 MB. The block directory held steady at 2 MiB.

Compile with `-DGT_STEP=16` for the compact tree with 16-row allocation increments. When a full increment becomes empty, the leaf copies its remaining points to a smaller vector. Lookups use row offsets so the copy never needs to rewrite the ID table. Ordinary leaves hold at most 64 rows and leave fewer than 16 slots unused on the tested standard library. Oversized leaves of coincident points retain geometric growth above 64 and shrink at one-quarter occupancy to avoid repeatedly copying a large array. This controls slack in individual leaves. It does not cap process RAM, block directory capacity or the number of leaves under a changing distribution.

Run `sh churn.sh > churn.csv` and `python3 churn_report.py` from this directory. Each trial uses a fresh process, two million uniform points and ten million uniform random relocations with replacement. The three seeds rotate execution order. At each of 22 checkpoints we record allocated tree capacity, process RSS and peak RSS, then check agreement of 256 deterministic nearby searches by checksum across layouts. There is no SQLite, concurrent traffic or retained trace in these runs. Time per move includes random generation and excludes checkpoint work. RSS depends on the allocator and OS. These measurements are from an Apple M4.

| Layout | Initial → final bytes/point | Initial → final process MiB |
|---|---:|---:|
| Prior compact | 23.77 → 31.75 | 58.61 → 89.58 |
| Groups of 8 | 20.17 → 20.17 | 68.58 → 81.52 |
| Groups of 16 | 21.57 → 21.57 | 64.42 → 64.53 |

Medians of three seeds. The 16-row layout used 28% less resident RAM at ten million moves, though it cost about 6 MiB more at startup. The 8-row result illustrates why counting vector capacity alone is insufficient.

### Reusing buffers

**Use `-DGT_POOL` for sustained movement.** In a repeat the 16-row layout kept tree capacity flat but median RSS rose to 79.72 MiB. Delaying a shrink by four rows reduced allocator traffic but retained extra capacity. The pooled layout instead reuses buffers within the tree. It retains up to 512 empty vectors for each of 16, 32, 48 and 64 rows, at most 960 KiB of row payload on this build plus bookkeeping. It counts both in total tree bytes. There is no periodic repack.

Reproduce with `sh churn.sh slack > slack.csv`, `sh churn.sh pool > pool.csv` and `sh churn.sh pool 107 73 81073 > repeat-pool.csv`. Pass each file to `python3 churn_report.py`. In the CSV step column, 0 is the old compact tree, 8 and 16 are row increments, 4 means a 16-row increment with four rows of shrink slack and 32 denotes the pooled 16-row layout. Checksums test agreement within each run. They are supplemented by exhaustive reference queries in test.cpp.

| Trial | Layout | Start → final RSS MiB | Final B/point | Median ns/move |
|---|---|---:|---:|---:|
| First | Prior compact | 58.25 → 89.12 | 31.75 | 275 |
| First | Pooled | 64.56 → 64.69 | 21.76 | 276 |
| Repeat | Prior compact | 58.09 → 89.00 | 31.74 | 288 |
| Repeat | Pooled | 64.50 → 64.62 | 21.76 | 295 |

The pool adds about 6 MiB at startup. Median relocation time increased by 0.3% and 2.5% respectively. Timings varied substantially by seed and run. The stable footprint applies to this fixed population and uniform workload. A separate concurrent SQLite smoke test passed final snapshot checks at two million points with one writer, two readers and a 1 MiB cache target. Both compact and pooled layouts passed 7,694 sanitizer-backed comparisons each plus a capacity recovery regression.
