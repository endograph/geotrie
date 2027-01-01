# Optional native storage

SQLite remains the default. Existing SQLite directories, including packed cells, still use [Mixed](mixed.h) or [Background](background.h). The new [Storage](storage.h) façade offers the same point updates and ranked searches with an explicit backend choice.

```cpp
#include "storage.h"
using namespace paged;
Storage db(directory);  // SQLite
// For a separate native store, use Storage db(directory, Backend::Native, 8);
std::array<Point,2> moves{Point{1200,1500,17}, Point{-1,0,99}};
db.apply(moves);  // move or insert ID 17, delete ID 99
Stats stats;
Top nearest({1200,1500,0}, 1000);  // 100 m in local decimeters
db.search(nearest, stats);
db.checkpoint();
```

A fresh directory needs the four original .gt files. A directory has one owner and one backend. Selecting the wrong backend fails instead of starting an empty update history. Include [native.h](native.h) directly and use `paged::Native` for a C++20 build without SQLite. The façade and copy tool link SQLite.

### Compaction layout

Fresh native stores use [tiered compaction](TIERS.md). Existing single-segment stores keep their layout when reopened. To request the earlier policy for a fresh store, use `paged::Native db(directory, 8, paged::Layout::Full)`. The earlier benchmark below explicitly selects that policy. SQLite remains the default for the façade.

For interruptible merging and [separate flush and consolidation](CHECKPOINTS.md), select `Layout::Bounded` on a fresh native store.

## Offline conversion

Close the source first. From this directory, run

```sh
clang++ -std=c++20 -O3 -pthread copy_store.cpp -lsqlite3 -o /tmp/gt2-copy
/tmp/gt2-copy native /path/to/sqlite-store /path/to/new-native-store
/tmp/gt2-copy sqlite /path/to/new-native-store /path/to/new-sqlite-store
```

The destination must be new. The tool copies the base files and opens a private copy of the source updates, including WAL or native journals. It streams current overrides and tombstones through the target API and renames the completed directory into place. Allow room for another snapshot and both sets of updates. This is a logical copy. It does not transfer SQLite-specific metadata, cache contents or pending scheduling decisions. Do not copy a live store or mix snapshot files from different builds.

## Native layout

- One serialized writer appends a batch header and records to a generation journal and calls fsync before making the batch visible. The header includes a length, its complement and a non-cryptographic checksum. Replay drops the last record of the newest journal if it is short, or if some of its 512-byte sectors or all its rows are still zeros, as a power cut can leave it. Any other bad record fails open attempts, including anything wrong before the last record or in an older journal. Damage that looks exactly like a missing write in the last acknowledged record cannot be told apart and is dropped. An interrupted call may have committed. Treat storage errors as requiring reopen.
- At the configured record threshold the writer freezes the table, opens a new generation for the next write and wakes a merge thread. The old journal remains durable until publication. If the next table fills before the previous merge finishes, writes wait. Repeated moves count toward rollover even if they target one ID.
- In the full-rewrite layout the worker sorts the frozen changes, streams through the old overrides and writes a new immutable file containing cell-ordered rows and a sorted ID list. It syncs the file, atomically renames it, syncs the directory and removes the retired journal. Readers pin the prior file descriptor and tables while a new generation is published. A shared lock protects the active table during queries, so a slow search can still delay foreground writes. Checkpoint waits for the remaining merge. Close joins a running merge and leaves any active journal for replay.
- Searches consult active, frozen, segment and base data in that order within each visited cell. A newer ID hides its earlier position, including on deletion. The merged-cell cache is tagged by segment generation and checks newer tables on every hit. The base directory, coordinate system and exact top-ten ranking are shared with SQLite.
- The default 8 MiB working budget covers two 65,536-record tables, sort scratch, raw pages and merged cells. The constructor accepts 2–128 MiB. It is not a process cap. Reader-pinned generations, replay buffers, directories, stacks, tiered ID mappings and filters, allocation overhead and the OS file cache are extra. Reopen with the same budget or larger when journals are present. Oversized batches are rejected.
- This is an experimental local POSIX format for trusted, same-build files. It has no replication, schema migration or full-file corruption protection. A full-layout merge rewrites all distinct overrides, including tombstones, but never the original snapshot. Disk traffic per merge therefore grows with changed IDs. Steady-state performance on much larger update histories and hardware power-loss behavior remain unverified.
- Durable here means fsync returned. On macOS fsync does not empty the drive's own cache, so a power cut can still lose acknowledged batches there. F_FULLFSYNC does, and took about 4 ms per 64-move batch on the M4 against about 0.03 ms. No option for it exists yet, and every native write rate below uses fsync. SQLite's synchronous FULL has the same limit on macOS unless its fullfsync pragma is on, which it is not here.
- Opening a store syncs the directory that holds native/, so a power cut cannot lose a new native/ with its journals. This follows from reading the code. No test covers it.
- A [model of the commit protocol](../experiments/blood/README.md#the-storage-runtime) was run through simulated power cuts at every file operation. Before that, a journal that grew without its contents made the store refuse to open.

## Measurements

Run `sh backend_bench.sh > backend.csv` and `python3 backend_check.py`. Both backends run as fresh processes on the same 92,696,844-point synthetic snapshot. SQLite uses the default Mixed engine with WAL and synchronous FULL. Native uses one fsync per 64-move batch. These mechanisms have different failure semantics. This comparison does not establish equivalent crash guarantees.

Medians of three runs on the shared M4, alternating which backend starts first. Rates include the final checkpoint and any outstanding merge. Search medians are from 1,000 probes per distribution after writes finish. Update bytes exclude the common 1.14 GiB snapshot, retired files, journal and temporary merge space. Peak RSS covers loading, writes and probes before reopen. Raw [results](backend.csv) include foreground rates, tail latencies and checksums. The [first experiment](backend-first.csv) predates the merged-cell cache.

| Trace | Store | Moves/s | Update MiB | Peak RSS MiB | Neighborhood µs | Uniform µs |
|---|---|---:|---:|---:|---:|---:|
| 128k settling | SQLite | 125,880 | 5.78 | 9.53 | 113.63 | 170.79 |
| 128k settling | Native | 1,261,008 | 1.95 | 10.52 | 26.54 | 187.63 |
| 256k mixed | SQLite | 26,294 | 6.64 | 11.13 | 2.75 | 185.21 |
| 256k mixed | Native | 1,551,785 | 2.08 | 11.34 | 2.25 | 198.50 |

All runs check ordered result digests against the other backend, the prior no-compaction trace and their own reopen. Run `sh native_test.sh` for ASan and UBSan checks including full scans, SQLite round trips, forced journal recovery, concurrent reads, atomic replacement and journals cut short, partly missing or damaged.
