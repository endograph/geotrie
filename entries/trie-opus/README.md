# trie-opus

An address is a path in a 94-way trie over the sphere, one printable character
per level. Rows are stored in address order. Cutting characters off the end of an
address gives the enclosing cell, and every cell is one contiguous run of rows.

```
37.77, -122.42   10 km  _`W
                 100 m  _`Wjp?
                   3 m  _`Wjp?!
```

Rust, no crates. `./prepare` needs only `rustc` and takes about two seconds.
`./run` calls it if the binary is missing.

## Answer to the hypothesis

*Can the encoding itself be the spatial index?* **The order can. The geometry
should not be left to it.** One million rows, six-decimal coordinates, 300 cities
plus 20% uniform, k=10 with no filter, Apple M4:

| Rows sorted by | Boxes | Blocks read p50 / p99 | Kernel p50 / p99 |
|---|---|---:|---:|
| Address | measured | 4 / 7 | 4.5 / 7.0 us |
| Address | derived from first and last address | 13 / 22 | 10.0 / 15.0 us |
| Hilbert on (lat, lon) | measured | 4 / 7 | 3.8 / 6.0 us |

Address order costs about 20% in median latency against Hilbert here, and buys
prefix lookup. Measured boxes cost 0.27 bytes per row and halve the latency, so the
default stores them. The address-only control uses one rectangle per run of rows. Several
rectangles per run would narrow the gap and were not tried. No external engine has
been measured, so nothing here is a speedup claim.

The first version was worse than Hilbert, 6 blocks against 4. Its child grids all
started at the same corner, and neighbouring first characters could be a continent
apart, so runs crossing between them had enormous boxes. Two changes fixed it:
each child's curve is turned to start where the last one ended, and the 94 regions
are ordered as a chain. Total jumps between them fell from 868 to 67 degrees.

## How it works

**Address** (`src/code.rs`). The first character picks one of 94 frozen regions.
Each later character picks a child in a grid of at most 94 cells, shaped to keep
cells square on the ground. `encode` returns the shortest prefix whose centre is
within the requested error. Characters follow ASCII order, so sorting addresses as
bytes gives storage order. Decoding uses only IEEE `+ - * /`, so an address means
the same place on every machine.

**Regions** (`src/roots.rs`, from `design/roots.rs`). Region sizes are chosen to
minimise mean length over the three precisions. The prior is 99% uniform over the
sphere and 1% from 133 regional populations I estimated from general knowledge, not
a dataset. San Francisco is one of them, at its approximate size. The decoder
carries only the table: 7 bytes per region, 658 in total.

**File** (`src/store.rs`). Everything uses one coordinate, the row number. A tree
node is a range of rows, so the tree has no pointers. A word's posting list is
sorted row numbers, so it is already in spatial order. Frequent words use a bitmap.
Coordinates are lossless: each block of 64 picks decimal, binary or raw form.

**Search** (`src/search.rs`). Best-first over boxes, 16 children at a time. A word
filter drops any node whose row range holds no posting. Traversal uses a fast
polynomial score. Only survivors, normally k rows, get the exact metric.

`./run within INDEX` reads addresses and lists the IDs inside each. It binary
searches the rows and stores nothing extra. `./run stat INDEX` shows where bytes go.

## Why answers are exact

1. The final ranking repeats the judge's formula operation for operation, including
   libm `pow`. That matters: on this Mac `pow(x, 2)` differed from `x*x` in 0.13%
   of 50 million samples, enough to swap near-ties.
2. The fast score is sin^2(angle/2). In square-root form it matches the exact metric
   within 1e-9 relative plus 1e-14 absolute over 2 million test pairs. Cutoffs are
   widened by ten times that, so approximation keeps extra rows and never drops one.
   This margin is tested, not formally proved.
3. For a fixed meridian, the cosine of the angle is a sinusoid in latitude. The
   nearest point of a box is therefore on its nearer side edge, at the peak or a
   corner. If the origin's meridian crosses the box, it is on that meridian.
   Stored boxes round outward.
4. Search stops only when the next bound exceeds the widened kth score, so equal
   distances are always seen and ID decides.

## Costs

One million rows. Latency is on the workload above, on a shared machine
with other trials running, so treat it as diagnostic. Each kernel figure is the best
of five warm runs per query, and percentiles cover 1,000 queries.

| Workload | Kernel p50 / p95 / p99 (us) | Pipe round trip p50 / p99 (us) |
|---|---:|---:|
| k=1 | 3.4 / 4.9 / 5.4 | 9.0 / 24 |
| k=10 | 4.5 / 6.3 / 7.0 | 11 / 26 |
| k=100 within 50 km | 10 / 13 / 30 | 21 / 50 |
| All within 1 km | 5.3 / 164 / 516 | 16 / 633 |
| k=10, word on 30% of rows | 4.6 / 6.3 / 6.9 | 11 / 51 |
| k=10, word on 1% | 11 / 16 / 16 | 22 / 52 |
| k=10, word on 0.01% | 7.4 / 9.0 / 9.6 | 14 / 55 |
| k=10, word absent nearby | 5.2 / 8.4 / 12 | 12 / 48 |

| | Six-decimal coordinates | Judge data, full doubles |
|---|---:|---:|
| Index bytes per row | 9.05 | 13.75 |
| Build | 0.4 to 0.6 s | about 0.4 s |

On the judge data, peak memory was 194 MB to build and 9 MB to query. Starting the
process, opening the index and answering once takes 2 to 4 ms. Sorting all million
rows by distance takes 75 ms.

| Mean characters (max) | 3 m | 100 m | 10 km |
|---|---:|---:|---:|
| Uniform on the sphere | 6.97 (8) | 5.61 (6) | 3.52 (4) |
| Judge's San Francisco cluster | 6.95 (7) | 5.34 (6) | 3.13 (4) |
| 18 cities | 6.95 (7) | 5.41 (6) | 3.27 (4) |
| 18 cities, regions chosen with no population prior | 6.98 (8) | 5.68 (6) | 3.59 (4) |

The prior acts as a tie-break: it decides which regions get short codes. That saves
cities about 0.3 characters at 100 m and 10 km, nothing at 3 m, and costs the
uniform sphere nothing. A 50% prior did no better for cities. The 1% weight was
picked on the uniform and 18-city rows, so those two are not
held-out results, and about half the cities are also centres in the prior.

## Where it loses

- **Not a code to read aloud.** All 94 printable characters are used, including
  quotes, backslashes and both cases, and there is no check symbol. A typo decodes
  to another place. Base 32 would need about nine characters at 3 m.
- **Length does not state precision.** `encode` stops as soon as the centre is close
  enough to that point, so the cell can be larger than the requested error. Two
  neighbours can get different lengths. A prefix proves containment, not proximity.
- **The trie wastes short codes.** Codes that need not nest could give about 80% of
  land a five-character address at 100 m, by my estimate. Nesting costs that.
- **Ties defeat pruning.** With 200,000 rows at one coordinate, k=1 reads all of
  them: 4.3 ms. The same number on one parallel, seen from the pole, takes 4.4 ms.
- **Date line.** Boxes do not wrap, so a run crossing it gets a wide box. Answers
  stay exact, with more blocks read.
- **Frozen inputs.** The index has no updates, and changing the region table changes
  every address. `tests/golden.tsv` guards against doing that by accident.
- **Limits.** IDs up to 2^64-1, 2^32-1 rows, whole build in memory. Bad input stops
  the process with an error. The file has a length check but no checksum. Exact tie
  order relies on the host's libm matching the judge's. Tested only on macOS arm64.

## Reproduce

```sh
./prepare
python3 ../../arena/judge.py . --n 100000 --seed 7
python3 tests/check.py                 # hostile worlds against the judge's oracle
python3 tests/bench.py --ablate        # tables above
rustc --edition 2021 -O --test src/main.rs -o target/test && target/test
rustc -O design/roots.rs -o target/roots && target/roots 0.5 | diff - src/roots.rs
```

`check.py` covers the date line, poles, exact lattices, stacked duplicates,
subnormals, huge IDs, radii equal to a row's distance, and sizes around a block. It
runs every query against the default index and both controls.
