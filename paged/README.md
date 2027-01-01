# On-demand spatial search

This experiment asks how much of a read-only point index has to be resident during exact nearby searches. It uses the mutable experiment's local coordinates and ranking. It has its own storage layout and no write path after snapshot creation.

## Measured on Apple M4

The four files total 1,225,859,072 bytes for 92,696,844 points. With a 1 MiB page cache the single process peaked at 3.73 MiB RSS, a 313× file-to-process ratio. With 16 MiB the peak was 18.89 MiB (62×). These ratios refer to the query process. The host has 32 GiB of RAM and was not under an enforced memory limit. Neither RSS nor a cache miss measures physical device traffic. We requested F_NOCACHE for file creation and search and disabled readahead on search descriptors. Verification scans happen after all timings because they warmed subsequent reads in a pilot run.

| Traffic | Cache | Single process p50 / p99 µs | Four workers p50 / p99 µs | 4 KiB reads/query | Multiple regions |
|---|---:|---:|---:|---:|---:|
| Uniform | 1 MiB | 141.67 / 1254 | 171.33 / 1785 | 1.664 | 2 / 5000 |
| Uniform | 16 MiB | 135.17 / 1329 | 170.50 / 1517 | 1.651 | 2 / 5000 |
| Dense patch | 1 MiB | 31.96 / 1033 | 41.96 / 1083 | 1.201 | 0 / 5000 |
| Dense patch | 16 MiB | 1.71 / 4.79 | 5.29 / 22.38 | 0.022 | 0 / 5000 |
| Four-way corner | 1 MiB | 1.08 / 1.46 | 26.50 / 88.42 | 0.001 | 4997 / 5000 |
| Four-way corner | 16 MiB | 1.08 / 2.96 | 11.63 / 75.50 | 0.001 | 4997 / 5000 |

Workers communicate through Unix socket pairs on one machine. The sum of coordinator and worker peak RSS was 8.55 MiB with the smaller cache and 23.73 MiB with the larger one. This sum may double-count shared pages. The coordinator contacts workers sequentially, passing the current top ten to tighten pruning. This measures local routing overhead. Network latency, failure recovery, concurrent throughput and load balancing remain untested. Timings are one run per configuration on a shared host.

## Mechanics

- The builder generates one cell at a time in a 104.8576 km square. Each quadrant owns a 256×256 grid. Each cell spans 204.8 m. Dense patches get four pages per cell. Elsewhere roughly 5% of cells are empty and the rest get one page. Each page contains 280–340 integer points. The generator injects duplicate coordinates and exact boundary cases.
- Each file has a header, a resident directory of page offsets and aligned 4 KiB pages. The four directories total about 1 MiB. Each region gets one quarter of the total direct-mapped page cache. Cold misses use pread. There is no whole-file mapping. The native binary format and local RPC are for trusted, same-build experiments only.
- The coordinator and workers use the same implicit quadtree. At each level visit children in ascending minimum squared distance to their boxes. Reject a child only if the lower bound strictly exceeds the current radius or tenth-best distance. Equal-distance points can win by lower ID. A visited cell scans all its pages. Coordinates are planar decimeters and the radius is inclusive.
- Each run searches 5,000 uniform locations, 5,000 in a dense 819.2 m square, then 5,000 in a 6.4 m square centered on the four-way boundary. Radii are 100 m, 500 m and 2 km. Repeated corner queries mostly hit four cached pages. The workload is synthetic and randomized within each area. The label global means uniform over this local map.

## Reproduce

Run from this directory with Clang C++20 and Python 3. Allow about 1.2 GiB of temporary disk. The builder streams synthetic points straight into their partitions. Ingesting an arbitrary unsorted data source would require a partitioning step.

```sh
sh test.sh
sh run.sh > results.csv
python3 check.py
```

The small sanitizer trial checks 1,032 queries per mode against exhaustive scans. The full trial compares 24 probes per mode against all points at the 1 MiB setting, including zero-radius ties and effectively unlimited radii. The scan shares the ranking function but bypasses spatial routing. The Python check compares aggregate ordered result checksums across all four configurations for each workload. The CSV records application page reads, cache hits, region visits, multi-region queries, process peak RSS and summed worker peaks. Verification is outside timed runs.

## Mutable points on a paged snapshot

[Mixed](mixed.h) combines the 1.14 GiB snapshot with three layers.

1. SQLite holds one current record per changed ID. A negative x denotes deletion. The primary key masks superseded snapshot rows using each page's contiguous ID range. A secondary index finds changed points by destination cell. SQLite uses WAL with synchronous FULL, a 2 MiB page cache target and no mmap.
2. The pooled mutable quadtree holds up to 32,768 current IDs. Each ID maps to one slot by remainder. A collision evicts the previous occupant. Searches rank using the original IDs, including ties. A bit per cell marks potential evictions. On reopen every cell is eligible for disk lookup, so a cold tree is immediately usable without replay.
3. A second visit to a cell can materialize its current contents. At most 64 cells of up to 2,048 points each are retained, alongside a 1 MiB raw page cache. A reverse ID map invalidates the old cell and coordinates identify the new cell. Queries skip IDs already ranked in the tree. Oversized cells fall back to streaming. A write invalidates the entire affected view, which makes frequent writes to popular cells expensive.

The single owner commits a batch to SQLite before publishing it in memory. Discard the instance and reopen after an error. Keep changes.db and its WAL with the original four immutable files. The files have no snapshot identity check. No simultaneous readers and writers, replication, automatic snapshot compaction or multi-host writes are implemented. The delta grows with distinct changed IDs, including tombstones.

### Results

One synthetic run on the M4. Each block contains 1,000 batches of 64 moves. Half target a random snapshot ID and uniform position. The rest repeatedly move IDs 0–8191 into a dense neighborhood. After each block we issue 1,000 uniform and 1,000 neighborhood searches. Write rates include commits, cache invalidation and the final checkpoint, excluding reads. RAM is process RSS, excluding host file cache.

| Moves | Resident MiB | Extra DB MiB | Moves/s in block | Uniform median µs | Neighborhood median µs |
|---:|---:|---:|---:|---:|---:|
| 0 | 7.5 | 0.01 | — | 128.6 | 1.75 |
| 64,000 | 10.7 | 1.93 | 51,722 | 145.2 | 2.42 |
| 128,000 | 11.0 | 3.51 | 39,979 | 143.9 | 2.50 |
| 192,000 | 11.1 | 5.12 | 30,700 | 133.7 | 2.46 |
| 256,000 | 11.2 | 6.64 | 28,571 | 155.5 | 2.42 |
| Reopened and probed | 14.3 | 6.64 | — | 136.4 | 2.21 |

At 256,000 moves the tree had evicted 126,346 entries. The largest sampled DB plus WAL was 9.03 MiB. The final uniform p99 was 3.81 ms and neighborhood p99 was 183 µs. The same trace without merged views had a neighborhood median of 78.67 µs. These post-write probes favor reuse.

A separate alternating workload ran 16 neighborhood searches after each 64-move commit. In the second 64,000-move block the cache reduced median search time from 73.08 to 60.38 µs and p99 from 2.80 to 1.80 ms. Combined throughput rose from 11,466 moves and 2,866 queries per second to 14,476 moves and 3,619 queries per second. These rates include wall time for both types of work and checkpointing. They do not establish a sustained rate beyond the tested interval.

Run `sh mixed_test.sh` for 4,936 comparisons with full scans under ASan and UBSan, including eviction, insert, delete, repeated IDs, moves between regions, exact ties, clean reopen and reopening after a committed writer exits without closing. Run `sh mixed.sh` to regenerate [cached](mixed.csv), [control](control.csv) and [alternating](interleaved.csv) measurements. Then run `python3 mixed_check.py` to check ranked result digests against the control and after restart. The large run uses checksums rather than exhaustive scans.
