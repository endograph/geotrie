# opus, generation 4

One immutable index for nearest ten, inclusive radius and exact-token queries.
Almost every unfiltered query reads one precomputed record whose cache lines
arrive together. Filtered queries search a structure that holds only matching
points.

**Result: the 10× goal is not met at both p50 and p99 on any shape.** At 1M
points, nearest ten is 9.0–9.5× at p50 and 9.0–9.6× at p99 on the sphere, 10.5×
and 8.9× on urban, and 6.2–6.5× and 4.2–4.4× on roads. Answers are exact in every
test. Size is 101–117 bytes/point and a build takes 9–21 s per million.

## Reproduce

Apple arm64 only. Everything below uses one CPU.

```sh
sh gen4/opus/public.sh 1000000 42 sphere       # the shared runner, saved to results/
python3 gen4/opus/score.py gen4/opus/results/public-*.csv
sh gen4/opus/test.sh fast 0                    # about 35 s; then: hash 0 (4 s), san 0 (8 s)
sh gen4/opus/compare.sh 1000000 5 urban 14     # variants and older entries, rotating; 1–2 min
cd gen4/opus
sh dev.sh stride.cpp stride && tmp/stride 300             # memory latency by line spacing
sh dev.sh stat.cpp stat entry.cpp && tmp/stat 1000000 42 sphere   # structure counts
```

## Design

Each token names a set of points, and the empty token names all of them.

| postings in the set | storage |
|---|---|
| 1 | a reference inside the hash slot |
| 2–12 | a list of references to the caller's rows |
| 13 up to n/8 | its own packed 16-way box tree; up to 64 points need no nodes |
| n/8 or more | a bitmap over the tree of everything |

The set of everything also gets an **atlas**, and so do heavy terms while the
target of 126 bytes/point allows (at least 256 points). An atlas divides the cube
faces into cells. Each cell has one record with every point that can be among the
ten nearest of any origin in the cell, up to 60 points.

- **Lookup.** A small directory maps the origin to a record, usually through one
  table. Radius queries use the same record and count the hits inside.
- **Record.** 3–5 lines of 128 bytes. Each line holds 12 points with 24-bit
  coordinates and full IDs, so an answer needs no other memory. Two records are
  interleaved, so the lines of one are 256 bytes apart.
- **Rank.** SIMD distances, a sorting network over columns, then merges.
- **Fallback.** Cells too costly to finish, such as the empty sides of a road,
  stay open. Their queries search the box tree.

### Why it is exact

- A point leaves a cell's list only when ten others are nearer at all four corner
  directions. Nearer at the corners means nearer everywhere in the cone.
- Single-precision keys carry an error bound. The fast answer is returned only if
  neighbors in rank, and the radius, are further apart than that bound. Otherwise
  the caller's doubles decide by exact `(dist2, id)`.
- The box tree keeps an error bound per point and resolves overlaps the same way.
- A token is compared by value after its hash matches.

## Tests

`test.sh` compares against an exhaustive scan: seams, poles, duplicates, massive
ties, arbitrary IDs, zero to infinite radii, and absent, rare, common and local
terms, at 0 to 20,000 points. It passes on the final code ([log](results/test.txt)):

| part | seeds | queries | purpose |
|---|---|---:|---|
| fast | 0, 1 | 838,768 | optimized build |
| hash | 0–2 | 1,029,910 | most tokens share a hash |
| san | 0–2 | 915,544 | ASan and UBSan, up to 300 points |

It also measures how much of the allowed numeric error is used: at most 20% in
records and 88% in tree leaves. Shard 0 once logged a 30 s build while other work
had pushed the host's load above 35. A rerun took 2.65 s.

## Measurements

M4, shared host, load average 3–5 during the public runs
([recorded per run](results/load.txt)). The runner times each call, and its clock
ticks every 42 ns: 167 is four ticks and 125 is three. Ratios divide the best of
the runner's nanoflann leaf sizes, chosen per metric, by this entry. For terms the
reference is one nanoflann tree per term, which is predicate-aware.

**1M points, seed 42.** Each cell is ns here, then the ratio. Seed 7 gives the
same picture ([all CSVs](results)).

| query | sphere p50 | sphere p99 | urban p50 | urban p99 | roads p50 | roads p99 |
|---|---:|---:|---:|---:|---:|---:|
| nearest | 167, 9.5× | 292, 9.6× | 167, 10.5× | 333, 8.9× | 167, 6.2× | 375, 4.2× |
| radius | 167, 4.5× | 292, 8.1× | 167, 9.2× | 333, 8.6× | 167, 5.7× | 333, 4.8× |
| common term | 167, 3.7× | 292, 7.1× | 208, 6.2× | 333, 7.5× | 167, 5.2× | 334, 4.6× |
| local term | 292, 2.9× | 791, 2.4× | 583, 2.8× | 1208, 2.6× | 541, 2.1× | 1292, 1.4× |
| rare term | 208, 3.0× | 625, 2.0× | 292, 2.6× | 1125, 1.1× | 250, 2.5× | 750, 1.8× |
| off road | | | | | 167, 7.0× | 1541, 1.1× |

Absent terms take less than one tick at p50 in both engines.

| 1M, seed 42 | sphere | urban | roads |
|---|---:|---:|---:|
| build, s | 9.2 | 14.2 | 20.5 |
| bytes/point | 111.4 | 116.5 | 101.0 |

Seed 7 builds took 9.2, 17.4 and 21.4 s. In a separate 1M sphere build, the process
peaked at [453 MB](results/peak.txt), of which 82 MB were the caller's inputs and
99 MB the finished index.

**100K points.** Nearest is 8.5×/6.0× (p50/p99) on the sphere, 10.0×/5.5× on urban
and 6.0×/1.3× on roads, at 122–126 bytes/point. Here nanoflann is itself mostly in
cache.

### Design choices, compared

Nearest ten at 1M, mean ns per call. All engines rotate in one process with the
same fresh origins, so host noise hits them alike
([full output](results/compare.txt)). Gen2 and gen3 run without their warming
sweeps, because this mission forbids warming.

| engine | sphere | urban | roads |
|---|---:|---:|---:|
| **15 rows of 4 points, lines 256 bytes apart (used)** | 178 | 177 | 171 |
| same, lines adjacent | 186 | 198 | 183 |
| 12 rows | 184 | 180 | 172 |
| 18 rows | 170 | 188 | 165 |
| gen3 shared rows | 253 | 286 | 184 |
| gen2 atlas | 188 | 194 | 168 |
| nanoflann, leaf 16 | 1665 | 2040 | 1012 |

- **Line spacing** is the clearest gain: 8–22 ns for no bytes. Separately,
  [raw latency](results/stride.txt) for four lines is 142 ns when adjacent and
  117 ns when 256 bytes apart.
- **Record size** is nearly a tie. 18 rows save 5–8 bytes/point and win on two
  shapes, but lose on urban. 12 rows cost 9–17 more bytes/point.
- **Shared rows beyond the cache do not pay.** Gen3's rows take several dependent
  reads once they leave L2. I also tried four cells sharing one block of rows. The
  rows packed poorly and the mean did not improve. That code did not survive later
  changes and is removed, so this one result cannot be rerun.
- **The gain over gen2's atlas is small**: 5% on the sphere, 9% on urban, none on
  roads. What is new is radius and term search in one index.

## Scaling to 10M

Not measured; the mission caps local runs at 1M. What should carry over:

- **Memory and build** are close to linear. On the sphere, without terms, 300K and
  1M points need 72.2 and 72.0 bytes/point, and 7.1 and 6.8 s per million
  ([counts](results/scale.txt)). Expect about 1.0–1.2 GB and 1.5–3.5 minutes.
- **Lookups** stay short. The directory is 0.3–0.5 bytes/point, so 3–5 MB at 10M,
  and 98.7% of sphere queries follow one table.
- **Records** come from DRAM at 1M already, so the number of misses should not
  change. Page-table misses will add some time. nanoflann gets deeper and misses
  more, so the ratio should improve, but that is a prediction.
- **Terms** depend on the size of their set, not on n. With the same 4,096 rare
  terms, each set is ten times larger and its tree one level deeper.

The format allows about 357M points.

## Limitations

- **Sphere p50 sits one clock tick from 10×.** A median of 125 ns would pass.
  Waiting for memory is most of the remaining time.
- **Roads miss by far.** nanoflann needs only about 1.1 µs there, so 10× would
  mean about 105 ns, roughly the cost of one DRAM access.
- **Tails outside finished cells are weak.** Off-road p99 is 1.1–1.2× at 1M.
  At 100K, 3–4% of road queries fall in open cells, so nearest p99 is only 1.3×
  and radius p99 1.0×. Raising the target to 180 bytes/point barely helped.
- **Rare and local terms gain little**, 1.1–3.0×. Each such query visits cold
  memory in a small tree, as nanoflann does.
- **Size depends on the shape.** The builder fills its byte target when cells are
  costly. At 126 of the allowed 128, 100K roads leave no slack.
- **Massive exact ties cost O(n)** for that query.
- **Static and arm64 only** (NEON, 128-byte lines). The caller's points and tokens
  must outlive the index, as the API states.
- The cell geometry and sorting networks come from `gen3/point-opus`.

## Files

`engine.h` holds terms and dispatch, `atlas.h` and `build.h` the atlas, `tree.h`
the box tree, and `cells.inc` and `networks.h` the geometry and sorting networks.
`common.h` has shared types. `bench.cpp`, `micro.cpp`, `variant.cpp`, `ab.sh` and
`peak.cpp` are measurement tools.
