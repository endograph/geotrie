# Hardware Astra

A single mmap file and a single-threaded C++20 reader. My bet is that
checking four compact bounds in parallel, then reading a handful of nearby
original records, pays for the extra spatial metadata. Human codes use a
separate grid so spatial layout can change on every build.

## Reproduce

Run from entries/hardware-astra with recent Apple Clang, POSIX mmap and
Python 3.10+ for tests. The wrapper also compiles on first use.

    ./prepare
    python3 -B test.py
    python3 -B bench.py 100000
    python3 -B bench.py 1000000
    cd ../..
    for n in 2000 100000 1000000; do
        python3 -B arena/judge.py entries/hardware-astra --n "$n"
    done

Use ./run build POINTS INDEX, ./run query INDEX, ./run encode and
./run decode with the mission TSV formats. Tests cover empty input, leaf
split transitions, high unsigned IDs, repeated positions, seams, poles,
token skew, random oracle comparisons, 5,000 exact boundaries and their
immediate floating-point predecessors, and 15,039 code round trips.

## Layout and search

Build unit vectors, bisect by median along the longest Cartesian axis twice
per node, and recurse until at most 16 rows remain. Emit points in leaf
order. Repeat on each token's subset with a permutation of row numbers.
Tiny terms cost no internal nodes. Binary search over a sorted dictionary
selects a root, so even common tokens need no string comparisons in leaves.
Wildcard scans are contiguous. Filtered scans pay one additional indirect
load. Build takes expected O(n log n) work plus dictionary sorting and
O(n + dictionary bytes) workspace.

The native ABI file contains a 128-byte versioned header, 128 bytes per
internal node across both trees, 24 bytes per row (two doubles and uint64
ID), 16 bytes per distinct term, 4 bytes per posting (one per row) and
concatenated term bytes. No sidecar. Nodes store six float4 vectors of
child extrema followed by four offset/count pairs. At query time SIMD
computes squared distance to all four boxes together. Apple Clang emits
four-lane NEON instructions on the M4. A four-slot insertion sort visits
promising children first for limited queries. Unlimited searches skip
this sort. A reused vector holds a max heap of at most k hits or the
full result, then sorts by (distance, ID). Worst case O(n log n) query
time, O(log n + result capacity) scratch including the traversal stack.

For unit vectors, chord length is 2 sin(angle/2), monotone through the
antipode. Distance to a containing Cartesian box lower-bounds every
descendant chord. Reject only above the current cutoff, revisiting that
decision after each sibling. The cutoff starts at the inclusive radius
and can shrink when the heap fills. Equal scores stay eligible. Float
bounds are on rounded vectors, so inflate the cutoff by 0.000002 unit
chord (about 12.7 m locally) before squaring. Under ordinary IEEE rounding,
coordinate conversion contributes at most 2 sqrt(3) times 2^-24 absolute
error for a pair. Subtracting, squaring, adding three terms and rounding
the threshold cost under 0.000001 more in chord length at chords up to 2.
This assumes normal system libm accuracy, including near antipodes.
A latitude gap is at most the central angle, which is at most pi/2
times chord. Use that and a cheap haversine estimate for early rejection.
Survivors use the judge's wrapped double haversine and pole rule with
the original coordinates. Disabling contraction and builtin pow matters
for last-bit inclusive boundary cases on this host.

## Addresses

Length selects the grid. For 3, 100 and 10000 m, respectively, use
4,750,000, 142,000 and 1,420 latitude bands and twice as many longitude
columns. Encode the row-major cell number in 7, 6 or 4 digits using the
first 90, 64 or 48 characters of a fixed alphabet. Decoder constants
occupy 91 bytes including NUL plus three 24-byte grid descriptors in
source representation. No data-derived metadata. Normalize +180 to -180
and pole longitudes to zero before indexing, clamping the north edge.
Decode to the cell center. The spherical metric contracts longitude by
cos(latitude), so even a straight path in coordinate space costs at most
R pi / (sqrt(2) bands) to the center, respectively below 2.980, 99.668
and 9966.764 m. The finest alphabet includes punctuation and confusable
characters. There is no checksum.

## Local diagnostics

Apple M4, Apple Clang 21, Python 3.15.2. All three public judge sizes
passed 104 queries and 60 codes each. The following separate runs use
seed 42, repeat the fixture's 100 generated requests 100 times over
one persistent pipe after a warmup, and include no external baseline.
ASTRA_TIMING=1 records nanoseconds on stderr after EOF. Kernel includes
TSV parsing, lookup, traversal and sorting. Pipe time also includes Python
I/O, scheduling and output formatting. Open covers mapping and header
validation only. Peak RSS comes from wait4 and includes touched mapped
pages. The executable was 82,808 bytes.

| Rows | Prepare s | Build s | File bytes | Build/query peak MiB | Open µs | Launch through first answer ms |
|---:|---:|---:|---:|---:|---:|---:|
|100k|0.901|0.083|4,375,615|12.70 / 5.55|43.5|7.41|
|1M|0.925|0.439|34,335,167|116.81 / 16.39|205.5|8.52|

| Rows | Workload | Pipe p50/p95/p99 µs | Kernel p50/p95/p99 µs |
|---:|---|---|---|
|100k|limited|7.25 / 18.46 / 23.08|1.46 / 11.21 / 15.25|
|100k|missing|5.79 / 8.29 / 9.71|0.17 / 0.21 / 0.25|
|100k|unlimited within 1 km|29.58 / 127.67 / 150.29|12.50 / 99.17 / 122.62|
|1M|limited|9.29 / 28.25 / 37.08|3.00 / 19.25 / 22.75|
|1M|missing|5.96 / 16.58 / 25.38|0.17 / 0.25 / 0.38|
|1M|unlimited within 1 km|312.21 / 1061.58 / 1092.00|261.62 / 906.04 / 929.67|

No censored runs. Repeated requests favor warm caches. This does not
measure cold storage, private distributions, or phone hardware.

## Limits

Many colocated places force all tied leaves to be visited even for k=1.
The float guard also weakens pruning in very dense areas. Broad unlimited
queries pay for sorting and formatting every match. Balanced four-way
splits cause discontinuities in bytes per point at leaf thresholds.
Filtered queries may scatter reads across many pages. This is a trusted
local format for matching architectures, with 32-bit offsets and counts
and positive 64-bit IDs. Header checks do not validate arbitrary corrupt
files. Builds hold the dataset in memory and updates require rebuilding.
