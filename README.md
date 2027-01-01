# GeoCell

The exact ten nearest places on Earth, usually in one lookup. In memory, arm64 only.
GeoCell cuts the globe into cells and stores, for each one, every place that could be among
the ten nearest to any spot inside it.

```cpp
#include "earth/places.h"                            // build with -std=c++20 -ffp-contract=off
std::vector<earth::Spot> spots = {earth::spot(35.68, 139.77), /* ... */};
earth::Places places(spots.data(), spots.size());    // keep spots alive
uint32_t rows[10];
size_t n = places.search(earth::spot(35.69, 139.70), rows);  // nearest first
```

It also finds the nearest ten with a label, such as coffee, and stops at a radius if you give one.
[How it works](earth/README.md) · [Goals and results](earth/MISSION.md)

**GeoCell or [GeoTrie](https://github.com/endograph/geotrie)?** They are siblings. On 1,016,439 Tokyo streets:

| | GeoCell | GeoTrie |
|---|---|---|
| Question | What are the ten nearest? | What is in this area? |
| Ten nearest, p50 / p99 | **0.21 / 0.42 µs** | 0.54 / 1.7 µs, by widening a circle |
| Everything in an area | No, it stops at ten | **Yes** |
| Index bytes per place | 74 | **14** |
| Build | 8 s | **0.04 s** |
| Add or remove a place | Rebuild | **About 0.1 µs** |

Measured with [GeoTrie's comparison script](https://github.com/endograph/geotrie/blob/main/versus.sh), medians of three runs.

**About the name.** This project was called geotrie2 until January 2027. Older documents, results and the
[first landing page](https://rt2zz.github.io/geotrie2/) ([source](artifacts/geotrie2/index.html)) still say so.

## The research behind it

Short codes where people are. Exact nearby search in one file.

Imagine sending a friend a short code for a station entrance. Their phone can
decode it offline, find the nearest ten coffee shops, and explain why it stopped
searching. A new station across town can change tomorrow's search index without
changing the meaning of the code you sent today.

**Current work** is split in two. [Earth](earth/MISSION.md) pursues real places.
[Space](space/MISSION.md) is the general form, for any low-dimensional
coordinates. They share [one tree](core/README.md) and a gate that protects both.

This branch is a research repo. The first two experiments run on stock Python 3.10+.

```sh
python3 -m unittest
python3 nearby.py
python3 atlas.py
```

[Design notes](DESIGN.md) compare Neon and Opus and describe what to build next.
The [original geotrie](https://github.com/endograph/geotrie/tree/legacy) used lexicographic order
in LevelDB for spatial lookup. Here the public code, storage order and query
plan can evolve independently. There is no compatibility target.

[Generation 1 results](arena/GENERATION1.md) · All 18 entries passed both 100,000-point trials.

## What the experiments say

**Nearby.** For 20,000 synthetic points and 50 origins, find the nearest 10.
80% of draws come from a single city cluster, the rest from a uniform sphere.
Two independent-of-location tag assignments stand in for normalized tokens.
The common tag matches 4,946 points and the rare one matches 40.
All 600 ranked result lists matched exhaustive search under the same
floating-point metric. The tests also exercise ties, poles, the date line,
missing terms and fewer than ten results.

Median leaf rows inspected, including rejected rows, or posting entries scanned

| Plan | No filter | Common | Rare |
|---|---:|---:|---:|
| Spatial tree, filter at leaf | 79.5 | 157 | 5,663.5 |
| Skip branches by exact token mask | 79.5 | 157 | 429 |
| Separate spatial tree per term | 79.5 | 77 | 40 |
| Scan lists of ≤128 matches, else use masks | 79.5 | 157 | 40 |

The per-term trees hold 4,986 extra row references plus nodes, alongside
the postings. The script counts node visits separately. A row in a contiguous
list may cost much less than a random read. **These counts measure work,
not latency.** No PostGIS or geotrie speedup has been measured.

**Codes.** Take a synthetic 44-bit address. Replace its 16-bit head with
a compressed prefix and keep the 28-bit tail intact. Charge five bits per
address for a dictionary edition. Compare a 32-entry shortcut table with
a recursively weight-balanced alphabetic code that preserves sort order.
Both books are checked for prefix freedom over all 65,536 heads.

| Mean base32 symbols, rounded up per address | Fixed | Shortcuts | Alphabetic |
|---|---:|---:|---:|
| Held-out draws, same hotspots | 9 | 8.40 | 8.44 |
| Hotspots moved | 9 | 10.00 | 10.16 |
| Uniform | 9 | 10.00 | 10.19 |

The training set has 100,000 draws, 80% concentrated in 32 adjacent heads.
The shifted case moves that 80% to a disjoint group. This is an optimistic
compression test on ordered integers. It omits framing, checks, dictionary
storage and actual geometry. Even here neither scheme saves a full character
on average. Try shared context before standardizing an atlas.

## Independent implementations

See [the mission](MISSION.md) for the generation 1 protocol. Each entry
owns its address codec, build format and search engine. From this directory
with Python 3.10+ and the entry's native compiler available, try

```sh
(cd entries/trie-astra && ./prepare)
python3 arena/judge.py entries/trie-astra
python3 arena/bench.py --seed 239071 entries/trie-astra entries/tree-astra
```

The trial rebuilds each entry sequentially, shifts the cluster across the
date line, and replaces about 40% of tokens with one of 676 new names.
Each run checks 600 addresses and 160 distinct query results against a
brute-force oracle. The first pass warms the reader. The next ten passes
repeat those queries. The JSON field `us` contains p50/p95/p99 elapsed
microseconds per request, including pipes, formatting and scheduling.
Each group includes 32 distinct origins. Batch times include process open.
A failing entry emits an error record. Timings on a shared host can be
noisy. Use repeated trials before drawing architectural conclusions.

[External reference trials](arena/refs/README.md) · S2, nanoflann, Lucene, Redis GEO and PostgreSQL diagnostics.

[Experiments that did not go in](experiments/DECISIONS.md) · A searched curve, population-weighted codes, and Blood.

[Generation 2 results](arena/gen2/RESULTS.md) · [Generation 3 point and region experiments](arena/gen3/MISSION.md)

## Publishing the first landing page

GitHub Pages serves the root of `gh-pages` in `rt2zz/geotrie2`. The local
`pages` remote points there. After committing site edits, review the files
below and publish just that directory on top of the previous deployment.

```sh
git fetch pages gh-pages
git ls-tree -r --name-only HEAD:artifacts/geotrie2
site=$(git commit-tree HEAD:artifacts/geotrie2 -p pages/gh-pages -m "Update GeoTrie2 landing page")
git push pages "${site}:refs/heads/gh-pages"
```
