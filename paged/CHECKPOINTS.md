# Durable checkpoints and optional consolidation

For a new [bounded native store](BOUNDED.md), use the cheaper operation during writes.

```cpp
Storage db(directory, Backend::Native, 8, Layout::Bounded);
db.checkpoint();                         // flush pending writes
db.checkpoint(Checkpoint::Consolidate);  // also merge to at most one file
```

Each successful native batch already syncs its journal ([what that covers](NATIVE.md#native-layout)). A flush waits until
all earlier writes are in published files and the corresponding journals
have been retired. It can return while the worker is merging older files.
The manifest lists all live files in newest-first order. Reads use this
order to suppress stale IDs, including deletions. The writer can still wait
for a full backlog or filesystem sync.

**Behavior change for bounded stores** — use the explicit second call wherever
a single output file was required. It also flushes pending writes, so callers
only need one call. SQLite remains the default. Its checkpoint behavior and
the full and tiered native layouts are unchanged. Those backends reject
explicit consolidation. No format change or migration is required.

## Experiment

[Three paired runs](split.csv) on a shared M4 used the same 92.7 million
point snapshot, 3,145,728 changes and batches of 64 as the previous experiment.
The control consolidated eight times. The split policy flushed seven times
and consolidated once at the end. Both include that final wait in write
throughput. Probes are excluded from throughput and give the worker time
to merge between bursts. The [continuous control](split-continuous.csv)
has only the final consolidation, so both labels run the same checkpoint code.
Even these identical workloads ranged from 452k to 1.45M changes/s.

| Round | Intermediate median, control → split | Total wait including final | Changes/s, control → split |
|---|---:|---:|---:|
| 1 | 146 → 16 ms | 1.14 → 0.57 s | 983,647 → 1,116,619 |
| 2 | 870 → 49 ms | 6.41 → 0.76 s | 309,134 → 1,081,437 |
| 3 | 686 → 169 ms | 5.16 → 2.56 s | 332,456 → 440,851 |

Host load varied substantially. All pairs spent less time checkpointing,
but these timings give little confidence in a single throughput multiplier.
The final consolidation alone took 431–1,334 ms for split versus 101–402 ms
for the control. Schedule it outside latency-sensitive periods.

* Median segment output fell from 279 to 156 MiB. Both ended at 32 MiB of
  override data. Intermediate published files reached 47 MiB for split and
  32 MiB for the control. These snapshots exclude scratch files and the base.
* Across 21 intermediate samples per policy, median file count rose from
  one to eight. Median uniform query latency rose from 153 to 194 µs.
  Hot queries stayed near 1.9 µs. The worker could finish merges during probes.
* Median process peak RSS across three trials fell from 37.9 to 30.8 MiB.
  Median batch p99 increased from 80 to 112 µs. Checkpoint waits are separate
  from batch times.

## Reproduce

```sh
sh native_test.sh
BASELINE=bounded COMPARE=split sh sustained.sh > split.csv
CONTINUOUS=1 BASELINE=bounded COMPARE=split sh sustained.sh > split-continuous.csv
python3 sustained_check.py
```

The checker compares ranked results with prior layouts and checks file counts
and byte accounting. Each run repeats final queries after reopening. Sanitizer
tests include exiting immediately after two flushes, reopening without a
journal, checking moved and deleted IDs, and consolidating twice.

For the follow-up experiment see [routing across files](ROUTING.md).
