# Wildcard Astra — 54 squares

One number doubles as a printable address and a temporary sort key.
After sorting, throw every key away. A second trick makes a token into
a geographic data set by deleting all the other rows from that order.
Keep just the positions of the survivors. Each such sequence gets its own
small, pointer-free pyramid of 3D boxes. There is no token column in the
point table and no token test inside the search loop.

## Reproduce

On a 64-bit POSIX host with C++17 and Python 3.10+, from the repo root:

```sh
(cd entries/wildcard-astra && ./prepare && python3 test.py)
python3 arena/judge.py entries/wildcard-astra
python3 arena/judge.py entries/wildcard-astra --n 100000 --seed 719
python3 arena/judge.py entries/wildcard-astra --n 1000000 --seed 713
```

The run wrapper compiles on first use if necessary. From this directory
use `./run build POINTS INDEX`, then `./run query INDEX`. Query, encode
and decode consume the mission's TSV streams and flush every result.
The local test uses the arena oracle, including radii at and one floating
point step below sampled distances. It also exercises empty files, wide
IDs, ties, sparse terms, layer boundaries, cube corners and random codes.

## Why the code works

Normalize the date line and poles. Project the unit direction onto the
cube by dividing by its largest absolute component. Its axis and sign
select one face. Divide each face into a 3 by 3 grid and interleave the
local x and y bits inside each square, most significant pair first.
The rank is the tile number times 4^depth plus that Morton suffix.
Dropping pairs reduces precision. Convert the rank to big-endian base 94
(ASCII ! through ~), preserving leading zeros. Length selects precision.
Shorter forms at depths 9 and 15 are used whenever the rank fits.
The fine code's fixed width preserves bytewise order. There are no
external tables, persistent decoder bytes or locality-dependent hints.

| error budget | depth | cells per face edge | chars | upper bound (m) |
| --- | ---: | ---: | ---: | ---: |
| 3 m | 20 | 3145728 | 7 | 2.865 |
| 100 m | 15 | 98304 | 5–6 | 91.655 |
| 10 km | 9 | 1536 | 3–4 | 5865.857 |

With N cells per edge, the straight segment from a face point to its
cell center has length at most sqrt(2)/N. Along the entire segment the
norm is at least one. The derivative of radial normalization projects
onto the tangent plane and divides by the norm, so the spherical image
has no greater length. The shortest great-circle path is at most that
long. Multiply by 6371000. The slack also absorbs ordinary double
roundoff. The price of dense ASCII is punctuation, no checksum and
poor spoken readability. A coarse rank is a prefix in bits, only
recoverable from a fine string after unpacking base 94.

## Exact search

The file maps read-only. Binary search the sorted dictionary, or select
the whole point array for a wildcard. Each view has blocks of 16 points,
then groups of eight boxes per level until at most eight boxes remain.
Counts and child offsets follow from the sequence length, including the
short final block. Views with at most 16 entries scan directly.

For a unit query vector the Euclidean distance to a box lower-bounds
the chord to every contained point. Chord length increases with angle
through pi. Visit siblings by increasing lower bound for finite k.
Keep the best k (distance, ID) pairs in a max heap and prune only beyond
the current radius or worst retained distance. Equality remains live for
smaller IDs. Unlimited k collects every in-radius point. Final distances
use original doubles and the judge's wrapped haversine and pole formula.
Sorting retained pairs completes the result. A missing term is empty.

The traversal expands the chord cutoff by 2e-7. Rounding a unit coordinate
to binary32 moves it at most 2^-25, hence a box can miss a point by at
most sqrt(3) times that. Parent reductions introduce no further rounding.
The remaining margin covers ordinary binary64 trig and conversion errors
on the tested host. Even near antipodes, the comparison uses chord units,
where the haversine is one quarter of squared chord. This is an engineering
margin assuming conventional libm accuracy, not a certified interval proof.
It never enlarges the final radius filter.

## Costs and limits

On the tested ABI the file contains a 56-byte header, 24 bytes per point
(lat, lon, ID), 4 bytes per posting (one per point), 40 bytes per term
plus its bytes, and 24 bytes per box. For long sequences each pyramid
costs about 24/16 × 8/7 bytes per row. Two views per point bring the
total near 31.43 bytes per point before dictionary and rounding overhead.
IDs beyond uint64 trigger a trailing decimal string pool with monotone
offsets for large IDs. No sidecar files. The format assumes trusted local
files and matching native layout and endianness. Posting positions limit
the build to 2^32−1 rows. Builds are in memory, O(n log n) time and
linear space for bounded word and ID lengths. Updates require a rebuild.

Opening maps the file without reconstructing any levels. A query uses
O(log n + h) scratch for h retained results. Worst-case work for m rows
in the chosen view is O(m log(m+1)). A million points at one coordinate
force every tied box to be visited even for k=1. Sparse terms can scatter
reads across many pages, and a block straddling a Morton discontinuity
can enclose a large empty region. Neither case affects correctness.
