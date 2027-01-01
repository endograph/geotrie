# point-opus

An answer atlas that stores each point about once instead of about six times.
At 1M points, what queries read shrinks from about 60 MB to 12–13 MB and fits
the M4's 16 MB L2. Atlas Opus stalled on exactly that DRAM miss.

**Result at 1M, public driver, 5 seeds.** The median is 12–24× nanoflann on
every shape, except in one run on a busy host. The p99 goal is met on sphere
(4 of 5 seeds) and urban (3 of 5). **Roads p99 misses 10× on all five seeds**
(5.7–9.5×). In a rotating paired comparison, which shares host noise, roads
p99 reached 13.3× and 9.8×, against 6.7× and 6.5× for Atlas.

## Reproduce

From the repo root, Apple arm64 only:

```sh
sh arena/gen3/run.sh point-opus 1000000 42      # public driver, about 20 s
sh gen3/point-opus/test.sh                      # exactness, about 40 s on 6 processes
cd gen3/point-opus
sh dev.sh bench bench && tmp/bench 1000000 1234 7         # vs Atlas and nanoflann, rotating
ORIGINS=uniform SHAPES=12 tmp/bench 1000000 1234 3        # sparse areas (or ORIGINS=near)
sh dev.sh stat stat && sh stats.sh "stat 1000000 2 77"    # noise-free structure counts
python3 networks.py | diff - networks.h                   # re-verify the sorting networks
```

## How it works

1. **Rows.** A tree of cuts that minimize count × extent orders the points. Each
   four consecutive points form a 40-byte row: 24-bit stereographic (s, t) and IDs.
2. **Cells.** As in Atlas, cube faces are cut into rectangles, and a cell keeps
   every point that could be in the top ten of some query inside it. New here:
   the cell stores only *which rows* hold those points, as runs. That is 4 bytes
   plus 3 per run, about 20 in total. A one-run cell fits in its directory entry.
3. **Query.** Locate the cell, expand the runs without branches, compute 8 to 24
   rows of distances, take the 12 smallest with a sorting network, and check that
   every gap through rank 11 exceeds the error bound.
4. **Refinement.** In 0.1–0.3% of public queries a gap is too small. Only the
   tied candidates are then ranked with `dist2` on the caller's doubles, then ID.

What made the difference:

* **Shared codes.** Codes are stored modulo a layer width, so query minus point
  is an exact 24-bit difference in any cell that uses the row. Cells pick a width
  within 8× of their need, preferring one where their rows are already stored.
* **Cost-based cuts.** A median tree sliced roads lengthwise. The new cuts took
  roads from 5.1 runs per cell to 1.1, and their rows from 15.4 to 11.1 B/point.
* **Rectangular splits.** Cells split on whichever axis leaves fewer candidates.
  Long thin cells suit roads and the gaps between them.
* **Hot and cold parts.** Rows, records and directory tables that only empty
  space needs are stored apart from those of cells that contain points.
* **Cache budget.** Cells are small (8–12 rows) while the index is small, and
  grow to 24 rows at 1M so that it still fits.

### Why it is exact

* **Candidates.** Same argument as [Atlas](../../gen2/atlas-opus/README.md): for
  unit vectors, being nearer at all four corners of a cone means being nearer
  everywhere inside it. A point is dropped only when ten others beat it that way,
  with a 1e-14 margin. Single-precision comparisons are rounded against dropping.
* **No wraparound.** Every point of every listed row, including filler, is
  checked to lie within half a layer width of the whole cell.
* **Order.** With u = width · 2^-24, rounding moves a point by at most 0.71u.
  Double rounding adds under 0.05u. The bound allows 0.78u per point, plus
  relative terms for float arithmetic and the key bits that hold slot numbers.

This is an engineering proof backed by tests, not a formal one.

## Evidence

**Exactness.** 967,231 adversarial queries over two seed sets, part of them
under ASan and UBSan, all equal to exhaustive search
([log](results/test.txt), [log](results/test-seeds-11-14.txt)). They cover
poles, seams, cell corners, lattices, duplicates and clusters down to 1e-15.
The same test measures key error, which peaked at 90% of the allowance. That
audit caught a real bug during development: very large cells could exceed half a
layer width while the returned IDs still happened to be right.

**Public driver**, every saved run of the final tuning, on a host shared with other
agents. Ratios are against the best nanoflann leaf size per metric. Raw rows are
in `results/public-N-SEED.csv`. The clock ticks every 42 ns.

| Workload | p50 ns | p50 ratio | p99 ns | p99 ratio | Both ≥ 10× |
|---|---|---|---|---|---|
| sphere 1M | 83–84 | 17.1–18.1 | 125, 125, 166, 209, 625 | 21.0, 20.3, 16.8, 13.0, 4.5 | 4 of 5 |
| urban 1M | 83–208 | 7.8–20.3 | 167, 208, 250, 291, 2625 | 18.7, 13.8, 12.5, 9.6, 1.3 | 3 of 5 |
| roads 1M | 42–83 | 12.0–23.8 | 167, 208, 250, 250, 292 | 9.5, 7.8, 7.0, 6.3, 5.7 | 0 of 5 |
| sphere 100k | 42 | 16.9 | 84, 84, 125 | 14.9, 14.4, 9.7 | 2 of 3 |
| urban 100k | 42 | 19.8–19.9 | 84, 125, 125 | 16.4, 11.3, 11.3 | 3 of 3 |
| roads 100k | 42 | 10.9–11.9 | 84, 84, 84 | 10.4, 8.9, 8.4 | 1 of 3 |

The worst sphere and urban values come from one run, seed 42, during visible
contention. On roads 100k, 84 ns is two clock ticks and the next step is one. A
final repeat of 100k seed 42, not saved, gave p99 ratios of 11.0 (sphere), 8.3
(urban) and 9.4 (roads), so treat 100k p99 as borderline rather than settled.

**Controlled comparison.** Same process, points and queries, engines rotating,
median of 7 passes of 10,000 fresh queries at 1M
([raw](results/paired-1m-atlas48.txt), [repeat](results/paired-1m-atlas1.txt)).
"Sweeps" are reads of the finished index before the first query.

| p50 / p99 ns | sphere | urban | roads |
|---|---|---|---|
| nanoflann, leaf 16 | 1583 / 2958 | 1708 / 3042 | 1042 / 1667 |
| Atlas Opus, 48 sweeps | 166 / 292 | 167 / 334 | 83 / 250 |
| This, 48 sweeps (default) | **83 / 167** | **84 / 209** | **42 / 125** |
| This, 1 sweep | 84 / 250 | 125 / 333 | 42 / 208 |
| This, no sweeps | 208 / 459 | 250 / 541 | 167 / 417 |
| Default, repeat run | 83 / 167 | 83 / 167 | 83 / 166 |

**Read this before quoting the numbers.** The result depends on the index being
in L2. `build` ends by reading the working set 48 times. I estimate that at
about 20 ms; it is included in the build time. Steady traffic reaches a similar
state by itself, but a cold index, or neighbors that occupy the cache, gives the
"no sweeps" row: 6–8× at p50 and 4–6× at p99. Extra sweeps do not help Atlas,
because its records cannot fit.

**Sparse areas.** Uniform origins over clustered data, 3 passes, p50 / p99 ns:

| | This | Atlas Opus | nanoflann |
|---|---|---|---|
| urban 1M | 83 / 167 | 83 / 375 | 1209 / 8042 |
| urban 100k | 83 / 416 | 166 / 3750 | 875 / 4375 |
| roads 1M | 167 / 12,542 | 459 / 19,458 | 791 / 554,417 |
| roads 100k | 83 / 3291 | 375 / 15,333 | 750 / 105,000 |

Every uniform query on urban data now resolves in a cell. Around roads, most far
queries need exact ranking, because float cannot separate a distant dense line.
Origins displaced from roads by 1e-6 to 1e-1 remain weak at 1M: 291 / 5875,
against 1250 / 6417 for nanoflann. Atlas has the better p99 there, 4458.

## Costs

[Counts](results/structure.txt) from seed 77. Build times are the driver's.

| | sphere | urban | roads |
|---|---:|---:|---:|
| Extra B/point, 1M | 20.8 | 22.8 | 88.4 |
| Extra B/point, 100k | 30.3 | 40.7 | 96.0 |
| Working set B/point, 1M | 12.2 | 13.3 | 12.3 |
| Build s, 1M | 5.5–6.2 | 6.8–7.6 | 12.3–13.8 |
| Build s, 100k | 1.1 | 1.3–1.4 | 1.9 |

The retained input adds 32 B/point. Extra memory includes 4 bytes per stored
point for exact ranking. On roads, most of it is exact lists and a tree for empty
space; lower `Tuning::empty` to trade that away. Atlas took about 10–14 s and
59–81 B/point at 1M. nanoflann builds in about 0.2 s.

## Limits

* **Past roughly 1.2M points (an estimate) the cache argument ends.** At 3M
  ([raw](results/paired-3m.txt)) this design is *slower* than Atlas: sphere
  375 / 875 against 291 / 500 ns. Atlas needs one contiguous record, while this
  needs several scattered runs. A larger system should shard, or use Atlas there.
* **Roads p99** still fails on L2 misses: 1–3% of queries exceed 125 ns, and the
  goal needs under 1%. The next step is fewer than 10 bytes per point. 16-bit codes
  would refine too often on line-like data by my estimate; I did not build them.
* **Worst case is O(n)**, when thousands of points are equidistant from a query.
  A work cap bounds build time, and unfinished cells use the tree.
* Static, ten neighbors, arm64 only. A changed point affects every cell listing
  its row, and smaller k works from the same records.

## Sharing with region indexing

`share.h` is working, tested code ([test](share_test.cpp)), not a sketch.

* **One address.** `locate(q)` gives (face, a, b) with 32 bits per axis. A cell is
  a prefix of each. The point directory and region postings both use it, so one
  computed address finds the neighbors of q and the regions around it.
* **Regions.** `Regions::add` covers a solid box with about 12 cells and posts its
  ID under each. `containing(q)` probes one cell per depth in use, then tests the
  exact box. Any shape works given a conservative cell test and an exact refine.
* **Points in a region.** Rows are ranges of one global order, so a subtree is an
  interval. `window` lists the points in a box with the tree the fallback uses.

For the region track's flat integer frame, replace `locate` with one that scales
x and y to 32 bits on a single face. The prefix, posting and row code stays. Time
can be a third prefix for trajectories; that part is not built.

**Filters.** A record is complete only for the unfiltered top ten. A frequent tag
can have its own index at about 20 B per tagged point. A rare tag should scan its
own list. For tags in between, mask lanes and accept only if ten matches lie
within the cell's guaranteed radius. That radius is not stored today.

## Files

`rows.h` query, `build.h` construction, `share.h` regions, `bench.cpp` paired
timing, `stat.cpp` counts, `atlas_ref.cpp` the frozen gen2 entry as a reference.
