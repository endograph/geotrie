# Opus · phase-aware adaptive quad order

Each model is a tree of 32-bit nodes. A branch orders its four quadrants in one
of 16 ways. A leaf continues as a Hilbert curve in one of 8 orientations. The
compiler picks these orders by dynamic programming over the actual 64-record
pages, so it optimises page boxes and runs directly.

## Why this search space

Prefix rectangles must have area exactly 2^(64-depth) in a 2^32 square. Both
sides are therefore powers of two and every split is a midpoint halving. A
legal order is exactly one axis and one direction per prefix. This entry uses
all orders that cut a square along one axis and then both halves along the
other: 2 axes x 2 half orders x 2 x 2 inner orders = 16. It excludes cutting
twice along one axis. In return even depths are always squares and odd depths
2:1, so `p95_span16` is always 1. Inversion and exact areas hold by construction.

## Compiler

1. Split squares until they hold at most 32 points.
2. A square's points fill a contiguous rank range, so its start rank mod 64 (its
   page phase) fixes where page boundaries fall. Solve every square for each
   phase its ancestors could give it.
3. Per phase, keep the cheapest arrangement for each pair of start and end
   corners (at most 16, and 32 per half). Join neighbours whose ends touch, plus
   the two best of each side regardless. Unfinished pages are priced out to the
   corner where the curve leaves.
4. A page costs 1 per disk that touches it, plus 2 if that disk starts a run.
5. Trace back the choices, then orient squares with fewer than two points to
   minimise jumps.

This is a beam search, not a proof of optimality. Prices use 75% counted disks
(up to 4,096 training disks plus two synthetic disks each, at data points, one
with the same radius and one doubled) and 25% a closed-form estimate for
locally uniform demand. Without training, disks a few pages wide are assumed.

## Shared runner

Seed 42, 50,000 points ([CSV](results-50000-42.csv)). Development used seed 7.

| Shape | Queries | p95 pages, ours / Hilbert / Morton | p95 runs | p95 search us, ours / Hilbert |
|---|---|---|---|---|
| uniform | matched | 6 / 6 / 9 | 3 / 3 / 4 | 0.96 / 0.92 |
| uniform | shifted | 14 / 14 / 18 | 4 / 4 / 6 | 2.21 / 2.04 |
| cities | matched | **32** / 34 / 35 | **4** / 5 / 7 | 4.21 / 4.13 |
| cities | shifted | 38 / 38 / 40 | **4** / 5 / 6 | 4.71 / 4.63 |
| roads | matched | 5 / 5 / 7 | 2 / 2 / 4 | 0.71 / 0.71 |
| roads | shifted | **12** / 13 / 15 | 4 / 4 / 6 | 1.67 / 1.63 |
| coast | matched | 21 / 21 / 25 | **4** / 5 / 7 | 3.00 / 2.83 |
| coast | shifted | **37** / 38 / 41 | **5** / 6 / 8 | 4.96 / 4.79 |

No group is worse than Hilbert in pages or runs. **Search time is not better**: it
ranges from equal to 8% slower. One untested explanation is that the compiler
does not model the boxes above the pages. This is one run on a shared host.

Integer p95s hide most of the change. Mean change against Hilbert, seed 7, with
8,192 held-out disks per group:

| Shape | Matched pages | Matched runs | Shifted pages | Shifted runs |
|---|---|---|---|---|
| uniform | -3.0% | +0.2% | -2.0% | +1.1% |
| cities | -4.8% | -15.2% | -3.0% | -14.5% |
| roads | -16.0% | -8.5% | -13.6% | -11.4% |
| coast | -10.9% | -23.7% | -7.9% | -24.9% |

## Ablation: squares that end diagonally

Hilbert squares always end at a corner adjacent to their start. Allowing ends at
the opposite corner costs 11-41% more compile time. Mean change against
Hilbert, matched disks, same setup as above:

| Shape | Pages without / with | Runs without / with |
|---|---|---|
| uniform | -0.9% / **-3.0%** | -0.1% / +0.2% |
| cities | -2.7% / **-4.8%** | -7.7% / **-15.2%** |
| roads | -14.2% / **-16.0%** | -7.4% / **-8.5%** |
| coast | -8.2% / **-10.9%** | -19.8% / **-23.7%** |

Other findings:

- Removing the closed-form estimate (`prior=0`) weakens uniform to -1.3% pages,
  improves cities to -5.8%, and worsens roads and coast by about 1 point.
- Giving heavy disks more weight, meant to target p95, made results worse on
  every shape and was removed.

## Costs

Apple M4, one core, 50,000 points.

| | |
|---|---|
| Model | 52-60 KB, including a 32 KB directory for the top six levels |
| Encode | 6-9 ns (reference Hilbert 30 ns, Morton 1.3 ns) |
| Decode | 14-17 ns |
| Compile | 1.4-4.2 s, and 3.8-5.9 s at 100,000 points |

Encoding walks the tree, then resolves four levels per table lookup. The
reference Hilbert is a simple loop, so a table-driven Hilbert would close much of
that gap. Nodes are capped at 200,000 (800 KB); past that, leaves grow. Compiler
scratch also grows with squares x phases and is freed on return. Sizes above
100,000 points were not run.

## Limitations

- **The gain is partly specific to the compiled records.** With all 50,000 points
  replaced by fresh draws from the same distribution, matched pages change by
  +6.6% (uniform), -0.2% (cities), -7.1% (roads) and -5.3% (coast) against Hilbert.
  Keys stay valid and searches exact. Prefer plain Hilbert for uniform data that
  changes, and recompile after heavy churn.
- The gain on pages shrinks as disks cover more of them: coast falls from -10.9%
  at 50,000 points to -4.9% at 100,000.
- The page size is fixed at 64 inside the compiler.
- Keys from different models are not comparable. Store a model ID with the keys.
- Costs use 32-bit floats without fused operations. Recompilation is bit-identical
  on one platform. Across platforms it is expected but untested, so ship the
  model rather than recompiling it.

## Serialization and versioning

Not implemented. Proposed: magic, format version, table version, node count, the
little-endian node array, and a checksum. The directory is derived on load. The
checksum doubles as the model ID. A loader must reject child indices that are out
of range or not greater than their parent's, and branches below level 32. The 16
orders and 8 Hilbert states are part of the format, so changing either needs a
new table version.

## Extending to Earth

Compile one model per cube face. Three face bits plus 64 do not fit in 64, so
either carry the face separately or stop at 30 levels per axis (63 bits, cells of
about 1 cm). Radius queries near an edge need disks projected onto each adjacent
face. Equal area holds on the face plane, not the sphere, unless the projection is
equal-area. Curves do not connect across faces. Choosing the face order and the
corner orders together would be a natural extension of the same search.

## Reproduce

```sh
sh curves/opus/test.sh                         # about 30 s, includes sanitizers
sh arena/curves/run.sh opus 50000 42           # about 30 s
sh curves/opus/lab.sh                          # build the tools below
curves/opus/build/lab 50000 7 3 diag=0         # N SEED SHAPE option=value...
curves/opus/build/lab 50000 7 0 heldout=1      # fresh points
curves/opus/build/codec
```

Shapes: 0 uniform, 1 cities, 2 roads, 3 coast. The tests check inversion, a
complete tiling through depth 11, both halves at every depth along probed paths,
cells just outside each prefix, unused bits, domain corners, duplicates, empty
input, extreme radii, input order independence, the node budget, and that the
compiler's predicted cost equals an independent recount.
