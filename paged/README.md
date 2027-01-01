# On-demand spatial search

SQLite remains the default for live updates. See [optional native storage](NATIVE.md) for the shared API, offline conversion, recovery tests and side-by-side benchmarks.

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

## Automatic cell compaction

The final two optional arguments to `Mixed(dir, slots, pages, cells, trigger, delay)` set the number of destination writes that nominate a cell and the number of subsequent batches without another arrival required to pack it. A zero trigger keeps scheduling off, including when opening an already compacted database. Zero delay selects eager packing. The default remains off.

At most one cell is packed inside each write transaction. Its surviving overrides and pending rows are sorted by ID and written as SQLite blobs of up to 320 points each. The four snapshot files are unchanged. The same transaction moves IDs from the mutable table to a smaller location table, which continues to hide the original snapshot rows. Deletes use a sentinel cell and keep only the ID mask once retired. A later update to a packed ID invalidates its prior (cell, ID) pair and removes its old locator atomically. Readers skip obsolete packed copies even if the destination is packed before the source. The next rewrite of that source discards those copies.

Pressure counters and the queue are in memory. Restart preserves packed pages but resets scheduling history. A quiet interval is measured in batches, so a stopped writer does no cleanup. Scattered updates below threshold and obsolete copies in cells receiving no new arrivals can persist. The merge builds a map for one cell and can stall writers on very dense cells. This prototype has no independent maintenance thread or hard byte budget per merge.

### Measurements

Run `sh compact.sh` then `python3 compact_check.py`. The [counters](compact-counts.csv) distinguish cumulative retirements from IDs still packed. Each configuration starts with the same 92.7M-point snapshot and a fresh SQLite database. One run each on a shared M4. Write rates include inline compaction and the final checkpoint of each block, excluding probe searches. Disk is the final checkpointed changes.db only, excluding the common snapshot. Treat timing differences as directional given variable machine load.

- Mixed uses the earlier 256,000-move trace with a trigger of 1,024. Half the writes repeatedly move 8,192 IDs while the other half move random IDs to scattered cells.
- Waves sends eight groups of 16,000 distinct IDs to eight separate neighborhoods, with a trigger of 512. Each group settles after 250 commits. The delayed scheduler waits 32 batches. There are no subsequent commits to age the last group. The neighborhood probe always targets the first group.

| Trace | Policy | IDs still packed | DB MiB | Moves/s | Final batch p99 ms | Neighborhood median µs |
|---|---|---:|---:|---:|---:|---:|
| mixed | [off](compact-mixed-off.csv) | 0 | 6.64 | 33,411 | 6.93 | 2.46 |
| mixed | [eager](compact-mixed-eager.csv) | 2,099 | 6.83 | 32,593 | 8.55 | 2.54 |
| mixed | [quiet](compact-mixed-quiet.csv) | 0 | 6.65 | 28,963 | 9.23 | 6.71 |
| waves | [off](compact-waves-off.csv) | 0 | 5.78 | 188,403 | 1.85 | 83.79 |
| waves | [eager](compact-waves-eager.csv) | 76,618 | 4.74 | 149,926 | 4.05 | 68.25 |
| waves | [quiet](compact-waves-quiet.csv) | 112,000 | 3.72 | 102,253 | 5.00 | 45.42 |

The eager mixed run retired 49,975 rows cumulatively but only 2,099 remained packed. The delayed policy avoided all those merges, yet still paid for trigger checks and the second ID lookup. Neither stabilized write rates. On waves, delayed packing left 16,000 mutable rows and 112,000 packed IDs. It reduced changes.db by 36% and median search time in the settled patch by 46%, with 46% lower write throughput.

All six traces matched the no-compaction ordered result checksums and preserved counts and query results on reopen. `sh mixed_test.sh` runs 4,936 reference comparisons per configuration under ASan and UBSan, plus forced packed moves, deletion, return to an old cell, eviction, delay and committed writer exit checks.

## Background compaction

[Background](background.h) is an opt-in owner for a Mixed database. The existing single-owner API and inline compactor are still available. A worker thread schedules a cell after a minimum number of arrivals and a quiet interval measured in subsequent commits. Each cell has a single deadline. An arrival pushes the deadline back even when the worker has queued that cell.

```cpp
paged::Background db(directory, 512, 32, 3, 5000);
db.apply(batch);
db.search(top, stats);
db.drain();
db.checkpoint();
```

The arguments after the directory are the arrival threshold, quiet commits, busy-time duty percentage and idle microseconds. The example targets 3% while busy and switches to catch-up after 5 ms without foreground requests. Zero percent means idle-only. Pacing uses the elapsed cost of one non-preemptible transaction to set the next permitted start. This is a soft time budget, not a CPU or I/O limit.

- A single gate protects SQLite, cache entries, the mutable tree and publication of packed pages. Requests take priority between transactions. A request arriving during a transaction waits. Idle transactions can pack up to eight cells and check for waiting foreground callers between cells. Incremental vacuum runs when the eligible queue empties. Newly created background databases enable SQLite incremental auto-vacuum. Existing databases created without it may retain free pages.
- The worker initializes packing tables on first use. It replaces the inline SQL trigger with explicit invalidation for IDs up to the largest packed ID seen. Reopening rebuilds that upper bound from the persistent location table. This shortcut benefits increasing IDs. Only one engine may own a directory at a time.
- A successful apply has committed the input changes. Drain waits for eligible work only. It does not advance the quiet clock or force the last active cells to compact. Checkpoint truncates the WAL separately. Closing joins the worker and discards outstanding scheduling state. Pending point data remains durable. Call drain explicitly to finish eligible work and surface worker errors before close.

### Benchmark contract

Run `sh background.sh > background.csv` and `python3 background_check.py`. The script runs the same two traces described above, with three rotated orders per trace and fresh databases. Here writes are continuous, with probes only after the final checkpoint. Compare modes within this trial. Earlier runs had checkpoint and query pauses between blocks. The file-size figure is changes.db after checkpoint. The common immutable snapshot is excluded.

- Foreground moves/s covers trace generation through the last acknowledged write, including waits for background transactions. Complete moves/s also covers waiting for eligible work, status collection and the final checkpoint. Drain time includes the status call. Early merges and eligible backlog are sampled on acquiring the gate after the last write. Inline and off have no worker counters.
- The benchmark compares ordered result checksums for 1,000 neighborhood and 1,000 uniform probes across modes and after reopen. The new [sanitizer test](background_test.sh) checks mixed updates, eviction, duplicate coordinates, stepwise eligibility, process exit and recovery against full scans. It exercises idle-only, paced and unrestricted scheduling.

### Results and decision

Keep the worker experimental. The target was at least 95% of the write throughput of the uncompacted engine while preserving settled-area storage and query savings. It did not reliably pass. These are medians over three runs in [the main trial](background.csv) on a shared M4. Do not interpret the configured duty percentage as a bound on foreground latency.

| Settling trace | Acknowledged moves/s | Complete moves/s | Drain ms | Batch p99 ms | Update DB MiB | Settled search µs |
|---|---:|---:|---:|---:|---:|---:|
| Off | 183,333 | 183,038 | 0 | 2.08 | 5.78 | 86.46 |
| Inline | 98,998 | 98,875 | 0 | 6.21 | 3.72 | 55.42 |
| 3% worker | 172,693 | 131,887 | 217 | 2.10 | 3.73 | 57.04 |
| Idle only | 139,231 | 112,189 | 211 | 3.80 | 3.73 | 56.88 |

The 3% worker packed a median seven cells before the burst ended and 105 during drain. It left 16,000 active IDs outside the 112,000 packed IDs, just like inline compaction. On the mixed trace, none of the 16 nominated cells settled. No merges occurred. Median foreground rates were 13,461 moves/s off, 11,977 inline, 16,056 paced and 16,548 idle-only. Variance was large even without compaction, so these numbers do not establish a speedup.

A [second settling trial](light.csv) compared 1% and 3% pacing against a fresh control. Reproduce with `LIGHT=1 WORKLOADS=waves sh background.sh > light.csv` and `python3 background_check.py light.csv`. Control throughput fell to 123,483 moves/s. The 1% worker delivered 77,595 foreground and 65,081 complete moves/s. The 3% worker delivered 62,539 and 57,434. Batch p99 increased from 3.61 ms off to 11.00 and 13.63 ms respectively. Both retained the 3.73 MiB file and reached roughly 63 µs settled searches. Foreground stalls can admit catch-up work after 5 ms. The shared gate, SQLite writer and page reclamation remain possible sources of stalls. These trials do not isolate their individual contributions.

All 33 runs matched ordered query digests, including reopen. The sanitizer test passed 2,955 full-scan comparisons and checked 500 concurrent reads during batches swapping two points. The previous mixed tests also passed with scheduling on and off.
