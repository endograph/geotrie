# Point Astra

Exact, static nearest ten on the unit sphere, ordered by the driver's
squared distance and arbitrary uint32 ID. This is a standalone fork of
generation 2 Atlas Opus. It reuses its cone builder, stereographic
certificate, generated NEON selection networks, median tree and test
scaffolding. The new path handles narrow, separated bands with overlapping
windows into one sorted array. No origins or query answers are stored.

## Reproduce

On Apple arm64, from the repository root, with the public nanoflann header
available to the driver, run these commands sequentially.

```sh
sh gen3/point-astra/test.sh 12000
sh gen3/point-astra/reproduce.sh 100000 42
sh gen3/point-astra/reproduce.sh 1000000 42
sh gen3/point-astra/compare.sh
```

The wrapper runs `sh arena/gen3/run.sh point-astra N SEED` and keeps
the driver's mktemp directory local. Set ATLAS_STATS=1 on a standalone
build to see the extra retained bytes including vector capacity. The
point array remains live and costs another 32 bytes per point.

## Routing and the distance check

A build tries each signed major axis with component at least 0.65 across
the entire input and both permutations of the other axes. Sort by b,
split at gaps of at least 0.002, and require each slab to span at most
0.0002 in b, at least 0.001 in a and contain at least 64 points.
These are geometric admission criteria. They do not depend on the
workload name, the number of bands or the random seed.

Each admitted slab is sorted by a. Uniform bins (about four points
per bin) store a starting row for a window of 32 enclosing the bin's
center insertion rank where possible. Each point occurs once. The
directory rejects windows with any possible |da| above 0.0045.
A query verifies hemisphere, slab center distance at most 0.0002
and bin membership. Other slabs are at least 0.0018 away in b.
Unseen points from this slab cannot be closer along a than the relevant
window endpoint, with no constraint needed at an exhausted end.
We compare rank ten to the minimum of these bounds, using 0.00165 for
other slabs and allowing additional rounding slack. Any failed check
invokes the exact box tree over the original doubles.

Each 12-byte row holds two rounded coordinates modulo 2^32 in units of
2^-37 and the ID. Differences in a and b are below the half-period
0.015625. The missing major component m has a known sign. In real
units, writing z for the query's major component and dz for the
difference, the unit sphere gives

    t = -(a da + b db + (da² + db²)/2) / z = dz + dz²/(2z)
    u = t/(2z)
    dz = t (1 - u + 2u² - 5u³ + ...)

Here a,b denote query coordinates. Since |db| <= 0.0003 and both
major magnitudes are at least 0.65, |dz| <= 2(0.0045+0.0003)/1.3.
Thus |u| < 0.0058. The omitted relative series tail is bounded by
14 |u|^4 / (1 - 4|u|), below 2e-8. Each rounded input difference
costs at most one tick, giving under 2.3 ticks of radial error after
the lift (local norm at most 1/0.65 plus slack). Unit norm errors
of order 1e-15 are much smaller. NEON computes squared distances,
embeds five slot bits and sorts the smallest twelve. For adjacent
masked keys d,e through rank eleven we require

    e - d > 0.000009 e + 16 sqrt(e)

in tick units. The relative term covers clearing five float bits
(< 3.82e-6 relative) and float roundoff. The absolute term allows
four ticks per radius. Failure, including any ambiguous tie, falls
back to the exact tree. These are engineering bounds for the specified
unit vectors and compiler flags, without formal floating-point verification.

## General path and shared addresses

Other inputs use a cube face and Morton prefixes of the two minor
components. The builder now measures the busiest eight-bit prefix
and widens the root by three bits on broadly distributed data.
It uses up to 48 candidates and aligns hot records to 128 bytes.
The cone test drops a candidate only after ten others dominate at
all corners, with margins and ID handling inherited from Atlas.
Unioning subcell lists tightens the bound. The fast path ranks
24-bit local stereographic coordinates and checks adjacent error
intervals. Ambiguous groups are resolved on doubles. Unrepresentable
cells use double records or the box tree.

`prefix.h` supplies the actual builder's face, depth and left-aligned
key, plus child, inclusive descendant range and ancestor enumeration.
Store points as (face, full key, ID) and conservative region covers as
(face, prefix key, depth, ID). A cell lookup scans its descendant
range and adds the exact shorter ancestor postings. Deduplicate IDs
and refine against original geometry. For Cartesian windows use a
single face and quantize x,y outward, with separate z/time bounds.
A spherical cover must split at face seams and include both sides
of touching boundaries. The shared address is independent of the
candidate packets. A band index would retain a separate sorted
posting permutation for range queries, excluded from these costs.

Generation 1 box indexes such as Hardware Neon widen a floating
cutoff globally and visit multiple nodes. At small spacings that
admits many survivors. Bands replace most of those loads with one
window and a local exclusion test. Arbitrary filters invalidate the
rank-ten cutoff. A filtered tree can skip ineligible rows and use the
same geometric lower bounds, or frequent filters can have separate
indexes. Updates require rebuilding or merging a delta index. A
query can still cost a full scan on coincident or equidistant sites.
Construction has scratch arrays beyond retained memory and the
general builder's work and byte budgets are heuristics, not hard
limits on total memory or time.

## Evidence

One optimized shard with sizes through 12,000 checked 101,280 queries
against exhaustive (dist2, ID) ordering. Of the queries routed to
bands, 14,181 certified and 10,142 used the tree, including intentionally
off-slab origins. Tests include rotations and both signs, duplicates,
poles, seams, face boundaries, grids, very dense clusters, 200,000
selection-network comparisons and prefix range checks. The public
driver separately checks ties including extreme IDs and compares both
timing passes with nanoflann, using scans as arbiter.

The controlled comparison in compare.txt uses seed 21, 100k points,
sequential builds, and rotating blocks of 500 independent queries per
engine, omitting the first 20 per block. It cross-checks 4,000 common
origins per distribution. Road median fell from 84 to 42 ns and mean
from 110.7 to 90.1 ns, with both p99s at 292 ns. Urban p99 fell from
1,042 to 667 ns. Sphere p99 worsened from 292 to 667 ns. The larger
general-path working set can hurt when caches are contested.

Public driver seed 42, one local trial per size. Speedups use the
best of four control leaf sizes separately for each metric. Raw
measurements and allocation summaries are in the CSV and stats files.
Clock ticks are about 42 ns. The shared machine's load varied, so
treat these as development measurements. The replay mean can benefit
from recently fetched records.

| Rows | Shape | p50 ns | p99 ns | p50 gain | p99 gain | Build s | Extra B/pt | With input B/pt |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| 100k | sphere | 42 | 125 | 16.86× | 10.00× | 1.201 | 82.3 | 114.3 |
| 100k | urban | 42 | 208 | 20.83× | 7.01× | 2.151 | 113.9 | 145.9 |
| 100k | roads | 42 | 125 | 11.90× | 6.34× | 0.029 | 25.3 | 57.3 |
| 1m | sphere | 166 | 292 | 8.79× | 8.99× | 12.632 | 84.8 | 116.8 |
| 1m | urban | 166 | 333 | 9.54× | 8.38× | 16.439 | 99.0 | 131.0 |
| 1m | roads | 166 | 333 | 6.02× | 4.75× | 0.385 | 23.3 | 55.3 |

Only the 100k sphere trial met both 10× thresholds. In particular the
compact road representation made building much cheaper, but a random
directory lookup followed by a window fetch and reconstruction still
missed both latency targets at 1M. The older 16-byte XYZ prototype
measured 125/292 ns on roads at 1M on a different run. That comparison
is confounded by host load. The strongest demonstrated benefit of
the two-coordinate version is its smaller working set.
