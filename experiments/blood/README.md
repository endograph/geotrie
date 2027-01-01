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
