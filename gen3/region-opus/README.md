# region-opus

One compiled atlas for points, lines, polygons, boxes and trajectories. Every
object is cut into the cells of a hierarchical address. Each cell stores what is
already known about its piece, so a query refines only local edges, exactly.

**Result.** All five kinds work end to end and match three independent checks.
Mean query time is 2.5× to 28× better than a simple packed R-tree. Copying
generation 2's idea literally (one record per query location) made windows
*slower*. What carried over was compiling facts per cell, not neighbor lists.

## Reproduce

```sh
cd gen3/region-opus
./prepare                      # clang++, C++20. ./run also does this if needed
python3 -B test.py 360 1 7     # rounds, seed, workers. ~20 s, ASan + UBSan
sh mutants.sh                  # break nine rules, each must be caught. ~10 s
sh bench.sh                    # tables below. ~10 s plus fixture generation
sh experiments/halo/run.sh     # the controlled comparison. ~10 s
cd ../.. && python3 -B arena/gen3/judge.py region-opus --n 20000 --seed 3
```

`./run scan INPUT` answers the same queries exhaustively, from the ASCII input.

## Design

**Address.** No object has both a z and a t extent, so two 3D charts replace one
4D space: static things in (x, y, z), trajectories in (x, y, t). This mirrors the
cube faces of generation 2. A cell is a chart plus a series of halvings, each on the
axis that best separates the local content. Cell walls sit at half-integers, so each
integer point has one cell and no vertex ever lies on a wall.

**Pieces.** Each leaf keeps only what crosses it:

| Kind | Stored in a cell | Work left for the query |
|---|---|---|
| P, V | Box clipped to the cell | None, the box test is exact |
| G, cell filled | A box. Kept at the highest filled cell | None |
| G, boundary | Local edges, and whether one corner is inside | Edge tests, then local parity |
| L, T | Up to 8 consecutive segments, clipped bounds | Edge tests |

**One block format.** A 128-byte block holds eight 16-bit boxes relative to the node,
plus eight owners. An owner is a geometry piece *or a child node*. One SIMD pass
gives three answers per lane: miss, certain hit (the window contains the piece's
bounds), or ask. A child that is certainly covered emits its whole subtree without
tests. Frames wider than 16 bits round down, and there box hits are rechecked.

**Output.** Objects are numbered by ascending ID. Hits go into a three-level bitmap,
which removes duplicates and reads out in order without sorting.

**Memory credit.** Cutting replicates large shapes. Each subtree gets an allowance
of references, split in proportion to its content. The total stays within 4× the
initial pieces (`credit`), plus a small constant, so hostile data stops splitting.

### Why it is exact

* A segment and a closed box are disjoint exactly when one of six axes separates
  them: three box normals and three coordinate-plane projections of the segment.
  Zero counts as contact. Products fit in 64-bit integers.
* If no edge meets the window, it is wholly inside or outside. One shared integer
  point decides. Walk from the cell's corner to that point and count local edges
  crossed. Probes are nudged up by a symbolic epsilon to settle ties.
* Rasterization never decides a boundary. Doubles are used at build time only, for
  bounds that are rounded outward.

This is a hand argument supported by tests, not a formal proof.

## Controlled comparison: does generation 2's record transfer?

A generation 2 record holds every possible answer for any query in its cell. The
window version: extend each cell by a *halo*, so any short enough window starting
there needs one record. `experiments/halo` is an earlier version of this engine
where only the halo varies. 100k objects, mean ns per query:

| Halo (× cell side) | 0 | ¼ | ½ | 1 |
|---|---:|---:|---:|---:|
| city windows | **525** | 861 | 1151 | 1742 |
| city, zero-size windows | **260** | 299 | 400 | 417 |
| mixed windows | **1326** | 1576 | 1473 | 2369 |
| mixed, zero-size windows | **473** | 475 | 543 | 1061 |
| mixed bytes per object | **209** | 290 | 380 | 603 |

Nearest-ten must search outward, so a precomputed superset removes that search. A
window already names its extent. A partition scans the cells it touches, while a
halo scans the worst window that could start there. Caveat: halo mode also cannot
skip empty levels, which costs some extra nodes.

What extends generation 2 instead: record per cell, charts, a build budget, and
moving proofs to build time. The facts are now "filled", "corner is inside" and "these
edges only" in place of "ten others are always closer".

Storing children in the same blocks as geometry, rather than in a binary tree, took
city from 557 to 398 ns mean at equal settings.

## Measurements

Apple M4, busy shared host, single runs of `bench.sh` (raw output in `results.txt`).
4,000 windows, best of three passes, warm cache, no I/O. The R-tree is my own simple
control: fanout 8, whole-object boxes, whole boundaries. It is not a tuned library.

| Data | Hits | Atlas p50 / p99 / mean ns | R-tree p50 / p99 / mean ns | Mean ratio |
|---|---:|---:|---:|---:|
| mixed, 100k, sizes 10–100,000 | 16.8 | 500 / 6,375 / 844 | 2,625 / 12,625 / 3,189 | 3.8× |
| city, 100k small objects | 1.9 | 250 / 1,375 / 342 | 1,416 / 3,458 / 1,332 | 3.9× |
| coast, 100k, 2% with 2,000 vertices | 8.8 | 708 / 1,833 / 743 | 19,709 / 57,542 / 21,178 | 28× |
| tangle, 20k huge overlapping | 327 | 16,125 / 22,750 / 15,831 | 39,708 / 53,209 / 38,813 | 2.5× |

Costs, file including exact geometry:

| Data | Build in process | Bytes per object | Build peak RSS | Whole process, 4,000 queries | Linear scan |
|---|---:|---:|---:|---:|---:|
| mixed | 0.11 s | 176 | 107 MB | 0.01 s | 0.76 s |
| city | 0.07 s | 129 | 79 MB | 0.01 s | 0.68 s |
| coast (4M vertices) | 0.75 s | 630 | 395 MB | 0.02 s | 0.96 s |
| tangle | 0.06 s | 271 | not measured | not measured | not measured |

The R-tree packs in under 0.02 s and adds 41 bytes per object, so it is much cheaper to
build. Scan time includes parsing. One million city objects built in 0.82 s at 132 bytes
each (credit 8, one run).

Credit on tangle, mean µs at bytes per object: 1 → 34.9 at 123, 2 → 22.5 at 170,
4 → 16.0 at 271, 8 → 15.5 at 444, 32 → 11.5 at 1,425. Four is the knee.

## Tests

* `test.py` has its own oracle: Fraction clipping and winding numbers. It covers small
  grids full of contacts, combs, spikes, both windings, lone vertices, domain corners,
  out-of-range windows, and deep splits forced on few objects. It also checks bad
  input, truncated files and answers arriving before EOF.
* It found two bugs in development: level skipping lost part of a halo, and a
  coarse frame admitted a window that ended just short of a child.
* `mutants.sh` breaks nine rules, including open contacts, tie rules and rounding.
* The public judge passes from 5 to 20,000 objects. On all 100k fixtures the atlas
  equals the R-tree and the scan, though those two share its segment predicates.

## Sharing with the point track

Not implemented, but concrete:

1. Both use (chart, halvings) as the address, budgeted splits, and one contiguous
   record per cell. Cube faces would be six more charts.
2. A point is a box with lo = hi. In frames with shift 0 its 16-bit lanes are exact
   coordinates, so nearest-k can scan these blocks and use child boxes as lower bounds.
   That can replace generation 2's separate fallback tree.
3. Nearest-ten records stay a separate section, since they list points outside the cell.
   They can share the rank table, so a region filter and a neighbor list name the same
   object by the same number.

## Later specs

* **Sphere.** Use gnomonic cube faces: great-circle arcs become straight lines, so cutting
  and parity carry over. Orientation needs determinants of 3D vectors, not these 2D
  products. Parallels are curves there, so latitude windows need a new exact predicate.
  Arcs must be cut at face seams.
* **Holes.** Parity already handles them. Feed every ring's edges into one polygon
  piece. Only the input format and parser change. Touching a hole's edge stays a hit.
* **Moving objects.** A translating box or polygon has extent in x, y and t, and fits the
  second chart as swept pieces. Rotation makes edges curved in time and needs new
  predicates. Objects with height *and* motion need a 4D chart. For live updates, keep a
  small recent atlas beside the frozen one and merge bitmaps.

## Limits

* Static. Any change means a rebuild, all in memory.
* Build peak memory was 5 to 7 times the input text on these fixtures.
* Dense overlap still costs real work. Tangle averages 409 exact checks per query.
* At most 2^29 objects and 2^28 vertices per pool. Little-endian files.
* The header and section sizes are validated, not every offset. Do not open
  untrusted index files. Writes are atomic by rename, without fsync.
* A malformed query stops the process with an error and exit status 1.
* Binaries use `-mcpu=native`. SIMD uses Clang vector extensions. Only arm64 was tested.
