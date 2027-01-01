# Candidate atlas

Do the neighbor search at build time. Cut the sphere into small cells. Store
with each cell every point that could be in the top ten for *some* query
inside it, usually 20 to 32 points. A query finds its cell and ranks that one
contiguous record. No descent through boxes, no heap, no backtracking.

This is a truncated order-10 Voronoi diagram: cells stop splitting when the
answer set is small, not when the answer is constant.

## Reproduce

From the repo root. Apple Silicon only (NEON and PMULL).

```sh
sh gen2/wildcard-opus/test.sh 1                      # adversarial, plus ASan/UBSan
sh gen2/wildcard-opus/dev.sh check 1000000 77        # 200k queries per shape vs nanoflann
sh gen2/wildcard-opus/lat.sh 100000                  # paired warm latency vs controls
sh arena/gen2/run.sh wildcard-opus 1000000 42        # public driver
```

`quiet.sh` waits for an idle host before it runs the public driver. After about
8 minutes it runs anyway, and prints how idle the host was.

## Query

1. Divide by the largest coordinate to get a cube face and gnomonic (a, b).
   Two carry-less squarings interleave the bits. A level-compressed directory
   (1.8 to 5 bytes per point) maps the prefix to a record, mostly in one to
   three loads.
2. Compute 32 squared distances in 16-bit fixed point. Each candidate has a
   stored bias that absorbs both the sphere's curvature and its own rounding.
3. A pruned sorting network returns the 12 smallest, with the slot number in
   the low five bits. It has no data-dependent branch.
4. Accept if every gap among the first eleven exceeds a proven error bound.
   Otherwise rescore with four more coordinate bits. If that is not decisive,
   run an exact k-d tree search on the caller's doubles.

Measured at 100k: step 4 rescoring runs on about 1.4% of sphere and urban
queries and 10% of road queries. The tree runs on about 0.05% and 0.5%.

## Why it is exact

**Candidates.** For unit vectors, |q-p|² - |q-r|² is linear in q. A cell is a
cone with four corners. If r is closer than p at all four, r is closer
everywhere in the cell. Drop p only when ten others beat it that way, with
corners pushed out by 1e-14 and a 1e-6 relative margin. Dropping against an
already filtered list only keeps more. Ties never drop a point.

**Scores.** With P = p - c for a reference point c on the ray (a0, b0, 1),
ranking by distance equals ranking by |P|²/cw - 2(A·Pu + B·Pv), where
A = a - a0 and B = b - b0. Factor the local metric and that is
|q' - p'|² plus a bias that depends only on p. Rounding p' moves a score by
at most |X| + |Y|. Rounding q' moves a *difference* of scores by at most four
times the rounding gap times the tenth distance. The code adds slack for float
arithmetic and the bias scale. Cells stop at about 0.4 m so absolute double
error stays below that slack.

**Ties.** Copies of one site share a code and sit in ID order. Sites that
differ but share a code flag the record, which sends close calls to the tree.
Only the ten lowest IDs per site are indexed.

The bounds are hand-derived, not machine-checked.

## Evidence

All runs on the shared M4 described in the mission.

* `test.sh`, seeds 3 and 50 on the current kernel: 144,000 optimized and
  144,000 sanitized queries each, 0 wrong. Covers poles, seams, cube edges,
  exact cell boundaries, lattices, rings, clusters from 1e-2 to 1e-14,
  duplicates, and IDs 0 and UINT32_MAX.
* An earlier version failed this test on 7 of 288,000 queries. Ten copies of
  one site could hide a rival site tied within the error bound. Fixed in
  `refine`. The public driver did not catch it.
* `dev.sh check`: 200,000 queries per shape against nanoflann at 100k and 1M,
  0 mismatches.

Public driver, `results/`, host 80 to 88% idle at the start of each run (the
first run ended with the host busy). Speedup over the best nanoflann leaf size
for each metric, seeds 42 / 9001:

Shape | n | p50 | p99 | replay mean
---|---:|---:|---:|---:
sphere | 100k | 6.0 / 5.7 | 4.7 / 5.2 | 15.6 / 16.4
urban | 100k | 5.3 / 5.0 | 4.4 / 4.7 | 11.8 / 13.2
roads | 100k | **11.9 / 10.9** | 4.0 / 3.4 | 9.0 / 8.2
sphere | 1M | 8.7 / 6.0 | 7.0 / 4.6 | 20.0 / 17.1
urban | 1M | 6.2 / 7.6 | 5.9 / 7.3 | 21.3 / 21.4
roads | 1M | 6.0 / 6.0 | 4.8 / 3.8 | 12.9 / 9.1

**The 10× goal at both p50 and p99 is not met on any workload.** Only roads at
100k passes p50. Do not quote the last column as the headline. The driver's
mean repeats the 10,000 queries it just timed, so their records are already
cached. p50 and p99 are mostly first visits.

That gap is cache misses. Building with `-DWARM` reads the records once before
`build` returns. First-pass p50 at 100k, three seeds on a partly busy host,
private bench:

Shape | default | `-DWARM`
---|---:|---:
sphere | 83, 83, 84 | 42, 42, 125
urban | 166, 167, 167 | 83, 83, 84
roads | 42, 42, 167 | 42, 42, 83

It is off by default because it is untimed work that favors the first pass.
It cannot help at 1M, where the index is far larger than the 16 MB L2.
Starting records on 64 or 128-byte lines made no clear difference.

`lat.sh 100000`: chained calls, 8,192 distinct queries replayed 30 times, best
time per block. This is a warm-cache number.

Shape | atlas ns | best nanoflann | qbvh
---|---:|---:|---:
sphere | 65 | 712 (11.0×) | 626 (9.6×)
urban | 94 | 833 (8.9×) | 638 (6.8×)
roads | 78 | 489 (6.3×) | 869 (11.1×)

## Critique of a generation 1 design

[Hardware Neon](../../entries/hardware-neon/README.md) tests four child boxes
per cache line and scans 32-point leaves with SIMD. That makes each step
cheap but keeps the steps: every query still descends, orders children by
unpredictable comparisons, and backtracks into neighboring leaves because the
ten nearest rarely share one. Its 12.7 m float slack also sends every
candidate in dense data to scalar doubles. Astra's trees share the first
problem, with a slightly tighter layout.

`compare.cpp` contains my reduction of that kernel: same 4-ary boxes, leaf
size and slack, without tokens, files or haversine. It is not the original
code. On identical points and queries it is the `qbvh` column of `lat.sh`.
At 100k, warm, the atlas is 9.6× faster on sphere, 6.8× on urban and 11.1× on
roads. An earlier run on an overloaded host gave 5.7×, 4.1× and 7.7×.

Other measured changes, throughput per query on a 3,000-point sphere index,
same contended host, so read them as rough:

Kernel | ns
---|---:
16-bit all-pairs rank, scattering results through memory | 66–74
Same, inverting the permutation in a register | 57
Sorting network on 27-bit keys | 37

## Costs and limits

Extra bytes per point (the retained input is another 32):

Shape | 100k | 1M
---|---:|---:
sphere | 125 | 125
urban | **137** | 128
roads | 56 | 63

* Urban at 100k misses the 128-byte target. `-DCAP=40` cuts memory but
  breaks the 32-lane kernel, so it is not a switch you can flip.
* Build is 20 to 45 times slower than nanoflann: 0.26 to 0.56 s at 100k and
  3.5 to 4.8 s at 1M. Busy-host builds reached 13 s. An effort cap bounds pathological inputs. Regions
  reached after the cap use the tree.
* **Queries should resemble the data.** Cells more than two halvings into
  empty space have no record and use the tree, at ordinary k-d tree speed.
  That is 0.45% of urban queries at 100k when origins follow the points. It
  would be most queries if origins were uniform and the data were not.
* It trades shared hot nodes for private records. Each query touches about
  three cache lines nobody else warmed, so it loses more than a k-d tree when
  other processes occupy the L2 cache.
* Worst case is O(n), like the control: 100k points inside a millimetre or on
  one parallel cost 120 to 150 µs for a query equidistant from all of them.
* Static. A changed point touches every record that lists it, about ten.
* Fixed k. Smaller k works from the same records. Larger k needs a rebuild.

## Filters

A record is complete only for the unfiltered top ten. Frequent tokens can have
their own atlas, at full price per indexed point. For mid-selectivity filters,
scan the record with a token mask: if ten matches are closer than the record's
guaranteed radius, the answer is final, else fall back to a filtered tree.
That radius is not stored today. None of this is implemented.
