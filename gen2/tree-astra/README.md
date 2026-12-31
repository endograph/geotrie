# tree-astra

An exact four-way XYZ tree for Apple arm64. The development run beat the
fastest nanoflann control on each reported percentile, but missed 10×.

## Reproduce

From the repo root, using the mission's nanoflann header or Docker image:

```sh
sh arena/gen2/run.sh tree-astra 100000 42
cd gen2/tree-astra
export TMPDIR="$PWD/"
clang++ -O3 -std=c++20 -mcpu=native -ffp-contract=off -I../../arena/gen2 check.cpp -o check
./check
```

For the split ablation, compile from this directory with and without
`-DMEDIAN_ONLY` and use the same seed.

```sh
base=../../arena/gen2
clang++ -O3 -std=c++20 -mcpu=native -ffp-contract=off -DMEDIAN_ONLY -I"$base" "$base/driver.cpp" "$base/control.cpp" entry.cpp -o trial
./trial 100000 42
```

## Design

Tree Opus showed that adaptive cuts save leaf reads. Its 16-way
latitude/longitude bounds, compressed 64-row token groups and refinement
pass make sense when reading a persistent filtered index. For ten XYZ
neighbors they add decoding and candidate work, and longitude needs
special treatment near poles. I keep adaptive cuts but split the widest
XYZ range at its midpoint twice per node. A split with fewer than
max(2, floor(n/5)) rows on either side falls back to a median. This
limits depth and lets empty space between roads guide the cuts.

A 128-byte node holds four boxes in columns and four signed child indices.
NEON computes the four lower bounds together. Search the closer sibling
pair first, nearer child first within each pair. Recheck each bound against
the current tenth distance after earlier visits. There is no priority queue.
Leaves store up to 16 triples in double columns. Two lanes evaluate the
API expression in its specified order. The small sorted array keeps the
worst hit first and shifts only entries beaten by an incoming (distance, ID).
Equality stays searchable. No approximation enters candidate ranking.

For each axis the stored endpoint is rounded to float and moved two float
steps outward. For a query outside that endpoint, when query and endpoint
magnitudes are within a factor of two, query rounding costs at most one
endpoint spacing (half a step at up to twice the spacing). The padding
covers that and endpoint rounding, including power-of-two boundaries.
For more disparate magnitudes the true gap is at least half the larger
magnitude, so query rounding contributes at most two float unit roundoffs
relative to the gap. Subtraction, squaring and two positive additions
still leave ample room in the 1e-5 relative discount (float unit roundoff
is about 6e-8). Subtracting 1e-36 before clamping at zero covers subnormal
absolute errors. This margin also dominates double rounding in dist2.
The search prunes only on strict excess.

## Development evidence

Apple M4, 100k, seed 42, one public driver run, nanoseconds. Each control
column uses the lowest value among leaf sizes 8, 16, 32 and 64.

| Shape | Entry p50 / p99 | Nano p50 / p99 | Entry mean | Nano mean | Entry build ms |
|---|---:|---:|---:|---:|---:|
| Sphere | 500 / 875 | 667 / 1208 | 511 | 699 | 8.1 |
| Urban | 541 / 958 | 792 / 1333 | 520 | 815 | 9.1 |
| Roads | 333 / 625 | 459 / 708 | 323 | 474 | 7.3 |

Separate median-only vs midpoint runs gave mean ns of 517 vs 585 on
sphere, 514 vs 604 on urban, and 716 vs 358 on roads. Host load varied.
The large road gain was the reason to retain midpoint cuts. The public
edge gate and all three distributions passed. The separate check program
passed 4,032 exhaustive comparisons in optimized and ASan/UBSan builds,
including repeated coordinates, date-line and near-pole cases.

## Costs and limits

At 1M uniform points the independent check measured 100 ms build and
92.44 extra bytes/point in vector capacities plus tree metadata. Including
the caller's 32-byte points gives 124.44 bytes/point, excluding allocator
overhead. Build uses a temporary 32-byte/point copy. A 512-byte leaf trades
unused slots for fixed-length vector loads. Capacity starts at n/6 leaves
and n/18 nodes. Excess growth is compacted after build, but sparse leaves
can exceed the memory target and temporary reallocations increase peak use.
Identical sites or many equidistant points can require a linear scan.
Float boxes also lose pruning power for extremely tight clusters.
Filters could use a per-node token summary and per-leaf 16-bit masks,
applying the mask before insertion and keeping the threshold infinite
until ten matching hits have arrived. Filters are outside this API.
