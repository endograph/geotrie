# Blood · the search kernel, ported

[DESIGN.md](../../DESIGN.md) asked to try [Blood](https://blood-lang.org/) on the winning
kernel. [`geo/lib.blood`](geo/lib.blood) is the unfiltered 3D search of
[`core/tree.h`](../../core/tree.h), including the exact fallback for close calls. It reads
the index C++ builds, so index bytes are equal by construction. Building and labels are
not ported. One source serves native and wasm, with bounds and overflow checks on.

**Verdict: correct and close, but no faster. Keep C++.** Blood 0.0.30, Apple M4,
1M points, six shapes, half the searches with a radius ([raw](results/m4-1m.txt)).

| Blood against C++ | Geometric mean | Range |
|---|---:|---:|
| Native mean time, three seeds | 1.08× | 1.04–1.13× |
| Native p50 | 1.10× | 1.07–1.17× |
| Native p99 | 1.05× | 1.00–1.11× |
| Native mean, C++ without prefetch | 0.98× | 0.95–1.02× |
| Wasm `-O3`, node 26, one seed | 1.05× | 1.04–1.07× |
| Wasm, built for size, one seed | 1.02× | 0.97–1.04× |

| Code size in bytes, raw / gzip | C++ | Blood |
|---|---:|---:|
| Native library, stripped | 50,120 / 10,209 | 134,904 / 46,966 |
| Wasm `-O3` | 22,227 / 6,996 | 20,576 / 8,389 |
| Wasm, built for size | 13,966 / 5,539 | 10,654 / 5,617 |

No answer differed from C++, native or wasm. Another 36,000 searches matched exhaustive
scans on duplicates, tiny sets, flat sets and far origins (native only).

- **The native gap is mostly prefetch.** Blood has none. Each call through its C wrapper
  also costs about 15 ns. Turning overflow checks off made no consistent difference.
- **Widening `u16` needs care.** Element by element, LLVM finds the NEON instruction but
  not the wasm one, and wasm was 20% slower. Hence the byte swizzle in `four`.
- **Native size is mostly Blood's bundled runtime.**
- **What Blood adds is checking.** An output buffer that is too short traps, where C++ would
  write past it. That matters for an index file someone else supplies.
- `tree.h` is arm64 only, but `emcc` compiles it to wasm through its NEON shim. Search in a
  browser needs no port.

Times are best of nine passes, or 24 for wasm, on a shared host. p50 and p99 move in 42 ns steps.

```sh
BLOOD=path/to/blood sh experiments/blood/run.sh   # half a minute
```

## The storage runtime

[`crash/`](crash/lib.blood) is a model of the commit protocol in
[`paged/native.h`](../../paged/native.h), tiered layout: same files, writes, syncs, renames and
removals, one thread, five counters instead of points. Blood's simulated disk cuts the
power before and after every operation, with 16 outcomes each.

**It found a real bug, now fixed.** Replay forgave a short last record, but not one whose
length reached the disk before its contents. Real stores in that state refused to open, in
all three layouts. Nothing acknowledged was lost, but nothing opened.

| Model | Recoveries | Refused to open | Acknowledged writes lost |
|---|---:|---:|---:|
| Before, one cut | 6,016 | 368 | 0 |
| Before, last record grew but is missing | 1,728 | 1,332 | 0 |
| Now, one cut | 6,080 | 0 | 0 |
| Now, cut again during recovery | 6,080 | 0 | 0 |
| Now, last record grew but is missing | 1,728 | 0 | 0 |

`native.h` drops the last record of the newest journal only if sectors or rows of it are
missing, and still refuses other damage. `paged/native_test.cpp` covers that on real stores.

- **The simulator could not test the other fix.** `native.h` never synced the directory holding a
  new `native/`. It does now. The simulated disk never loses a new directory, so that gap
  was found, and the fix checked, only by reading.
- It caught three of five sync bugs planted in the model. It missed two skipped directory syncs,
  because it lands all of a directory's names together.
- It tests the model, not `native.h`. Threads and the other two layouts are not modelled.
- **On macOS `fsync` does not empty the drive's cache.** `F_FULLFSYNC` does, at about 4 ms per
  64-move batch here against about 0.03 ms.
- There is little to speed up: 384,000 durable moves took 0.26 s, 0.10 s of it our own code.

```sh
BLOOD=path/to/blood sh experiments/blood/crash/run.sh   # a few seconds
```
