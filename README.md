# GeoTrie

"Give me everything in roughly this area." One header, no dependencies, arm64 only.
A fresh take on the [2014 GeoTrie](https://github.com/endograph/geotrie/tree/legacy): sorted interleaved
keys, where everything sharing a prefix sits together.

[Landing page and video](https://endograph.github.io/geotrie/) · [Page source](docs/index.html)

For the ten nearest places, in order, see GeoCell on the [geocell branch](https://github.com/endograph/geotrie/tree/geocell).
The 2014 version is on the [legacy branch](https://github.com/endograph/geotrie/tree/legacy).

## Did the hypothesis hold?

**Yes, but not in the original's form, and the lead over a good R-tree is small.**

- **As first designed, no.** Reading whole prefix ranges returns 5–8 rows for each one wanted.
  Even on a modern sorted array with every row tested, it takes 3–4 times as long as this index.
- **With the trie's cells used as small blocks, yes.** On uneven data, which real places are, it was
  faster at the median than every rival for most circles around a place. Typical margin: 1.3–1.4× over a packed R-tree,
  1.4–2.2× over a tuned dense grid.
- **Speed alone is not a reason to switch from a packed R-tree.** What the R-tree lacks is cheap
  adds and removes (about 0.1 µs each at 1M places) and the 6-byte read-only form.
- **A simpler structure wins sometimes.** On evenly spread data a dense grid is up to 4× faster.

## Use

```cpp
#include "geotrie.h"
geotrie::GeoTrie t(lat, lon, n);                     // ids are 0..n-1, or pass your own
t.add(35.68, 139.76, 7);
t.remove(35.68, 139.76, 7);                          // needs the same position
geotrie::Ids out;
t.find(geotrie::circle(35.68, 139.76, 500), out);    // metres
t.find(geotrie::box(-20, 170, -10, -170), out);      // south, west, north, east, over the date line
t.widen(35.68, 139.76, 20, out);                     // double the circle until it holds 20 or so
```

Also `count`, `each` (ids with coordinates), `compact`, and `freeze` (read-only for adds, 6 bytes a place).
`widen` is the original's search: its two limits are the soft and hard ones, and metres replace resolutions.

## The contract

- **Nothing inside is missed, and nothing comes back twice.** Extra places may be returned.
- **A box** is literal: latitudes south to north, longitudes eastward from west to east, edges
  included. 180 and -180 are the same meridian. A pole is only in a box that includes its longitude.
- **A circle** is great-circle distance on a sphere of radius 6,371,008.8 m. It is answered with the
  box around it, so expect 1.25 places returned per place wanted. For ellipsoid metres, add 1%.
- **How much extra:** on the Tokyo sets, 0–2% beyond that box. Where places are sparse the margin is
  wider: 1.5 returned per wanted for circles under 500 m in the world set.
- **Bad input throws.** Searches may run in parallel, but not during a change.

`sh test.sh` checks this against full scans: cell corners and the floating-point values beside them,
poles, the date line, rims passing exactly through places, piles on one spot, and thousands of
adds and removes. It also runs with 16-row leaves and under sanitizers. Eleven deliberate bugs were all caught.

## How it works

1. Latitude and longitude become a 64-bit interleaved key, 32 bits each. That gives back seven-decimal coordinates exactly.
2. Sorted keys are cut into **leaves**: trie cells of up to 256 places, each shrunk to its places' longest shared prefix.
3. Inside a leaf, a place is its id plus the **next 8 bits** of each axis. One instruction tests 16 places.
4. A search walks the leaves in order. Inside the area: copy the ids. On the edge: test the 8-bit
   columns. Outside: step over, or compute where the curve re-enters the area and jump there.
5. Row order inside a leaf means nothing, so an add appends and a remove swaps in the last row. Full leaves split.

What the measurements decided ([lab.cpp](lab.cpp), `results/lab-*`):

| Question | Finding | Choice |
|---|---|---|
| Row test | 44 rows/ns on 8-bit columns, 16 on 16-bit, 8 on 32-bit, 3 on 64-bit keys | 8-bit columns |
| Finding a cell | Radix, learned and Eytzinger directories save tens of ns over binary search | Binary search over leaves |
| Area to prefixes, 500 m in Tokyo | 2 ranges read 5–7 rows per wanted, 6 read 2.0–2.3, 46 read 1.3–1.4 | No fixed cover: walk and jump |
| Leaf size | 256 was at or near the fastest from 100 m to 10 km. Bigger saves little and returns more extra | 256 |

The last two come from early prototypes too. Walking beat fixed covers and top-down splitting in most
cases, often narrowly. Those prototypes, and the leaf-size sweep, are not kept as raw results.

## Results

Apple M4, one thread, load average 3–12 on ten cores. Every engine's answers were checked for missing and repeated places.

**1,016,439 Tokyo streets**, circles around a random place, p50 / p99 over three seeds:

| | Bytes per place | 50 m | 500 m | 2 km | 10 km |
|---|---:|---:|---:|---:|---:|
| **GeoTrie** | 14.1, frozen 6.1 | 0.19 / 0.58 µs | 1.3 / 2.7 µs | 6.1 / 9.9 µs | 42 / 75 µs |
| Packed R-tree | 13.1 | 0.30 / 0.75 | 1.9 / 3.7 | 8.1 / 13.5 | 45 / 80 |
| Dense grid | 12.7 | 0.26 / 0.72 | 2.1 / 4.4 | 8.7 / 17.2 | 52 / 96 |
| Hash grid | 12.1 | 0.35 / 1.2 | 2.2 / 4.8 | 10 / 17 | 84 / 138 |
| Flat sorted keys | 12.0 | 0.77 / 1.8 | 3.4 / 8.3 | 21 / 39 | 345 / 381 |
| Full scan | 8.0 | 119 / 170 | 122 / 135 | 142 / 206 | 311 / 451 |
| SQLite R-tree | 60 | 8.3 / 34 | 187 / 890 | 2,400 / 4,100 | 51,000 / 63,000 |
| Original, on LevelDB | 21 | 20 / 140 | 558 / 2,900 | 6,000 / 15,000 | 47,000 / 50,000 |
| *Rows read per wanted, GeoTrie* | | *11* | *2.1* | *1.5* | *1.2* |

At 10 km GeoTrie returns about 11 ids per nanosecond.

**10 million synthetic places worldwide**, one seed, p50 / p99:

| | 500 m | 10 km | 1,000 km | Build |
|---|---:|---:|---:|---:|
| **GeoTrie** | 0.13 / 0.67 µs | 1.6 / 31 µs | 17 / 86 µs | 0.7 s |
| Packed R-tree | 0.21 / 0.96 | 2.3 / 40 | 19 / 80 | 1.1 s |
| Dense grid | 0.29 / 12 | 2.2 / 70 | 38 / 100 | 0.9 s |
| Hash grid | 0.21 / 2.4 | 8.5 / 757 | 9,000 / 22,000 | 1.1 s |

**Changes** to the Tokyo streets (about 1M places):

| | Add, mean / p99 | Remove, mean / p99 | 200 m search | 2 km search |
|---|---:|---:|---:|---:|
| **GeoTrie** | 98 / 509 ns | 94 / 317 ns | 0.39 µs | 5.4 µs |
| Hash grid of arrays | 20 / 96 ns | 110 / 359 ns | 0.88 | 26 |
| B-tree of the same keys | 262 / 550 ns | 221 / 413 ns | 6.8 | 409 |
| LevelDB, binary keys | 1.8 / 2.6 µs | 1.9 / 2.5 µs | 29 | 1,600 |
| SQLite R-tree | 3.9 / 25 µs | 4.5 / 7.0 µs | 41 | 2,300 |
| One sorted array | 166 / 330 µs | | | |

After moving every place once, 2 km searches were 18% slower and the index took 20 bytes a place.
`compact()` undoes both in 30 ms. An occasional add waits for the arrays to grow: 1 ms at 1M places, 8 ms at 10M.

Every area, engine and percentile: [results/report.md](results/report.md).

### Against nanoflann, S2 and GeoCell

The same streets, best of five tries, p50 / p99 in µs, medians of three seeds ([versus.sh](versus.sh), `results/versus-*`):

| | 50 m | 500 m | 2 km | Ten nearest | Add | Bytes |
|---|---:|---:|---:|---:|---:|---:|
| **GeoTrie**, exact circle | 0.25 / 0.71 | 4.7 / 11 | 38 / 72 | 0.54 / 1.7 | 0.10 | 14.3 |
| nanoflann 2.1.1 | 0.63 / 2.0 | 10 / 27 | 96 / 157 | 0.63 / 1.3 | 0.47 | 10.5 and your points |
| S2, the faster of two ways | 4.2 / 14 | 14 / 29 | 59 / 143 | 6.1 / 12 | 0.32 | 55.2 |
| [GeoCell](https://github.com/endograph/geotrie/tree/geocell) | | | | **0.21 / 0.42** | rebuild, 8 s | 74 and your points |

GeoTrie's times include checking each distance against your own coordinates. On a flat city map in 32-bit floats,
nanoflann takes 8.0 µs at 500 m. Its adds use the updatable tree, 172 bytes a place and about three times slower to search.

### Reading these fairly

- Percentiles are across queries, each at its best of five tries (two for the full scan, SQLite and
  LevelDB, on up to 200 queries). They show hard queries, not stalls. The clock ticks every 41 ns, so
  small differences below 200 ns mean little. The report's "warm mean" is finer.
- Dense grid, hash grid and flat keys each got the best of several settings, tuned on circles of
  0.3, 2 and 20 km. The dense grid stopped at its finest setting, 20 bytes a place, on the smaller
  and worldwide sets. Finer might be faster, for more memory. The update test's hash grid was not tuned.
- The R-tree and grids test 32-bit columns. Giving them 8-bit ones might close some of the gap.
- SQLite and LevelDB do far more than this, including durable storage. Their times include that.

## Which one to choose

| You have | Use |
|---|---|
| Uneven data, mixed area sizes, places that change | **GeoTrie** |
| Uneven data that never changes | GeoTrie or a packed R-tree. Frozen GeoTrie is half the size |
| Evenly spread data, or one known area size in one city | Dense grid. It is simpler |
| Many more changes than searches, always small areas | Hash grid |
| Shapes with extent, such as polygons and roads | R-tree. This holds points only |
| Only the ten nearest wanted, and places rarely change | [GeoCell](https://github.com/endograph/geotrie/tree/geocell) |
| Data already in a database, and milliseconds are fine | SQLite's R-tree |

## Where it loses

- **Empty and even areas.** It always reads a whole leaf. On evenly spread places, small circles take
  0.13–0.17 µs against a dense grid's 0.04. In empty areas the grid stops at an empty cell.
- **Tiny areas.** A 50 m circle in Tokyo reads 11 rows per wanted one.
- **Long thin strips along a parallel.** The dense grid is 2.6 times faster in Tokyo and 7 times at 10M
  worldwide. In sparse data, strips also return many extras: 7–20 per wanted on the ocean set.
- **High latitudes.** Cells narrow towards the poles. At 85° and beyond it is about level with the
  R-tree, but a dense grid can be 1.5 times faster. Nothing is missed there.
- **Dense cities** are its best case, not a weakness.

## Fewer bytes

Ids take 4 of the frozen 6.1 bytes. If your rows were stored in the index's order, the ids could go,
leaving about 2.1. That is not built. Freezing drops the full keys, so `each`, `add` and `compact` stop working.

## The original's bugs

Both suspected bugs are real, and running the unmodified code showed three more
([original.sh](original.sh), [output](results/original.txt)):

1. The longitude neighbour is added near the middle of a cell, not near its edge.
2. Every neighbour range ends at the query's own key. North and east come back empty. South and west
   can return everything in between: 2,738 places where under 10 were wanted.
3. `remove` deletes the position object instead of the key, so nothing is removed.
4. Neighbours past the date line throw.
5. At resolution 12, the default start, a range ends before any stored key. It never finds anything.

The LevelDB rival above does what the original meant to do, without these.

## Run it

```sh
sh test.sh                                           # seconds
python3 stamp.py                                     # before publishing a change to docs/
TOKYO=/dir/with/tsvs sh bench.sh find tokyo-streets 1  # under a minute. SHOW=1 prints instead of saving
TOKYO=/dir/with/tsvs sh all.sh                       # everything in results/, about ten minutes
python3 report.py > results/report.md
TOKYO=/dir/with/tsvs sh versus.sh tokyo-streets 1     # against nanoflann, S2 and GeoCell, about a minute
```

The benchmark needs Homebrew's abseil and sqlite, cmake, and git to fetch LevelDB. The Tokyo files come
from [earth/real.sh](https://github.com/endograph/geotrie/blob/geocell/earth/real.sh) on the geocell branch and are © OpenStreetMap contributors, ODbL 1.0. `world` and `ocean` are generated ([data.h](data.h)).
