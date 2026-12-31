# Curve Astra

A static, offline C++17 index. The build learns one binary spatial order
from the point distribution. Every token reuses that order. The address
codec is a second, fixed spherical sweep so addresses survive rebuilds.
The public string cannot be used directly as a storage key.

## Run

From this directory on macOS or Linux with a C++17 compiler and Python 3.10+:

```sh
./prepare
python3 -B test.py
cd ../..
python3 arena/judge.py entries/curve-astra
python3 arena/judge.py entries/curve-astra --n 100000 --seed 319
python3 arena/judge.py entries/curve-astra --n 1000000 --seed 821
```

The executable wrapper also compiles on first use. Commands follow MISSION.md.
The test program uses the arena oracle for randomized and adversarial
differential tests and checks band corners, canonicalization and random
round trips in separate processes.

## Learning the order

Map each place to a Cartesian unit vector. At each prefix of the curve,
consider 16 equal bins on each of the three axes within the occupied
extent. Score each feasible cut by the sum over its two halves of

    population × squared diagonal of the occupied box.

This approximates the cost of a neighborhood search when origins follow
the data and squared diameter approximates the area visited. It needs no
query log. Require at least a quarter of the mass on both sides. If all
cuts fail, bisect at the median on the widest axis. Reflect the direction
of the next cyclic axis in the second child to alternate the sweep. Stop
at 24 records. This is a data-dependent Morton-like order with variable
split locations and axis schedules. There is no continuity guarantee.
A record's implicit code is its path followed by its position in the leaf.

The build discards the cuts and stores just the permutation as physical
row order and a preorder directory of occupied bounding boxes over its
intervals. Each token gets increasing row numbers, with a balanced interval
directory on that subsequence if it exceeds 24 hits. This pays four bytes
per point to eliminate token rejection at query time. The wildcard touches
only the primary order. Rare tokens can use a single scan. Exact names
are binary searched in a sorted dictionary.

## Exact selection

The index keeps the original binary64 degree pair after normalizing the
date line and poles. A query traverses the relevant interval directory,
visiting the closer box first. Distance to a box lower-bounds Cartesian
chord distance to every enclosed point. For angular distances in [0, π],
squared unit chord is 4 sin²(angle/2), monotone throughout. A box is
discarded only if its lower bound exceeds the active threshold. Float
box endpoints are expanded by 6e-8 per axis (more than half a float ULP on
[-1,1]), and the squared chord threshold gets 1e-13 absolute slack for
binary64 trigonometry and rounding. These are conservative engineering
margins for ordinary IEEE math libraries. They do not widen the result
radius. The code disables fused contractions and uses the judge's
haversine evaluation and explicit pole rule at leaves.

Only radius-qualified rows enter the result. When k is positive and
smaller than the population, a max heap keeps the best k pairs of
(distance, numeric ID). Once full, its worst distance can only decrease.
Strict pruning preserves ties. Unlimited requests collect all qualifying
pairs. Final lexicographic sorting gives the requested order. Duplicate
points can force a full walk, especially when the kth distance is zero.

## Fixed spherical sweep

For tolerance e choose B = ceil(πR / (0.9999 √2 e)) equal latitude bands
of angular height h = π/B. Sweep successive bands in alternate longitude
directions. The first sector number in band i is

    A(i) = floor(4π sin²(ih/2) / h²) + 5i.

The difference A(i+1) − A(i) is at least 2π/h times the band's mean
cosine of latitude plus four. Cosine is 1-Lipschitz, so its maximum
exceeds its mean by at most h/2. Four exceeds π, leaving room for
roundoff even at the finest scale. Thus the longitude width times
the maximum cosine is at most h. A straight segment in latitude and
longitude from the center to any point in the cell has length at most
R h/√2 by the spherical line element. The great-circle path is no longer.
The small extra margin covers floating point boundary decisions.

Encode sector numbers in base 94 using printable non-space ASCII. Length
identifies the tolerance. Coarse uses 3 or 4 characters, medium 5 or 6,
fine 7. A cyclic shift puts the shorter representations around the
equator. Leading exclamation marks are significant. Decoding binary
searches A, using O(log B) time and zero stored table bytes. Punctuation
requires quoting in shells and URLs and can be awkward to dictate.

## Costs and limits

The native-endian file has a 32-byte header, 24 bytes per point, 4 bytes
per posting, 32 bytes per interval node, 24 bytes per distinct term,
and the concatenated token bytes. No sidecar or training file. The
query process maps the file read-only and retains scratch space up to
its largest result heap or list. Opening maps without a linear scan.
Build takes O(n log n) work for bounded-length terms and O(n) temporary
space plus names. Worst-case search visits all rows of the selected
population m and costs O(m log m) including sorting. With a small k the
worst time is O(m log(k+1)), with O(k + log m) scratch.

Long thin clusters, query origins far from the data, and sparse token
subsequences crossing several spatial cuts can make the boxes loose.
A vocabulary of singletons makes dictionary overhead dominant. The
learning objective is a heuristic and has no measured advantage over
a fixed curve here. Updates require rebuilding. Assumes valid inputs,
trusted same-ABI indexes, unsigned 64-bit IDs and counts/offsets for
points, nodes and token lengths fitting 32 bits. Floating-point equality
at razor-thin boundaries can depend on the math library.

## Local validation

Apple clang 21 on arm64 macOS. All three commands above passed 104
queries and 60 codes each. Index sizes were 72,919, 3,515,575 and
35,362,167 bytes respectively. At one million points, the judge reported
0.5513 seconds for build including process startup after preparation,
and mean code lengths of 7, 5.8 and 3.8 at 3, 100 and 10,000 meters.
These are single-run diagnostics. The judge does not isolate kernel
latency, resident memory or open time. The separate differential suite
passed, including 36,162 code round trips.
