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
