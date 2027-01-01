# Astra

Astra chooses the order of quadrants and the direction of child traversals
by measuring the boxes of actual 64-record pages. The codec uses only the
resulting tree. It retains no samples, windows or page contents.

## Reproduce

From the repository root on the runner's Apple Silicon host, run

```sh
sh curves/astra/test.sh -fsanitize=address,undefined
TMPDIR="$PWD/curves/astra" sh arena/curves/run.sh astra 50000 42
sh curves/astra/bench.sh -DASTRA_UNTUNED
TMPDIR="$PWD/curves/astra" sh arena/curves/run.sh astra 25000 73
```

The independent test checks both inversion directions, all prefix lengths,
all four corners, sibling containment, suffix independence, exact side lengths,
shuffled recompilation and exhaustive coverage within selected 256-key
intervals. It includes empty data, repeated points, extreme radii, coordinate
limits and splits at the high bit. The test build also checks that the compiler's
final row order agrees with the public encoder.

## Measurements

Each cell gives p95 pages / p95 contiguous runs on 1,024 held-out windows.
The shared driver verified exact hit sets and reported a normalized span of 1
at depth 16 in every case. See results.csv and untuned.csv for raw data at
50,000 points, seed 42.

| Distribution | Morton | Hilbert | Untuned | Astra |
|---|---:|---:|---:|---:|
| Uniform matched | 9 / 4 | 6 / 3 | 6 / 3 | 6 / 3 |
| Uniform shifted | 18 / 6 | 14 / 4 | 14 / 4 | 14 / 4 |
| Cities matched | 35 / 7 | 34 / 5 | 34 / 5 | 33 / 5 |
| Cities shifted | 40 / 6 | 38 / 5 | 38 / 5 | 37 / 4 |
| Roads matched | 7 / 4 | 5 / 2 | 5 / 3 | 5 / 2 |
| Roads shifted | 15 / 6 | 13 / 4 | 13 / 4 | 11 / 4 |
| Coast matched | 25 / 7 | 21 / 5 | 21 / 5 | 21 / 5 |
| Coast shifted | 41 / 8 | 38 / 6 | 38 / 6 | 37 / 5 |

Disabling both optimization passes preserves the same tree, lookup table
size and Morton tails. Tuning improved four page counts and three run counts
over this initialization. Compile time rose from 2.6–2.9 ms to 37–46 ms.
Models occupied 53,304–78,128 bytes. Encoding took 4.1–13.3 ns/point,
versus 27.9–36.1 for Hilbert and 1.3–1.9 for Morton. These are single-run
timings under shared load. Fewer pages can still cost more CPU. On shifted
coast, p95 search took 4,709 ns versus Hilbert's 4,416 ns.

At 25,000 points, seed 73 (check.csv), Astra beat Hilbert on four of eight
page counts and two run counts, tying the rest. Neither experiment guarantees
the same outcome on future distributions.

## Compiler

1. Sort by Morton key. Allocate a quadtree down to eight points per leaf,
   exhausted bits or the 1 MiB retained allocation budget. Initialize internal
   nodes with Hilbert orientations. Unallocated children use Morton order,
   including every empty child.
2. In each of two bottom-up sweeps, try all 16 legal quadrant orders at each
   node spanning a page boundary. Choose the first axis, which half comes
   first, and independent directions within both halves. Then greedily try
   reversing each whole child. Each trial repacks the affected row interval
   and scores intersected pages plus the neighbors on either side. Accept
   strict improvements only. The second sweep accounts for changes in page
   alignment made by ancestors.
3. Let r be the mean training radius, falling back to the uniform page side
   length without training. For a page of width w and height h, put
   A = wh + 2r(w+h). This is the area of centers whose disks touch the box,
   less the constant disk area, ignoring domain clipping. Charge
   sqrt(A) + 0.32(w+h). For adjacency, expand both boxes by r along each
   axis and compute their overlap O. The area of centers touching the current
   expanded box alone is A + 4r² − O. Charge 0.65 times this area divided by
   w+h+2r+1 as a proxy for starting a run. The square approximation makes
   intersection cheap. The weights are heuristic. Ignoring center frequencies
   reduces sensitivity to training hotspots. This objective targets typical
   locality and does not directly minimize quantiles or internal box visits.
4. Pack each node into eight bytes with a child base, presence mask, forward
   and inverse permutations and reversal mask. Children are contiguous in
   physical quadrant order. A 16 KiB table maps the first six Morton digits to
   the encoded prefix, pending reversal and continuation index.

Sorting takes O(n log n). Each sweep has bounded trials per node and scans
O(32n + 64B) records for B nodes up to constant factors. Temporary space is
O(n+B). Encoding walks at most 26 nodes after the lookup. Decoding and bounds
walk at most 32. Recompile with the same floating point settings (contraction
disabled) for repeatable cost comparisons. Large insertions or page size
changes can invalidate the layout advantage while preserving correctness.

## Why every prefix works

A full digit is a permutation of the four equal squares. Its first bit always
selects two adjacent squares sharing one coordinate bit. Complementing all
remaining key bits reverses an interval and preserves both properties. The
Morton suffix follows the same rules. Induction gives a square at every even
depth and a 2-to-1 rectangle at every odd depth, ending in individual points.
For a partial digit, XOR of the two possible inverse quadrants identifies the
single unfixed axis bit. Filling that bit and all lower bits with zeros or ones
gives the inclusive limits. No point occupancy assumption enters the inverse.

## Persistence and Earth

A proposed v1 file stores a magic, version, coordinate convention, node count,
and the eight-byte nodes in explicit little-endian field order, followed by a
checksum. Validate count, child ranges, acyclicity, depth and permutations
before loading. Regenerate the lookup table. Pin the model version and content
identifier to each sorted index since a recompiled order can change old keys.

For Earth, project onto six cube faces with deterministic edge ownership and
quantize each local axis separately. Use a face ID plus the 64-bit key and a
model per face. Search all faces touched by a spherical cap using conservative
projected bounds, then check exact geodesic distances on original coordinates.
Rectangular guarantees apply in each face's coordinates. Six full faces need
a separate face identifier to retain all 64 bits of resolution.
