# Interruptible native compaction

SQLite stays the default. For a new native store use
`Storage db(dir, Backend::Native, 8, Layout::Bounded)` or
`copyStore(sqliteDir, newDir, Backend::Native, Layout::Bounded)`.
Native opens detect the layout from the manifest. Existing full and tiered stores
keep their formats. A fresh native store without an explicit layout remains tiered.

## What changes

* The worker flushes a frozen table into an independent sorted file. It merges
  four adjacent files of equal level in the background. Every 4,096 input
  records in the spatial merge, ID merge and lookup construction, it checks for
  another frozen table. It can publish that table and resume the same merge.
* A flush prepends a file. A merge replaces only its pinned consecutive inputs,
  so intervening flushes always win. Readers pin their original files. Each
  new file is synced before the directory manifest switches atomically. Only
  then can the worker retire a journal or unlink superseded files.
* At 24 files the worker prioritizes the eight oldest. At 31 it stops servicing
  interruptions until the current merge finishes. The last manifest slot is
  reserved for recovery. This bounds the file backlog. Filesystem stalls,
  sorting one frozen table and saturation can still block writers.
* Each run uses a Bloom filter plus an exact lookup by high 16 ID bits and
  sorted low words. The full IDs remain on disk. Lookup RAM grows with the
  number of indexed changes. The 8 MiB cache setting does not cap process RSS.
* A [durable checkpoint](CHECKPOINTS.md) publishes pending tables and lets
  background merging continue. Use `db.checkpoint(Checkpoint::Consolidate)`
  to wait for a single file. The original bounded measurements below use
  consolidation at every checkpoint. Journaled batches already sync on apply.

## Continuous writes

Same workload and host as [tiering](TIERS.md). Three paired trials, reversed
order in round two. Each moves 3,145,728 points in batches of 64 over a
92,696,844-point synthetic snapshot, revisiting 1,048,576 IDs. Medians include
the final drain in throughput. Disk measures final override files only. Peak
RSS includes the query probes. Neither metric measures peak temporary disk use.

| Metric | Tiered | Bounded |
|---|---:|---:|
| Changes/s | 1,280,370 | 1,366,944 |
| Batch p99 | 86.79 µs | 84.33 µs |
| Median of trial maxima | 253.73 ms | 11.60 ms |
| Largest observed batch | 284.24 ms | 126.98 ms |
| Final checkpoint | 90.55 ms | 363.23 ms |
| Peak RSS | 34.22 MiB | 26.78 MiB |
| Final override files | 48 MiB | 32 MiB |
| Segment output | 160 MiB | 156 MiB |

The worker serviced 14, 20 and 23 flushes during merges. Bounded batch
maxima were 126.98, 7.28 and 11.60 ms. Three trials on a shared machine
give limited evidence about rare stalls. The change bundles scheduling,
fan-in, ID storage and checkpoint policy, so the individual effects are unknown.

## Eight explicit checkpoints

At generations 8, 16, 24, 31, 32, 40, 47 and 48 the writer stopped to
checkpoint and run probes. Bounded throughput fell to 966,511 changes/s
versus 1,142,045 tiered. Peak RSS rose to 35.30 versus 31.69 MiB and
output rose to 279 versus 160 MiB. Batch p99 reached 104 versus 78 µs.
Frequent consolidation rewrites older data repeatedly. The [follow-up](CHECKPOINTS.md) measures flushing without full consolidation.

## Reproduction

Run from this directory. Omit the snapshot argument to generate it locally.
The checker compares ordered query digests, file counts and final sizes
against the earlier full and tiered runs. Each trial also reopens its store
and repeats the final probes.

```sh
sh native_test.sh
CONTINUOUS=1 COMPARE=bounded sh sustained.sh > bounded.csv
COMPARE=bounded sh sustained.sh > bounded-checkpoints.csv
python3 sustained_check.py
```
