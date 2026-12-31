# Compiler Astra

A build chooses a different search plan for each subtree. A token may get
a private spatial tree, share leaves with other words, or do both in
different regions. One mapped file holds one copy of each point. A separate
fixed grid keeps printed addresses stable when the database changes.

## Reproduce

Use a little-endian POSIX machine with C++20 and Python 3.10+. From this directory run

```sh
./prepare
ASTRA_STATS=1 python3 test.py
cd ../..
python3 arena/judge.py entries/compiler-astra
python3 arena/judge.py entries/compiler-astra --n 100000
python3 arena/judge.py entries/compiler-astra --n 1000000
```

The wrapper compiles on first use if needed. Prepare before timing.
Set ASTRA_STATS=1 on build to see split counts and leaf bytes on stderr.
Tests compare complete ordered results with brute force using the public
judge's distance formula and exercise inclusive radii, duplicate positions,
seams, poles, empty data, 64-bit IDs, bitmap collisions and grid corners.

## Compilation

Map words to sorted dictionary positions and positions on Earth to unit
vectors. At each node, bin the rows in 12 equal intervals along each of
x, y, z and dictionary position. Prefix and suffix summaries let the
compiler score all nonempty cuts. For each child add

```
(rows + 8) * (0.32 + 0.68 * area) * (0.25 + 0.75 * coverage)
```

Here area is the child's squared box diagonal divided by the parent's,
or one for a degenerate parent. Coverage is the lesser of two child/parent
ratios, dictionary span and number of occupied bits in a 64-bit term
bitmap. These are heuristic estimates. The fixed terms allow for node
overhead, searches crossing many cells and wildcard requests. Partition
in place at the lowest scoring cut. Stop at 40 rows, no available split
or depth 48. Axis choices disappear from the file because the reader only
needs the resulting child summaries.

A leaf picks four byte widths. Store the XOR of each binary64 coordinate
with the first value, dropping high zero bytes common to the whole leaf.
Subtract local minima for IDs and terms. Constant columns take zero bytes
per row. Coincident leaves sort by ID so a top-k scan can end early.
The 24-byte header precedes 48-byte nodes, 64-bit string offsets, concatenated
words, leaf streams with 26-byte headers and eight final read-padding bytes.
The reader maps the file and binary searches terms in place.

## Search and correctness

Canonicalize the two representations of the date line and collapse pole
longitudes. Every descendant term passes its ancestors' range and bitmap
checks. Collisions only add work because individual rows are checked.
Traverse boxes in increasing distance from the query unit vector. Squared
distance to a box bounds squared chord distance to any enclosed vector
from below. Chord length increases with central angle up to the antipode.

A unit vector rounded to binary32 moves by at most sqrt(3) times 2^-24
in Euclidean norm. Increase the chord cutoff by 2e-7 before squaring to
cover that movement and leave slack for double arithmetic. The numerical
argument assumes ordinary accurate platform trig functions. Infinite
or antipodal cutoffs disable spatial rejection. Prune only strictly beyond
the cutoff. Reconstruct coordinates bit for bit and apply the judge's
double haversine convention, including its special pole formula. Apply
both filters before retaining the smallest (meters, unsigned ID) pairs.
A full max heap supplies a tighter cutoff without excluding equal-distance
ties. Unlimited requests collect all matches. Sort retained pairs for output.

## Addresses

Use latitude rows of equal height and twice as many longitude columns.
The row-major integer is printed with leading zero digits. Length selects
the grid. No dataset metadata is required.

| Error (m) | Rows | Radix | Characters |
|---:|---:|---:|---:|
| 3 | 4720000 | 90 | 7 |
| 100 | 141600 | 60 | 6 |
| 10000 | 1416 | 46 | 4 |

Each radix raised to its length covers at least twice the squared row
count. Decode to the cell center. A straight segment in latitude and
longitude has spherical length at most R times its Euclidean angular
length because the longitude coefficient is cos(latitude) in magnitude.
Thus center error is bounded by R*pi/(sqrt(2)*rows), strictly inside
each budget. Decoder constants are a 90-byte alphabet and three triples
of 32-bit integers (126 logical bytes, embedded in the program). The
finest addresses include punctuation and have no typo correction.

## Cost and failure modes

For N points, V words and maximum depth D, planning takes O(ND) plus
dictionary sorting and possible coincident-run sorting. Build memory
is linear in rows and vocabulary. With B visited or queued nodes, S
scanned records and H retained results, search costs O(log V + B log(B+1)
+ S log(H+2) + H log(H+1)) ignoring word lengths. Scratch space is
O(B+H). A query can visit the whole tree.

On the default seed the public judge passed 104 queries and 60 codes
at each size. Index sizes were 38,989 bytes for 2,000 rows, 1,911,554 for
100,000 and 18,586,140 for 1,000,000. The million-row plan used 36,238
spatial cuts and two token cuts. In contrast the 5,012-row mixed test
used one spatial cut and 186 token cuts. Many independent words spread
across the globe can make overlapping term subtrees expensive for
wildcard queries. The cost model has no query feedback. Sub-meter clusters
may also collapse into one float box and force a scan.

Assumes valid inputs, positive uint64 IDs, 32-bit row and node counts,
leaf start offsets below 4 GiB and trusted files produced by this ABI.
The index uses native struct layout. Floating-point ranking can vary
across math libraries at extremely close ties or exact radius boundaries.
The public runs are correctness diagnostics, not latency benchmarks.
