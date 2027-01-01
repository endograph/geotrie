# Routing searches across bounded files

Enable cell routing when opening a [bounded native store](BOUNDED.md).

```cpp
Storage db(directory, Backend::Native, 8, Layout::Bounded, Routing::Cells);
```

The option lasts for this open. It defaults to off. Reopening a bounded
store with or without routing uses the same files. SQLite stays the default
backend. Full, tiered and SQLite stores reject a request for cell routing.

## How lookup works

The in-memory directory has one column per immutable file. Readers share
the columns in their pinned snapshot. A flush builds only the new column.
A merge replaces its inputs and retains columns for any intervening flushes.

Each block covers 32 consecutive cells. A 32-bit mask identifies occupied
cells. Two adjacent block offsets bound a binary search in the spatially
ordered rows. A clear bit skips the file's spatial rows altogether. The
search still checks newer files by ID, since a deletion or a move to a
different cell can hide an older result. A cached cell bypasses routing.

At grid size 256 the directory takes 65,544 bytes per file, about 448 KiB
for seven files. Pinned snapshots and files being built can overlap.
Opening a store or publishing a file requires a sequential pass over its
point rows. The builder checks for pending flushes every 4,096 rows during
merges. Startup time was outside the timed workload.

## Three paired runs

The [checkpoint workload](CHECKPOINTS.md) used 92,696,844 synthetic base
points and 3,145,728 updates. Both modes flushed seven times and then
consolidated once. Each intermediate probe set had 1,000 hot and 1,000
uniform searches. The table uses medians of the 21 intermediate samples
for search and flush times, and of three whole runs for throughput, peak
RSS and output. The order reversed in round two.

| Metric | Routing off | Cell routing |
|---|---:|---:|
| Uniform search median | 169.25 µs | 149.42 µs |
| Uniform search p99 | 1,295 µs | 1,179 µs |
| Hot search median | 1.875 µs | 1.875 µs |
| Intermediate flush | 15.06 ms | 15.18 ms |
| Changes/s including final consolidation | 1,260,565 | 1,317,317 |
| Peak process RSS | 26.22 MiB | 27.23 MiB |
| Segment output | 156 MiB | 156 MiB |
| Final override data | 32 MiB | 32 MiB |

Uniform search medians improved in each pair (158 → 154, 165 → 152 and
183 → 141 µs). Routing skipped 46,245 of 130,356 candidate file visits
during intermediate uniform probes. Each visit counts a cell/file pair
on a cache miss. These counters do not measure physical disk reads.
Background merges can change file counts during a probe. Median file
count at intermediate checkpoints was seven for both modes.

Write throughput fell in the first pair and rose in the other two.
The shared host and variable merge timing make the small overall
throughput difference inconclusive. Routing is most useful for scattered
queries over multiple files. The hot workload saw no median gain.

## Reproduction

```sh
sh native_test.sh
ROUTE_STATS=1 BASELINE=split COMPARE=routed sh sustained.sh > routed.csv 2> routed-visits.csv
python3 sustained_check.py
```

[Timings and ranked digests](routed.csv) and [uniform probe counters](routed-visits.csv)
are in execution order. The headerless counters contain mode, round,
generation, candidate visits and actual spatial visits. The checker compares
results with earlier layouts. The sanitizer suite covers journal replay,
concurrent reads, SQLite round trips, and a move and deletion in a file
skipped by the spatial lookup.
