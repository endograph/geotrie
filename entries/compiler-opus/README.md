# compiler-opus

A spatial index compiler. `build` treats the points as source code: it cuts the
planet into regions of up to 16,384 rows, lays each one out several ways,
replays probe searches against every candidate and links the winners into one
file. Every block then picks its own number encoding. The address code is
compiled the same way, from a small table of where people live.

Rust, standard library only. `./prepare` needs `rustc` and takes a few seconds.
`./run` calls it if the binary is missing, so prepare first when timing builds.

## Did the bet pay?

Partly. All numbers are one Apple M4, 1M synthetic rows, one run of each script.
There is no external baseline here, so none of this is a claim against other
engines.

**Choosing number encodings per block: yes.** Coordinates that are short decimals
are stored as scaled integers, others as raw double bits. Both are lossless.

| Data | Raw bits only | Chosen | |
|---|---:|---:|---|
| 300 cities, 6 decimals, 2,000 tokens | 17.86 B/row | 11.01 | 38% smaller |
| 40 cities, 5 decimals, mixed vocabularies | 14.00 | 6.28 | 55% smaller |
| Judge-like, 17-digit floats | 13.67 | 13.67 | no gain |

**Grouping rows by token per region: only when searches name tokens.** Mean
microseconds per in-process search for the nearest 10. "Balanced" is half
untyped searches and half token searches.

| Data | Balanced: mixed-64 | Balanced: auto | Token only: mixed-64 | Token only: auto |
|---|---:|---:|---:|---:|
| Judge-like | **1.41** | 1.48 | 1.61 | **1.38** |
| 300 cities | 1.87 | 1.88 | 2.50 | **2.20** |
| 40 cities | **1.55** | 1.59 | 1.91 | **1.72** |
| Uniform (same file) | 1.25 | 1.29 | 1.28 | 1.25 |

`mixed-64` is one fixed layout everywhere. The two uniform files are identical,
so differences near 4% are noise. Under a balanced workload the compiler mostly
picks `mixed-64` too, and gains nothing over hard-coding it. Told that every
search names a token (`COMPILER_ANY=0`), it regroups and wins 10 to 14%.

What it does buy is insurance. Always isolating tokens makes untyped searches on
the 2,000-token data 16 times slower (19.8 against 1.2 us). The compiler never
chose that under the balanced workload. It costs 0.1 to 0.25 s per million rows.

## How it works

1. **Regions.** Halve the points along their longer side until pieces fit.
2. **Candidates.** Up to twelve per region: blocks of 64, 128 or 256 rows, times
   four groupings (`mixed`, `head`, `peelrare`, `isolate`).
3. **Price.** Replay 96 probes with k of 1, 10 and 100. Count tree nodes, blocks
   and rows, and weigh them by nanoseconds fitted with `tests/bench.py --work`.
   One byte per row trades for 50 ns. The fit is off by up to 11% for nine
   workloads in ten, so a candidate must beat `mixed-64` by 10%.
4. **Link.** Join regions into one tree with up to 16 children per node.
   A token in more than 128 blocks gets a bit in each node, for up to 64 tokens.
   Every other token gets a list of the blocks that hold it.

Rows are stored once. Within a block they are sorted by token, so a filter is a
slice. One reader handles every layout. The same input file always gives the same
index, whatever the thread count.

**Addresses.** 94 printable symbols. The globe is covered at 4, 6 and 7 characters
for 10 km, 100 m and 3 m. [src/prior.rs](src/prior.rs) then lists metropolitan
areas, settled land and dense areas, and each gets a range in the shortest length
with room. The length and value identify the region, precision and cell.

| Mean characters | 3 m | 100 m | 10 km |
|---|---:|---:|---:|
| No table | 7.00 | 6.00 | 4.00 |
| Judge-like | 6.24 | 4.41 | 2.41 |
| Uniform sphere | 6.96 | 5.63 | 3.63 |
| 14 towns not in the metro list | 6.86 | 5.00 | 3.00 |

The table was written by hand from general knowledge, before measuring. It has
110 metropolitan areas, 32 land boxes and 16 dense boxes: 824 bytes as 16-bit
integers. San Francisco is on it as a large metro, and the public fixture is
centred there, so the judge-like row flatters it. The towns are the fairer guide.

**Can the encoding be the index?** Not here. Codes stay fixed forever while
layouts follow the data, so sharing one order would weaken both.

## Why answers are exact

- **Same arithmetic.** Final comparisons use the reference formula, operation by
  operation. LLVM merges `sin` with `cos` and turns `pow(x, 2)` into `x*x`, and
  both changed last bits against CPython here. Those calls are kept opaque.
- **Filter.** A vectorized haversine uses a Taylor sine whose truncated tail is
  below 4.4e-14. Tests compare it with the reference over 400,000 pairs, including
  poles, the date line and antipodes. The error in sqrt(h) stays below 1e-13.
  The search allows 1e-12, or 13 micrometres.
- **Boxes.** Corners round outward. The bound minimises each haversine term on its
  own: latitude gap, wrapped longitude gap, and cosine at the box's latitude
  furthest from the equator. No row inside can be nearer.
- **Stopping.** Search ends when the next bound exceeds the kth distance plus the
  margin. Rows closer together than the margin, or that close to the radius, are
  settled by the reference formula, then by ID.
- **Addresses.** Centres form a staggered lattice in a plane scaled by the band's
  widest latitude, so true distances are never longer than planar ones beyond a
  1e-6 allowance. Triangles have circumradius e, and box edges are mirror lines of
  the lattice. `encode` also checks each distance before returning a code.

"Exact" means equal to the Python reference on this machine's libm. Another libm
may order points nanometres apart differently, as would the reference itself.

## Costs

Judge-like data, separate processes, `python3 tests/service.py`. Round trips
include the pipe and a Python client.

| | 100k rows | 1M rows |
|---|---:|---:|
| Build | 0.04 s, 20 MB peak | 0.41 s, 102 MB peak |
| Index, nothing else on disk | 13.71 B/row | 13.67 B/row |
| Start to first answer | 6 ms | 7 ms |
| Nearest 10, p50/p95/p99 | 7/10/12 us | 9/11/13 us |
| Nearest 10 with a token | 8/11/13 us | 9/14/17 us |
| Everything within 1 km | 38/88/100 us | 331/958/1022 us |
| Peak query memory, mapped file included | 4 MB | 17 MB |

Of 13.67 bytes, 12.6 are the coordinates and ID themselves. The binary is 0.8 MB.

## Where it breaks

- **Equidistant points.** With 200,000 rows on a nanometre-thin ring around the
  origin, no bound separates them: 3.5 ms per search, a full scan.
- **Antipodes.** From the far side of the Earth from a city, the box bound is loose
  and all 200,000 rows are read: 1.0 ms. It grows with the city.
- **One shared point.** 200,000 rows at one position take 0.11 ms for the nearest one.
- **Wrong workload.** A file compiled for token searches answered untyped ones at
  20 us instead of 1.2. The default assumes half and half. Set `COMPILER_ANY`.
- **Mixed precision.** One 17-digit value makes its whole block's column raw.
- **Probes see one region.** Searches crossing regions are priced as if they did not.
- **Codes are for machines.** They use case and punctuation, have no check symbol,
  and nearby places can have unrelated codes. Any edit to the table or grid is a
  new, incompatible edition. `tests/codes.tsv` pins this one.
- **Trust.** Opening checks the header and length only. Run `verify` for the checksum.
- Read-only files, little-endian hosts, max error of 3 m or more, IDs below 2^64.
  A malformed query stops the server with an error on stderr.
- Tested on one arm64 Mac. The x86 and Linux paths have not been run.

## Reproduce

```sh
./prepare
python3 -m unittest discover -s tests       # exhaustive oracle, every grouping
rustc --edition 2021 --test -O -o /tmp/ut src/main.rs && /tmp/ut
python3 ../../arena/judge.py . --n 100000 --seed 9
python3 tests/bench.py 1000000 --work       # layout ablation, about a minute
python3 tests/service.py 1000000            # process costs, address lengths
```

Ablations: `COMPILER_LAYOUT=mixed-64` (or another grouping and size) fixes the
layout, `COMPILER_RAW=1` disables decimal columns, `COMPILER_NO_PRIOR=1` drops the
address table. `COMPILER_REPORT=1` prints what the compiler chose. `./run stats
INDEX` lists bytes per section and `./run codes` shows how full each code length is.
