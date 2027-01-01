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
