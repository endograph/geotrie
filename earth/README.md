# GeoCell · Earth's index

`places.h` finds the exact nearest ten places, optionally with one label and within a
radius. [Mission and results](MISSION.md).

```cpp
std::vector<earth::Spot> spots = {earth::spot(35.68, 139.77), /* ... */};
earth::Names names;                          // text to label numbers
std::vector<uint32_t> labels = {names.add("coffee"), /* one per place */};
earth::Places places(spots.data(), spots.size(), labels.data());

uint32_t rows[10];
size_t n = places.searchLabel(earth::spot(35.69, 139.70), names.find("coffee"), rows,
                              earth::chord2(500)); // meters
```

Answers are row numbers, nearest first, ties to the lower row. Slots past the
returned count are unspecified. The places must
outlive the index. Static, in memory, arm64 only. Distances are on a sphere.

## How a search runs

1. **Cell record.** The globe is cut into cells, each with a record of every place
   that can be among the ten nearest of any origin inside. One lookup, 3 to 5 cache
   lines, and a SIMD sort usually give the answer.
2. **Close calls.** If single precision cannot prove the order, the twelve nearest are
   compared in double precision, or the whole record if many tie.
3. **Tree.** Cells too costly to finish have no record. Those origins, and labels
   without cells, use the [shared tree](../core/README.md).

Labels on at least 1,000 places get cells too, largest first, while space lasts. Places off
the unit sphere are refused. Origins off it are answered by the tree.

## Files

| | |
|---|---|
| `places.h` | the index, coordinates and distances |
| `names.h` | label text to numbers |
| `cells.h`, `cells_build.h`, `geometry.inc`, `networks.h` | cell records, from `gen4/opus` |
| `test.sh` | exactness, optimized and sanitized, about 20 s |
| `trial.sh`, `entry.cpp`, `score.py` | the target benchmark |
| `real.sh`, `osm.cpp`, `real.cpp` | real places and streets from OpenStreetMap |
| `paths.cpp` | how often each step answers, and what it costs |
| `run.sh`, `bench.cpp` | the shared tree against Generation 4's |

## Nearby text search

[Text index](text.h) supports any k and multiple token prefixes. Build with C++20
and `-ffp-contract=off` on arm64. It owns its static, in-memory data.

```cpp
#include "text.h"
earth::text::Index placesByText({
    {earth::spot(52.52, 13.405), {"central", "coffee", "shop"}},
    {earth::spot(52.51, 13.41), {"coffee", "roasters"}}
});
auto hits = placesByText.search({earth::spot(52.52, 13.40), earth::chord2(1000),
                                 10, {"coff", "sh"}});
```

Supply valid UTF-8 tokens, each 1–255 bytes, and normalize queries the same way.
The example [preprocessor](../experiments/text-research/prepare.py) uses NFKC,
case folding and alphanumeric runs. Every nonempty prefix must match a token,
possibly the same one. No prefixes means all rows. Results are pairs of squared
chord distance and zero-based input row, ordered by both, within the inclusive
limit. Use `memory()` for retained bytes. Row counts, token counts and packed
offsets must fit 32 bits.

Tested on 98,696 Berlin and 115,088 Tokyo places. Wide conjunctions with few
hits can visit the whole tree. Frequent prefixes each cost a bit per row.
[Measurements and limitations](../experiments/text-research/README.md).
Run `sh earth/text_test.sh` for optimized and sanitized exactness checks.
