# Astra · Generation 4

A static arm64 engine with exact term partitions and a longitude window for
separated strips. The largest measured improvement from changing this design
was in the off-road tail. The unfiltered 10× goal is still open.

## Reproduce

Run sequentially from the repository root on Apple Silicon with Clang.
The local wrapper compiles the shared driver once for experiments. The public
runner also checks the nanoflann header checksum.

```sh
sh gen4/astra/test.sh
sh gen4/astra/test.sh -O1 -fsanitize=address,undefined -fno-sanitize-recover=all
TMPDIR="$PWD/gen4/astra" sh arena/gen4/run.sh astra 100000 42 roads
cd gen4/astra
sh run.sh
for shape in sphere urban roads; do ./trial 1000000 42 "$shape" > "$shape-new.csv"; done
sh run.sh -DASTRA_NARROW
./trial 1000000 42 roads > narrow-new.csv
sh run.sh -DASTRA_GLOBAL_ONLY
./trial 1000000 42 roads > global-only-new.csv
python3 -B ../../arena/gen4/score.py results/*.csv
```

## Index and planner

* Deduplicate each triple by value and sort occurrences by hash and token.
  A prefix directory selects a bucket. A lookup confirms the hash and full
  string against a representative input view. Only the temporary query view
  is needed, and absent terms return immediately.
* Keep a single global permutation followed by contiguous postings. For up to
  24 matches, scan directly. For larger groups, use a tree built just on
  those rows. An all-points term reuses the global plan. Each node uses
  outward-rounded float XYZ bounds and two 32-bit fields. Split the longest
  axis at the midpoint, switching to median for an unbalanced split. Visit
  the closer child first and retain equality at the radius and tenth
  distance. Leaves rank the original doubles by squared chord then ID.
* When the data admit separated strips, build a window directory. Large
  token groups (at least 4,096) can also get windows, subject to geometry
  and the remaining memory budget. Otherwise a filter always uses its own
  postings. Filtering an unfiltered top ten would lose eligible answers.
* For general unfiltered geometry use the frozen Generation 3 Point Opus
  [shared rows](../../gen3/point-opus/README.md) as an accelerator. This
  entry directly includes its builder, ranking primitives and NEON networks.
  RW_NO_WARM removes the build sweeps. The independent posting trees also
  cover all queries alone with ASTRA_TREE_ONLY. Small sets, oversized
  accelerators and compressed offset overflows use them directly.

For bounded general queries, the row kernel computes approximately
`|P-Q|² / (width² (1+|P|²))` for stereographic P and Q. The matching cutoff
is `radius² (1+|Q|²) / (4 width²)`. A 4e-5 relative margin plus
`1e-6 sqrt(cutoff) + 1e-12` covers the float key truncation, rounding and
24-bit coordinate error with slack. Require the shared row gap certificate
for each returned position. Fall back to the exact tree on ambiguity,
including an inclusive boundary, or on an exact-list cell. These are
engineering error bounds under the driver's unit-vector and floating-point
assumptions, without formal verification.

## Off-road geometry

Try permutations of the axes with a common hemisphere and signed major
coordinate above 0.6. Require groups of at least 64 points separated by
gaps of 0.002 along y, each with y extent at most 0.0003 and projected
extent at least 0.001. For the remaining axes x,z write

    h = sqrt(x² + z²)
    U = (x,z)/h
    t = U.x
    dist²(p,q) = (yp-yq)² + (hp-hq)² + hp hq |Up-Uq|²

Sort each band by t. Choose a 32-point window by a directory with about
four points per bin. The nearest omitted t on each side gives a lower
bound dt on |Up-Uq|, clamped to zero if the query passed that endpoint.
The distances from yq and hq to the band's respective intervals supply
the first two terms. Use the band's minimum h in the last term. Other
bands are separated by at least the adjacent gap less the query's
distance to this band's y interval. Subtract 1e-14 from squared bounds
for floating-point slack. A failed certificate can always use the tree.

When the cross-band offset times the band thickness exceeds 1.25 squared
bin widths, take 64 points. At higher densities, continue in disjoint
blocks of 16 to either side until the same bound excludes the rest.
Four-point blocks store original XYZ doubles and IDs. NEON evaluates
the API distance with contraction disabled, subtracts a common lower
bound and converts to float. Clearing low bits for slot numbers gives
monotone buckets. Accept only strict bucket separation through rank 11.
Ties use the exact tree, and radius comparisons use the original doubles.

## Measurements

Seed 42, one run per configuration on a shared host. Each class had 2,000
untimed then 10,000 timed calls in a shuffled mixed stream. Gains divide
the fastest of four nanoflann leaf sizes by Astra separately for p50 and
p99. The control also partitions by token. Timer ticks are about 42 ns,
so small differences and zero medians are unreliable. Raw data in
[results](results) include the 100K runs. No query cache or build warming.

1M results, each pair is p50 / p99. The final roads run is
[expanded-1m.csv](results/expanded-1m.csv). Sphere and urban used the same
general engine before the final extension of the strip path.

| Shape | Build s | Extra B/point | Nearest ns | Nearest gain | Radius gain | Common gain | Local gain | Rare gain |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Sphere | 5.98 | 52.49 | 500 / 1250 | 2.92 / 2.10 | 1.42 / 1.80 | 0.58 / 0.42 | 0.73 / 0.48 | 0.82 / 0.37 |
| Urban | 7.18 | 55.18 | 292 / 542 | 5.42 / 5.07 | 4.26 / 4.92 | 1.32 / 1.28 | 1.33 / 1.45 | 1.31 / 1.22 |
| Roads | 0.85 | 124.88 | 209 / 375 | 4.78 / 4.11 | 4.39 / 4.11 | 4.19 / 4.00 | 3.85 / 3.91 | 1.25 / 1.00 |

Off-road was 250 / 416 ns (4.50× / 4.11×). Absent medians were unresolved.
Sphere postings lost to the control in this trial. Indirect leaf reads of
caller points sacrifice locality compared with the control's per-term copies.
The 100K sphere results were substantially better relative to the control.
The runs do not separate cache effects from host load.

**Window experiment at 1M.** Before adding the extension, compare
[narrow](results/narrow-1m.csv) and [adaptive](results/roads-1m.csv).
Only the width policy changed. Off-road p50 stayed at 250 ns, p99 fell
from 1,791 to 375 ns and nearest stayed at 209 / 375 ns. Both retained
124,881,028 bytes. With the additional block extension the tail moved
by one tick. Its intended benefit at higher densities remains unmeasured.

**Posting experiment at 1M.** With [only global windows](results/global-only-1m.csv)
road memory fell to 62.47 B/point and build time to 0.61 s. Common and
local p99 rose to 1,209 and 1,334 ns from 375 and 458 ns in the adaptive
trial. The default favors latency within the target budget.

## Verification and limits

Both optimized and ASan/UBSan runs passed 54,600 independent comparisons
with a brute-force oracle. Cases include arbitrary IDs through UINT32_MAX,
ties, repeated words, seams, poles, dense clusters, axis rotations, strip
ends, displaced origins, short and missing terms, zero, infinity and the
two floating-point neighbors of exact radius boundaries. The shared driver
also checked against its reference and sampled scans. Sanitized Clang
reported missed loop unrolling, with no sanitizer findings.

Retained bytes include vector capacities, index objects and row block
padding. Caller data, temporary builds and allocator metadata are excluded.
The 128-byte goal is soft. Fixed overhead on small sets, a large dictionary
or unusually many bands can exceed it. Terms get windows in directory
order while space remains. No updates are supported.

At 10M, four permutations total at most 160 MB. Extrapolating the 1M
bytes per point gives roughly 0.52–1.25 GB of retained index plus 800 MB
of caller points and views, before text, allocator overhead and construction
scratch. These are projections. In particular the row builder can transiently
hold multiple candidate arrays, and compressed offsets can force tree fallback.
Sorting and expected tree construction cost O(n log n) for bounded token
lengths. The actual data distribution controls row construction work, window
coverage and cache misses. More rows fit across the same off-road distance
at higher density. The extension can scan a full band, and tied or poorly
separated data can force linear search. The implementation supports up to
UINT32_MAX/4 input rows due to 32-bit posting offsets. No local runs exceeded
one million points.
