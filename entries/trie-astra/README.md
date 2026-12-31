# Trie Astra

The address is a path in a grid trie. Sorting those paths puts every
prefix in one contiguous range. A build compiles the occupied prefixes
into sibling arrays and discards the keys. The only spatial partition is
the address subdivision. Each retained prefix also has a 3D bounding box
for pruning, so search needn't reconstruct or measure empty cells.

## Run

From the repo root with a C++17 compiler and POSIX mmap available, run

```sh
entries/trie-astra/prepare
python3 -B arena/judge.py entries/trie-astra
python3 -B entries/trie-astra/test.py
python3 -B arena/judge.py entries/trie-astra --n 100000 --seed 181
python3 -B arena/judge.py entries/trie-astra --n 1000000 --seed 181
```

The wrapper also compiles on first use. It implements all four MISSION
commands. The differential tests cover empty and tiny indexes, seams,
poles, duplicates, almost coincident points, exact tokens, unrestricted
queries, ID ties, large IDs, radius rounding and random code round trips.

## Address

Map +180 to -180 and pole longitudes to zero. Split the globe into five
rows south to north and ten columns west to east. Number these 36 degree
squares in row-major order from zero. Append two bits per subdivision,
north as the high bit and east as the low bit. Clamp the north edge to the
last row. The internal key has 28 subdivisions. The address keeps the
root and the first d subdivisions as a single integer in fixed-width
big-endian base 92, retaining leading zeroes. Use printable ASCII 33
through 126 skipping double quote and backslash. Width identifies d.
There are no external decoder tables. Prefixes apply to the unpacked
integer, so comparing text prefixes across resolutions won't work.

| Requested meters | d | Characters | Upper bound in meters |
| ---: | ---: | ---: | ---: |
| 3 | 20 | 7 | 2.70 |
| 100 | 15 | 6 | 86.39 |
| 10000 | 9 | 4 | 5529 |

Each width w satisfies 50 × 4^d ≤ 92^w. Decode to the cell center.
In radians, the sphere's line element is R times the Euclidean line
element with the longitude component scaled by cos(latitude). Thus the
straight segment in coordinate space gives a surface path of length at
most R × (π/5) / (√2 × 2^d). The shortest arc is no longer. Floating
point grid rounding near cell boundaries is well below the spare margin.

## Search and correctness

The global trie addresses sorted original points. A lexicographic token
dictionary locates a second set of tries over row references, grouped
by exact word and sorted within each group by global position. A group
of up to 32 points is scanned directly. Larger groups split at the root,
then at the highest differing bit pair until there are at most 16 points
or all remaining keys coincide. Skipping shared digits preserves every
candidate. An absent token has an empty range.

Map each original coordinate to the unit sphere. The distance from a
query vector to the axis-aligned box enclosing a prefix is a lower
bound on every descendant chord. Chord length 2 sin(distance / 2R)
is monotone up to the antipode. Search visits siblings in increasing
bound order for limited queries, maintaining a max heap of the best k
(distance, ID) pairs. Once full, its worst distance tightens the radius.
Only strictly larger bounds prune, preserving candidates tied on distance.
Binary32 box endpoints round by at most 2^-24 per axis, so we expand
the chord cutoff by 2e-7, greater than √3 × 2^-24 with room for double
roundoff. This allowance only affects traversal. Leaves use original
doubles and the judge's haversine, pole rules and inclusive cutoff.
Compilation disables contraction and builtin pow substitution to match
the oracle's rounding of squares on this host. Unlimited searches collect
and sort all qualifying pairs.

## Costs and limitations

The native binary file consists of a 56-byte header, 24 bytes per point,
4 bytes per reference with up to 4 bytes total padding, 32 bytes per
node across both sets of tries, 16 bytes per dictionary entry including
the wildcard, and NUL-terminated token bytes. Open maps the file read-only.
Build uses O(n log n) comparisons and holds rows, token strings, references
and nodes in memory. Query uses O(log vocabulary) string comparisons for
a token, bounded-depth traversal, and O(m) result space for m returned
points. With v nodes visited or tested and s points scanned, time after
lookup is O(v + s log(m+2)), including output sorting.

A million coincident points produce a single oversized leaf even for k=1.
Very broad queries can likewise scan everything. Boxes can be loose, and
the per-token tries trade storage and scattered point accesses for early
filtering. The index is immutable and assumes trusted input and a matching
native ABI. IDs are unsigned 64-bit, row counts below 2^31 and node
offsets below 2^32. Address punctuation requires care in shell commands.
Floating-point distance follows the local oracle, including its limited
resolution near antipodes. No cross-libm bit identity is promised.
