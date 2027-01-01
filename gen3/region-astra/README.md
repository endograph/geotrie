# Region Astra

This is an independent C++20 implementation of all five Gen3 region kinds.
From the repo root, run

```sh
cd gen3/region-astra
./prepare
./run build /absolute/path/to/input /absolute/path/to/index
./run query /absolute/path/to/index < /absolute/path/to/queries
python3 -B test.py
python3 -B test.py --bench
cd ../..
TMPDIR="$PWD/gen3/region-astra" python3 -B arena/gen3/judge.py region-astra
```

The launcher builds if necessary. No dependencies beyond a C++20 compiler,
a POSIX shell, and Python for tests. Query reads the single index file,
then flushes one sorted line per window. The optional `scan` command
uses the same geometry records and predicates with linear AABB filtering.

## Address and cover

Start with the closed XY square from -2^20 to +2^20 on both axes.
Each step appends the two Morton bits (high Y, high X). Build descends
into each child intersecting the geometry, testing the actual shape.
Closed children share seams. If the object's entire projection fits on
one side of a split, only that side is needed, with ties going high for
a point. Query traverses closed bounds on *both* sides of a seam, so even
an instantaneous contact with the omitted copy is found.

Each branch stops independently at 12 or fewer references or unit width.
An individual geometry also stops if its longer XY span reaches eight
cell widths (four for V). This bounds replication of large shapes while
small neighbors keep descending. A filled polygon covering the whole
cell without an edge contact stops immediately with an interior bit.
Other postings require refinement, even in a coarse bucket.

The serialized tree stores prefixes implicitly in preorder. Each node
has a range of local postings, the first index after its subtree, and
the union of descendant and local object bounds clipped to the cell in
XY. Z and time participate in pruning without subdividing static objects
along unbounded dimensions. A miss skips the entire subtree. A visited
interior posting proves an XY hit because the window overlaps a subset
of the certified cell. We still check the object's own Z and time.
For other postings the first visit tests the *whole* object against the
*whole* query, so a per-query generation stamp safely suppresses all
later copies, including after a miss.

## Exact predicates

P and V need only closed bounds. L and T intersect the feasible intervals
of a common segment parameter in X, Y and, for T, time. Each interval
starts clipped to [0,1]. Constant axes are checked directly. Positive
denominators allow integer cross multiplication and preserve equality.
A binary search skips trajectory segments ending before the window.
For G, any edge intersection counts, including a polygon entirely within
the query. Otherwise the connected rectangle lies wholly on one side of
the boundary. A half-open horizontal ray parity test at its lower left
corner determines which, independent of winding. The same test certifies
interior cells during build. Differences are bounded by 2^21, so products
and differences of two products fit signed 64-bit integers.

## Measurements and tests

On this arm64 Mac with Apple Clang 21, -O3, Python 3.15, seed 729,
the benchmark built 100,000 objects (equal counts per kind, XY origins
uniform within ±900,000, scales 1 through 100,000) in 0.114 s including
launch and file I/O. The file was 13,513,128 bytes with 70,894 nodes,
697,869 references and 55,048 interior flags. Separate macOS
`/usr/bin/time -l` runs on the engine reported peak RSS of 28,590,080
bytes building and 15,794,176 bytes querying.

For 2,000 identical windows of widths 0 through 10,000, median elapsed
time across five alternating runs was **29.3 ms indexed vs 406.6 ms
linear** (13.9×). Both include process startup, reading the same index,
sorting, formatting and flushing results. The harness compares every
output line. This is a selective workload. On the dense 2,000-object
test with origins within ±1,000, the single runs were 40.9 vs 44.0 ms
for 1,000 windows. Broad windows can visit most postings and lose to scan.

The small tests include explicit expected answers for concavity, split
planes, repeated vertices, unsigned IDs, endpoint and fractional-time
contacts, no extrapolation and large coordinates. They force an interior
reference in the first slot and check persistence after removing source
data. Scan comparisons isolate traversal errors. The separate mission
judge checks the predicates against its Python rational oracle.

## Costs and extensions

The native binary layout uses 40 bytes of headers, 48 per object, 12
per stored vertex, 44 per node and 4 per posting on this ABI. Query adds
four bytes per object for stamps plus an output vector. Build also holds
child lists along the active path (at most 21 splits) and vector spare
capacity. Build work depends on edge counts times cells tested. Complex
polygons can require repeated full edge scans. Query work is proportional
to visited nodes and references plus refinement and sorting hits. Very
long paths or broad Z/time ranges can make pruning weak. Files assume a
trusted same-ABI reader, valid mission inputs and 32-bit array offsets.
Updates currently require rebuilding.

A point search can reuse these Morton partitions and escape offsets with
a point-only tight bound and a contiguous range of point IDs per subtree.
Skip a subtree when its minimum squared distance exceeds the current
kth distance, preserving ties. For spherical data, first prefix by cube
face, split arcs conservatively at seams and refine with robust spherical
arc and winding predicates. For holes, include all ring edges in boundary
tests and combine ring parity before certifying interior. For moving
extended shapes, index conservative swept bounds per time segment under
a shared object ID and refine continuous contact over the clipped time
interval. Deduplicate successful IDs or test all segments before stamping
a miss.
