# atlas-opus

An exact order-10 answer atlas. Do the neighbor search at build time, for every
place a query could land. A query finds its cell, scans one contiguous record
of at most 64 candidates, and proves the order. There is no tree search or pruning
in the common path (99.5% or more of queries in every public workload).

**Result.** 10× at the median holds on all three 100k workloads (12–21×). The
p50 **and** p99 goal is met on sphere 100k only. **1M misses 10×.** See Evidence.

## Reproduce

From the repo root, on Apple arm64:

```sh
sh arena/gen2/run.sh atlas-opus 100000 42     # public driver
sh gen2/atlas-opus/test.sh                    # adversarial exactness, ~30 s
cd gen2/atlas-opus
sh stat.sh "100000 1 9;1000000 0 9" ""        # structure counts, noise-free
sh variants.sh "100000 12 9" 4 "" "-DATLAS_ROWS=12"   # solo A/B
DIRB=../curve-astra sh ab.sh "" "" "100000 21 40"     # interleaved vs a rival
python3 networks.py > networks.h              # re-verify the sorting networks
```

## How it works

1. **Cells.** A direction belongs to the cube face of its largest component. The
   two other components, scaled to 32-bit integers and bit-interleaved, form a
   key. Cells are key prefixes. No division is needed to locate a query.
2. **Candidates.** A cell lies inside the cone of four corner directions. For
   unit p and p', q·p' > q·p is linear in q, so p' beats p everywhere in the cone if
   it does at the four corners. Drop a point once ten others beat it. What
   remains is a superset of every answer in the cell, including ties.
3. **Tightening.** Ten common dominators for a whole cell is stricter than needed.
   Apply the test to 16 subcells and store the union, which is 15% shorter.
4. **Refinement.** Halve cells until the list fits 64. First finish all cells that
   contain points. Then spend leftover budget on empty space, by estimated query
   mass per unit of work. A level-compressed trie maps keys to records (2–3 loads).
5. **Distance.** Records hold 24-bit stereographic coordinates. The squared chord is
   exactly 4|P-Q|² / ((1+|P|²)(1+|Q|²)). The Q factor is common, so four lanes
   take 14 instructions without a third coordinate or square root.
6. **Selection.** A column sorting network and three merges give the 12 smallest of
   64 keys without branches. Low key bits carry the slot number.
7. **Certificate.** If all gaps through rank 11 exceed the error bound, the order is
   proven. Otherwise recompute just the overlapping groups with `dist2` on the
   caller's doubles, found by an ID hash. Exact duplicates are ordered by ID.

Lists single precision cannot rank (dense groups seen from far away) store doubles.
Cells out of budget use a small median tree with the same exact ranking.

### Why it is exact

* **Containment.** Cell edges are curves in the gnomonic plane. They leave their
  chords by at most 3r/m⁵ · side²/8, so each chord is pushed out that far, or a
  clipped bounding box is used when that is looser than 12% of the side.
* **Dominance.** Corner distances must differ by a 1e-14 relative margin plus 1e-14
  of the squared cell diagonal. This covers `dist2` rounding and inputs whose
  norm is off by about 1e-15.
* **Order.** In record widths, quantization (2^-25 per axis), query rounding
  (2^-22 at the permitted offset of 4) and double noise keep each root key within
  δ = 2^-21.2. Keys d < e are ordered if e - d > 4δ√e, plus 1.5·2^-17 e for roundings and
  slot bits. The worst error seen in tests was 17% of this allowance.

This is an engineering proof backed by tests, not a formally verified one.

## Evidence

Public driver, Apple M4, other work on the host, two seeds. Ratios are against the
best nanoflann leaf size *per metric*. Raw rows are in `public-N-SEED.csv`.
The clock ticks every 42 ns, so a reported 42 means one tick, and large p50
ratios at 100k are coarse. The last column uses the driver's second pass, timed as a whole.

| Workload | p50 ns | p99 ns | p50 ratio | p99 ratio | Mean ratio |
|---|---|---|---|---|---|
| sphere 100k | 42 / 42 | 125 / 84 | 16.9 / 16.9 | **10.0 / 14.9** | 11.4 / 12.6 |
| urban 100k | 42 / 42 | 208 / 209 | 20.8 / 20.8 | 7.2 / 7.0 | 13.4 / 12.5 |
| roads 100k | 42 / 42 | 84 / 84 | 11.9 / 11.9 | 9.9 / 9.9 | 9.2 / 9.3 |
| sphere 1M | 167 / 166 | 334 / 292 | 9.5 / 9.3 | 8.7 / 9.7 | 13.8 / 13.4 |
| urban 1M | 167 / 208 | 334 / 875 | 9.7 / 7.6 | 8.5 / 3.2 | 15.2 / 6.9 |
| roads 1M | 167 / 125 | 375 / 417 | 6.5 / 9.7 | 4.6 / 5.4 | 8.3 / 5.8 |

The second 1M seed ran under visibly more host load.

**Why 1M stalls.** Records exceed the 16 MB L2. One random DRAM access took
89–96 ns here, on top of about 60 ns of hot-cache work. The median is one such miss.

**Costs** (stat.sh, seed 9; three builds at once)

| | sphere | urban | roads |
|---|---:|---:|---:|
| Extra B/point, 100k | 58.7 | 95.6 | 91.5 |
| Extra B/point, 1M | 59.4 | 74.7 | 80.9 |
| Plus retained input, 1M | 91.4 | 106.7 | 112.9 |
| Solo build s, 100k / 1M | 1.0 / 9.8 | 2.2 / 14.8 | 1.8 / 12.0 |
| Tree fallback, 100k / 1M | 0 / 0 % | 0.35 / 0.04 % | 0 / 0 % |

Uniform 1M construction peaked at 350 MB resident, including the 32 MB input.

**Exactness.** test.sh compared 483,408 queries with exhaustive (dist2, id) ranking:
clusters from 1e-2 down to 1e-15 rad, face edges, poles, date line, lattices, circles,
duplicates, antipodes, and origins exactly on cell corners and edge midpoints. Two of
six shards ran under ASan and UBSan. Removing the certificate, or shrinking cells by
3%, makes the suite fail at once. The networks pass all 0-1 inputs.

## Against earlier designs

**Generation 1.** Hardware Neon, Hardware Astra and Wildcard Astra all search float
boxes, widen the cutoff by a *global* constant (2e-6 chord, 12.7 m, in the first two)
and recompute survivors in double. That is sound, but at urban spacing of a few meters
the constant admits whole neighborhoods. Here error scales with the record, so
about 0.15% of queries recompute anything. The larger cost is structural. Each box
level is a dependent load and an unpredictable branch. Their strong ideas, hot and
cold separation and 128-byte thinking, are kept.

**Controlled comparison.** Generation 1 entries are CLI programs with different work, so
I compared with tree-astra, a generation 2 four-way box tree of the same family, and
curve-astra, which certifies a fixed neighbor packet by the triangle inequality. Same
process, points and origins, in rotating blocks of 500. Engines evict each other's
caches, so this is harsher than the driver. Mean ns at 100k:

| | atlas | tree-astra | atlas | curve-astra |
|---|---:|---:|---:|---:|
| sphere | 171 | 797 | 175 | 411 |
| urban | 201 | 848 | 232 | 598 |
| roads | 132 | 556 | 108 | 273 |

A ball around a leaf center must fail near its rim and then search again (curve-astra
p99 1625–2709 ns, atlas 292–542). A per-cell superset cannot fail.

**What did not work**

* A certificate bound linear in d, to avoid squaring: refinements on roads rose from
  0.38% to 3.65%, and p99 to 1 µs. Replaced by the squared form.
* 48 slots instead of 64: 5–8 ns better mean at 100k, 16–43% more memory, worse
  sphere and urban p99. Available as `-DATLAS_ROWS=12`.
* `build` ends by reading the index once, so timings start from a warm cache where it
  fits. At 1M one comparison gained 9–20% mean and a later one showed none. It was not
  ablated at 100k. Disable with `-DATLAS_NO_WARM`.

## Limits and tradeoffs

* Static. Any insert can change several cells' lists. Rebuild, or search a small
  side buffer and merge.
* Build costs about 60–170 times nanoflann's. Work and bytes are budgeted, so hostile
  data degrades to the tree path instead of an unbounded build.
* Worst queries: empty space beyond the budget (0.5–2 µs, slower at 1M), many sites
  nearly equidistant from the origin, and groups too dense for doubles. All exact.
  Identical sites cost at most ten candidates per site.
* Fixed k = 10. Smaller k works on the same records. Larger k needs a rebuild.
* **Filters.** A record proves nothing about filtered answers. Common tokens can have
  their own atlas (memory scales with postings). For a selective filter, mask slots
  and accept only if ten eligible candidates lie nearer than the nearest excluded
  point, which needs one more stored bound, else search a filtered tree.
* arm64 NEON with PMULL, little-endian, 30-bit record offsets (8 GB).
