# hardware-opus

Exact nearby search and self-contained addresses in one C++20 binary with no
dependencies. The bet: at a million places the arithmetic is nearly free, so
the design should minimise cache lines touched and branches guessed wrong.

```sh
./prepare                                   # c++ with C++20; ./run also does this if engine is missing
python3 ../../arena/judge.py .              # public judge
python3 tests/test_engine.py                # all tests, or name classes to run them side by side
python3 tests/measure.py 1000000 city       # end-to-end measurements
./run bench INDEX 16 < QUERIES              # in-process kernel time and work counts
./run stats INDEX; ./run verify INDEX       # bytes by section; full checksum
```

After editing `src/`, run `./prepare` again. `run` does not check for staleness.

## Architecture

**The file is the data structure.** Opening is one `mmap` and a header check.
Median splits on the widest axis of the unit sphere are cut so that every leaf
holds 64 rows and every subtree is contiguous. Position gives topology, so
there are no child pointers.

**Hot and cold bytes are separate.** A search reads only:

* 16-way nodes with child boxes stored as columns (0.41 B/row).
* Leaves of three `u16` columns, 6 B/row. A full leaf is 384 bytes. Codes are
  relative to the leaf's box, which the parent already stores, so precision
  adapts to density at no cost.

Exact coordinates and IDs are touched only for answers and ambiguous rows. They
are bit-packed per leaf against a base, as decimals when that reproduces every
double, otherwise as ordered double bits. Every value is checked at build.

**A token filter is a pair of loop bounds.** Up to eight tokens with at least
1/32 of the rows get a slot. Rows in a leaf are grouped by slot, so filtering
means scanning a subrange. One byte per child records which slots occur below
it. Other tokens get their own tree of row references. With 64 rows or fewer
they are just a list.

**No heap over nodes.** Descent keeps one 16-lane frame of bounds per level and
picks the nearest child by SIMD minimum. Inside a leaf, a few counting passes
find a cut that holds k rows before any candidate is emitted.

**Most rankings need no trigonometry.** Each candidate has a distance and an
error bound. Disjoint intervals prove the order. Only overlapping runs, and
rows on the radius, evaluate the reference haversine.

**Addresses.** A code is an integer in bijective base 94. Integers are dealt to
10 km cells, then 100 m, then 3 m, so length carries precision with no metadata
symbol. Within a precision they are dealt outward from 25 N, which puts the
short codes at roughly 1 to 56 N (10 km) and 3 to 53 N (100 m). Cells are
staggered rings, close to a hexagonal cover: density 1.212 at 3 m against the
optimal 1.209. There is no table; blocks are recomputed at startup using only
IEEE `+ - * / sqrt`, so libm cannot change an address.

The spatial index does not use the address. Boxes adapt to data, addresses must
never change, and I found no reason to couple them.

## Why the answers are exact

1. Final distances repeat the judge's operations in order with the same libm.
   FP contraction and builtin rewriting are off. This matters: `x**2` in Python
   is libm `pow`, which differed from `x*x` for 67,001 of 50 million inputs here.
2. The reference chord differs from the true chord by under 7e-15 (unit radius):
   about 2.1e-15 from longitude wrapping, 1e-15 from radians, 1.3e-15 relative
   error, and the rest from unit vectors. The engine allows 4e-14, or 0.25 um.
   Working in chords avoids the haversine's poor conditioning at antipodes.
3. Quantisation error is at most half the cell diagonal. The single precision
   filter adds 2^-21 times the span, against a derived need of about 4.5 * 2^-24.
4. A node or row is skipped only if its lower bound exceeds the upper bound of k
   rows. Rows outside the radius may be among those k: any eligible row is no
   farther than an ineligible one, so it still survives the cut.
5. Intervals that do not overlap differ by more than the metric's rounding, so
   the reference distances are strictly ordered. Overlaps sort by (distance, ID).

`encode` measures the distance to the centre it will print. If no cell is close
enough it falls through to a finer precision, or at 3 m stops with an error. A
flaw in the cover could cost length or a refusal, never a silent miss.

## Evidence

Tests compare against the judge's own oracle on nine distributions, including
places within a metre, seven distinct coordinates, exact lattice ties, poles,
seams and antipodes, with radii exactly on and one ulp below a real distance.
Larger cases use a native exhaustive scan that is itself checked against that
oracle. The scalar build must write an identical file. Deliberately broken
builds (`x*x`, zero slack, off-by-one cut, ignored ties) fail the suite.

At 1M rows, 1,000 queries over four distributions matched exhaustive scan, and
the public judge passed.

## Costs

Apple M4, 1M synthetic rows, warm cache, **on a busy host (load average 7 to
11)**. These are diagnostics. No external baseline was run, so there is no
speedup claim.

| | city, 4 tokens | zipf, 47k tokens | uniform |
|---|---:|---:|---:|
| Build, end to end | 180 ms | 259 ms | 184 ms |
| Build peak memory | 77 MB | 83 MB | 78 MB |
| Index bytes per row | 21.2 | 30.3 | 22.7 |
| Process start, open, one query, p50 | 4.9 ms | 4.8 ms | 4.9 ms |
| Round trip k=10, p50 / p99 | 5.7 / 22.9 us | 5.7 / 9.7 us | 5.8 / 9.9 us |

Of the city index, 13.9 B/row is exact coordinates and IDs. These fixtures have
full-entropy doubles; coordinates with few decimals pack smaller.

What each change did to in-process p50 on the city data. Each query's time is its
best of 8 or 16 runs, percentiles are across queries, and answers were identical:

| | k=1 | k=10 | k=100 |
|---|---:|---:|---:|
| Heap of nodes, heap of rows | 541 ns | 1458 ns | 8042 ns |
| + cut inside the leaf, integer sort | 459 ns | 1000 ns | 6208 ns |
| + depth-first frames, no node heap | 291 ns | 583 ns | 6167 ns |
| Final design without SIMD intrinsics | 334 ns | 709 ns | 6167 ns |

**SIMD was not the main win.** In the first version the scalar build was within
about 10% of NEON, because time went to selection branches. Token slots took the
19% token from 1416 to 1000 ns and saved 8.7 B/row over giving it a tree.
Fan-out 8 and 16 were indistinguishable.

Mean address length over 20,000 random places:

| | 3 m | 100 m | 10 km |
|---|---:|---:|---:|
| Whole sphere | 6.97 | 5.62 | 3.58 |
| 0 to 55 N | 6.93 | 5.08 | 3.00 |
| 10 to 50 S | 7.00 | 6.00 | 4.00 |

The judge's 3 m mean looks better (6.55) because its fixture includes poles,
which are the exact centre of a 10 km cell and so get its short code.

## Where it loses

* **A common token that is absent nearby.** Depth-first order can enter a far
  subtree before a nearer one. With each hemisphere owning one token, it scanned
  up to 34% more leaves than best-first search and p95 rose from 2.3 to 4.3 us
  for one of the two tokens.
* **Many identical places.** Bounds cannot separate them, so every copy is
  visited to find the lowest IDs. Correct, but linear in the number of copies.
* **Unlimited queries** are linear in the answer: about 40 ms for 1M IDs before
  writing, with 37% of rows needing the exact metric, plus 32 MB or more memory.
* **Large tail vocabularies** cost about 10 B more per row outside the slots.
* **The southern hemisphere** pays an extra character at 100 m and 10 km. That is
  a deliberate prior, not a law.
* **Codes are for machines.** 94 symbols means case, quotes and backslashes, and
  there is no check symbol. A typo decodes to somewhere else.
* **Exactness is relative to the host libm.** Near-ties could order differently
  from a judge running on another platform.
* The file is immutable, little endian, and tied to the compiled layout. Opening
  checks the header and size; only `verify` checks the body. Duplicate IDs in
  the input are not detected. IDs must fit in 64 bits.
* Tested only on arm64 macOS. The scalar path is tested there; x86 and Linux
  builds have not been tried. Cold storage and larger-than-cache data were not
  measured.
