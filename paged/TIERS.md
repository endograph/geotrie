# Incremental native compaction

[SQLite](README.md) remains the default backend. New [native](NATIVE.md) stores use tiered segments. Auto detection preserves existing full-layout stores. To change layout, copy offline through SQLite into a new native directory. The old binary will not open a tiered manifest.

## Mechanics

- A generation is one frozen table. The 8 MiB configuration rotates every 65,536 changes or on explicit checkpoint. Tier 0 holds one generation, tier 1 holds two, and so on. A generation landing on an occupied tier carries into the next tier. The worker merges all affected inputs directly into one file. At a power of two this can still rewrite the whole history.
- The frozen table wins over all disk versions. Disk runs are searched newest first. An ID in a newer run suppresses the older row even if the new point is far outside the search or has been deleted. The worker uses the same rule during a multiway spatial merge and emits a separate sorted, deduplicated ID list. Export applies the same precedence.
- Each run maps its sorted ID list read-only and builds a blocked Bloom filter on open. A negative answer skips the search. Positive answers always go through exact binary search. Filters use up to 1 MiB per run. Rebuilding filters reads the ID lists at startup. The 8 MiB table/cache budget excludes those mappings, filters, reader-pinned generations and OS caching.
- The worker syncs the new run and directory before atomically replacing the manifest at native/segment. Only after syncing the manifest's directory does it remove the journal and obsolete files. Open descriptors keep previous readers valid. Recovery uses the manifest, discards orphan run files and replays newer journals. The manifest and runs are native-format files for trusted local use. Power loss was only [simulated, on a model](../experiments/blood/README.md#the-storage-runtime). Real power loss and arbitrary file corruption remain unverified.

## Reproduce

From this directory with Clang C++20 on a POSIX host, allow about 2 GiB of scratch disk per script.

```sh
sh native_test.sh
sh sustained.sh > sustained.csv
CONTINUOUS=1 sh sustained.sh > continuous.csv
python3 sustained_check.py
```

[Checkpointed trial](sustained.csv) and [continuous trial](continuous.csv) each have three runs per layout, reversing order in the second round. The [exploratory run](sustained-first.csv) used tiered IDs without filters. The checker compares all ranked query digests across layouts and trials. The benchmark also verifies the final digests after reopening. Sanitizer tests additionally compare to scans and cover old-format reopen, concurrent reads, journal replay, interrupted publication, repeated moves, deletions across tiers and SQLite round trips.

The Apple M4 host was shared. The same deterministic sequence moves 2,097,152 distinct IDs spread across the 92,696,844-point snapshot, then revisits the first 1,048,576 IDs, deleting every thirteenth and moving the others. Writes use batches of 64 with one fsync each. Continuous runs have no probes until the final checkpoint. Checkpointed runs stop after generations 8, 16, 24, 31, 32, 40, 47 and 48. Probe time is excluded from throughput. Probes use 1,000 dense neighborhood and 1,000 uniform queries per stop.

Segment output counts logical bytes sent to the segment and manifest writers, including both header writes. It excludes the identical append journals (36.75 MiB each trial), filesystem metadata and device-level amplification. Stored bytes count live native files at a checkpoint, excluding the common base and temporary files. Peak RSS includes query probes. Reported times are medians of three runs. The worst batch statistic is the median of each run's maximum.

## Results

| Continuous trial | Full rewrite | Tiered |
|---|---:|---:|
| Changes/s with final drain | 753,796 | 1,281,691 |
| Segment output | 1,040 MiB | 160 MiB |
| Final native files | 32 MiB | 48 MiB |
| Peak process RSS | 18.25 MiB | 31.66 MiB |
| Batch p50 / p99 | 36 / 84 µs | 35 / 80 µs |
| Maximum batch latency, median across runs | 123 ms | 206 ms |
| Final drain | 204 ms | 93 ms |
| Neighborhood probe p50 | 1.83 µs | 1.83 µs |
| Uniform probe p50 / p99 | 192 µs / 2.20 ms | 183 µs / 3.07 ms |

Tiering reduced logical segment writes by 84.6% and improved continuous throughput by 70%. It retained a newer million-row run over two million earlier records at generation 48. These stale versions consume disk until a later merge. The tiered maximum reached 473 ms in one trial. P99 misses these rare events. In the checkpointed trial, draining the generation 32 carry took 510 ms versus 135 ms for the full rewrite.

Checkpointed throughput was 1,025,341 versus 540,266 changes/s. With five runs at generation 31, median uniform search took 197 µs versus 159 µs with one full file. Hot searches stayed near 2 µs. Caching, filesystem load and the grouping of checkpoints matter. The final uniform medians changed order between continuous and checkpointed runs, so there is no consistent search-speed win. Future experiments should cap the work per merge and measure reader latency under simultaneous writes.

See [interruptible compaction](BOUNDED.md) for the optional four-way layout and its checkpoint tradeoff.
