# Tree Astra

The bet is that the best spatial partition depends on the points that can
actually answer a query. A common token concentrated along a river can have
a very different geometry from the whole city. Build a separate balanced
3D k-d tree for each token, and one global tree. The global traversal owns
the coordinates. The token traversals store only permutations of row
numbers, totaling one extra reference per point. Public addresses stay
stable even when every partition changes.

## Run

A POSIX host with a C++17 compiler and Python 3.10+ for tests suffices.
From this directory run

    ./prepare
    python3 -B test.py
    cd ../..
    python3 -B arena/judge.py entries/tree-astra
    python3 -B arena/judge.py entries/tree-astra --n 100000 --seed 737
    python3 -B arena/judge.py entries/tree-astra --n 1000000 --seed 191

The executable wrapper also compiles on first use. The four commands
implement MISSION.md. Build and query take absolute paths. The query
process maps the single immutable file read-only and flushes every line.
The tests remove the input before reopening, compare with brute force,
exercise ties and inclusive boundaries, then send codes through a fresh
decoder including grid corners.

## Why pruning works

Use unit vectors so the seam and poles need no special search paths.
Split along the widest Cartesian coordinate, at a multiple of 16 that
divides the leaf count as evenly as possible. Every node stores a tight
axis-aligned box rounded out to integer units of 1/2147483646 sphere
radii. Its squared point-to-box distance lower-bounds the squared chord
to every descendant. Squared chord increases monotonically with spherical
distance d up to the antipode, as 4 sin²(d/(2R)).

Choose the tree by exact dictionary lookup before searching. Visit the
nearer child first. Initially the cutoff is the inclusive radius, or
infinity. After k valid hits the worst retained distance becomes the
cutoff. Recheck the second box against the updated cutoff. Prune only on
strict excess so a tied point with a smaller ID can win. For unlimited k
the radius stays fixed. At leaves evaluate wrapped haversine in double
precision, with the explicit pole formula, and sort by (meters, numeric
ID). The cutoff has an extra 1e-13 in squared unit chord to absorb
floating-point discrepancies between the two formulas. This is a
conservative engineering allowance, not a proof for arbitrary math
libraries. The final radius comparison has no tolerance. Like the judge,
haversine may collapse almost-antipodal distances into ties.

## File and cost

Native-endian, local ABI, trusted input. A 32-byte header precedes arrays
of double coordinate pairs, 32-bit IDs, 32-bit postings, 24-byte boxes,
16-byte dictionary entries and NUL-terminated strings. Each tree is in
preorder, so a left subtree with L leaves occupies 2L-1 boxes and child
pointers are unnecessary. The dictionary stores name offsets, posting
intervals and roots. If any ID exceeds 32 bits all IDs become numeric
ranks with an additional 4-byte offset per row and decimal strings.
Row counts, box indices and string offsets must fit 32 bits.

For n points, T tokens and B boxes the normal file takes
32 + 24n + 24B + 16T + string bytes. Large trees use about 30 bytes per
point together. Many singleton tokens cost a box and dictionary entry
each. No external data files. Expected build time O(n log n) for
fixed-size keys, with O(n) scratch plus strings. Query needs O(log n)
stack and O(h) hit storage for h returned records, retained across lines
at the high water mark. For v visited nodes and m examined rows the
search costs O(log(T+1) + v + m log(h+2)) including sorting. Spatial
pruning has no worst-case sublinear guarantee. A million coincident
points at radius zero can require a full traversal even for k=1.
Filtered leaves may also incur scattered page reads on cold storage.

## Address

At error e use N = ceil(pi R / (1.4142 e)) latitude rows and 2N
longitude columns. Quantize into half-open cells, clamp the north edge,
fold +180 to -180 and give poles longitude zero. Decode the center.
The spherical metric along the straight segment in angular coordinates
has longitude coefficient cos²(latitude) at most one. Therefore its
length is at most pi R / (sqrt(2) N), below e even at a corner.

Number rows alternating north and south starting at row floor(N/2),
then pack row * 2N + column in base 90. Digits follow printable ASCII
33 through 126 excluding 0, O, I and l. This costs one 90-byte alphabet
plus a literal terminator, with no learned tables or side information.
The 3, 100 and 10000 m grids fit respectively in 7, 6 and 4 digits
(2N² cells). Drop one leading zero digit when present on the latter two
grids. Length then uniquely identifies precision. This favors low
latitudes. Punctuation makes the result less convenient to dictate or
embed in URLs, and there is no typo detection. The code describes a
location independently of the index. Decoding it supplies a query
origin, with the stated uncertainty.
