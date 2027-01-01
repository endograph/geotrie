# Nearby prefix search on Tokyo and Berlin places

**Use spatially ordered prefix bitmaps for local search.** The [supported header](../../earth/text.h) includes direct scans for short lists. Global bitmap intersection remains a benchmark alternative for wide conjunctions. Integrated search beat both baselines on median latency in all 12 paired trials for coffee, common and multi-token queries. In Tokyo the integrated index added only 230 KB over postings, though it took 2.34× the space of spatial alone.

## Tokyo results

Median across trials of per-trial nearest-rank **p50 / p99 in µs**. Empty counts are per 512 queries.

| Query | Empty | Spatial | Postings | Integrated | Adaptive |
|---|---:|---:|---:|---:|---:|
| Coffee near me | 30 | 8.44 / 29.65 | 7.04 / 9.63 | 1.71 / 3.75 | 1.67 / 3.67 |
| Common prefix | 4 | 4.23 / 25.31 | 44.02 / 67.25 | 1.90 / 3.33 | 1.79 / 3.33 |
| Multiple prefixes | 80 | 13.38 / 410.21 | 6.54 / 12.98 | 2.23 / 8.92 | 2.17 / 15.13 |
| Rare name | 210 | 41.54 / 893.31 | 3.63 / 7.27 | 2.73 / 5.83 | 2.23 / 5.38 |
| Unknown prefix | 512 | 0.52 / 2.71 | 0.42 / 0.83 | 0.33 / 0.79 | 0.29 / 0.63 |
| Local miss workload | 499 | 1.06 / 4.35 | 4.04 / 6.81 | 0.67 / 1.33 | 0.58 / 1.21 |
| Wide adversarial AND | 0 | 1057.38 / 1193.52 | 2.48 / 5.90 | 23.23 / 27.00 | 2.69 / 4.15 |

| Static index | Retained bytes | Median build ms |
|---|---:|---:|
| Spatial | 8,577,836 | 80.18 |
| Postings | 19,878,480 | 94.19 |
| Integrated, either policy | 20,108,688 | 102.33 |

The adversarial pairs matched only 3.2 places on average. The tree cannot tighten its radius without ten hits, while postings needs only 1,799 word positions. Adaptive restart recovered most of this gap but raised ordinary multi-prefix p99 from 8.92 to 15.13 µs. Berlin also showed a multi-prefix regression, so restart stays out of the supported header. Dense masks cost one bit per row per frequent interval, so the fixed 256-row cutoff also needs retesting at larger scales.

**Noise and limitations.** Coffee integrated p50 ranged from 1.58 to 1.88 µs versus 6.88–7.38 for postings. Rare-name integrated p50 varied from 1.58 to 3.13 µs and its p99 from 2.92 to 7.63. Treat rare-plan differences and sub-microsecond gaps as inconclusive. The two integrated passes share storage, and their single-prefix code is identical. Cache state, other host work and the small number of tail samples can change rankings. See [summarize.py](summarize.py) for all ranges. All 172,032 timed answers matched the oracle. The optimized and sanitizer edge suites passed.

## Berlin holdout

98,696 places, 54,955 distinct words. The Berlin queries in [prepare.py](prepare.py)
were fixed before timing, with the Tokyo parameters unchanged. Same units and
trial method. Integrated p50 beat postings in every trial for the three target
groups. Median p99 improved in all three. Multi-prefix p99 ranges overlap
(6.17–9.17 versus 8.13–21.92 µs), so individual trials can differ.

| Query | Empty | Spatial | Postings | Integrated | Adaptive |
|---|---:|---:|---:|---:|---:|
| Coffee near me | 83 | 9.19 / 46.35 | 4.23 / 6.96 | 1.42 / 3.60 | 1.40 / 3.60 |
| Common prefix | 17 | 3.31 / 19.13 | 34.98 / 67.21 | 1.54 / 2.79 | 1.48 / 2.77 |
| Multiple prefixes | 136 | 12.58 / 98.46 | 4.63 / 9.31 | 2.08 / 6.63 | 2.04 / 10.25 |
| Rare name | 223 | 19.63 / 673.52 | 1.73 / 6.96 | 1.38 / 4.46 | 1.38 / 7.25 |
| Unknown prefix | 512 | 0.38 / 0.90 | 0.29 / 0.71 | 0.27 / 0.69 | 0.29 / 0.50 |
| Local miss workload | 505 | 0.83 / 1.62 | 3.15 / 4.60 | 0.54 / 1.17 | 0.46 / 1.04 |
| Wide adversarial AND | 512 | 1053.58 / 1183.69 | 4.06 / 5.71 | 23.40 / 29.06 | 3.58 / 5.81 |

| Static index | Retained bytes | Median build ms |
|---|---:|---:|
| Spatial | 6,865,851 | 84.49 |
| Postings | 21,348,387 | 106.23 |
| Integrated, either policy | 21,545,827 | 114.77 |

All 172,032 timed Berlin answers matched. Host one-minute load went from
7.19 to 6.30, CPU idle from 80% to 83%. Tokyo lacked a load snapshot.
Berlin's adversarial pairs returned zero matches throughout. Intersecting
postings globally won every trial against the tree on that workload.

## Reproduce

From this directory on arm64 macOS with Apple clang, Python 3 and zlib:

```sh
sh run.sh test                 # ASan + UBSan edge cases, no map required
mkdir -p data
# Optional: copy Earth's pinned Tokyo.osm.pbf into data/ before this step
sh run.sh Tokyo                # extract, prepare, benchmark, summarize, build CLI
python3 nearby.py 35.6812 139.7671 1000 3 "coffee near me"
sh run.sh Berlin               # run cities sequentially, shared scratch directory
python3 summarize.py           # just read the checked-in CSVs
```

[BBBike Tokyo and Berlin](https://download.bbbike.org/osm/bbbike/) © [OpenStreetMap contributors](https://www.openstreetmap.org/copyright), ODbL 1.0. The download rotates. [extract.sh](extract.sh) checks both SHA-256 pins. For exact replay retain that PBF. Use `ANY=1 sh run.sh Berlin` for a newer snapshot. The script locally adapts Earth's PBF reader to keep the cleaned place name alongside tag values. It inherits the 60-byte field cap, named node/way selection and mean-of-vertices way coordinates. No map is committed.

## Contract

[prepare.py](prepare.py) applies Unicode NFKC and case folding, then splits into alphanumeric runs. Each query token must prefix some token of the row, in any order. Tokens can match the same word. A trailing “near me” uses the supplied origin and radius. Empty text matches all rows. “Coffee” matches names, brands, cuisine (including coffee_shop), or other selected OSM values. There is no cafe synonym, Japanese morphological segmentation or relevance ranking.

[search.h](search.h) freezes the four benchmark plans. The separate [supported index](../../earth/text.h) was checked against all 7,168 city oracle answers after extraction. The tables time the frozen implementations. The supported index takes normalized nonempty UTF-8 words and returns at most k (squared chord, original row) pairs in ascending order within the inclusive Earth chord limit. The input uses Earth's double-precision unit vectors. Near-first traversal prunes only when the squared distance to the node box exceeds the radius or current kth distance, retaining ties. Row numbers, offsets and array sizes must fit 32 bits.

## Plans

All plans store a packed sorted dictionary, sorted token IDs per row, and the same coordinates and original IDs. Each prefix resolves to a contiguous dictionary interval. A bounded max heap ranks qualifying rows.

* **Spatial** visits a widest-axis median k-d tree with 16-row leaves. It checks distance before testing a row's token IDs against the intervals. A globally unknown prefix exits before traversal.
* **Postings** materializes one deduplicated list per distinct prefix interval, sharing unary paths. For a shortest list below 256 rows it scans that list and verifies any remaining conditions. Otherwise it intersects dense bitmaps in 64-row blocks and ranks the set bits.
* **Integrated** uses the same postings in k-d order. Each 64-row leaf corresponds to one word per bitmap. It only intersects words at spatially competitive leaves. Short lists take the same direct route as postings.
* **Adaptive** reuses the integrated index. For multiple dense terms, if 32 visited leaves have failed to fill k, discard the partial heap and restart with a global bitmap intersection. This prevents duplicate hits. The budget is exploratory, chosen after seeing wide-query failures.

## Measurement

Apple M4, Apple clang 21.0.0, C++20, -O3 -mcpu=native -ffp-contract=off, Python 3.15.2. Single thread, shared host. Tokyo had 115,088 places, 82,775 distinct words. SHA-256 of normalized rows `1ca6af84bf309e873814d04694e7043146566c5d5eda4db6bccada209299815f` and queries `3f89e6d3399ca79d398a6fc4d95ea205f2464318e00ec9259951eaaa8d0a0900`.

[bench.cpp](bench.cpp) checks every warm and timed result against an exhaustive raw-string prefix scan with separate distance arithmetic and full sort. The oracle shares the prepared inputs and Earth coordinate/radius conversions. Another 6,000 seeded checks exercise variable k, duplicate locations, poles, date line, Unicode, prefix overlap, partial blocks, sparse/dense transitions, zero and adjacent floating-point radii.

Each of 12 trials rebuilds the three indexes in rotating order, warms them, then runs four separate passes in balanced Latin-square order over the same shuffled query IDs. The ignored data/times.csv records nanoseconds per search including interval lookup and result construction, excluding normalization, validation and I/O. ID is the zero-based line in data/queries. Order selects the pass permutation in bench.cpp. Per-trial nearest-rank quantiles and builds from normalized rows are in [Tokyo timings](tokyo-quantiles.csv), [Tokyo builds](tokyo-build.csv), [Berlin timings](berlin-quantiles.csv) and [Berlin builds](berlin-build.csv). Bytes count index object and vector capacities including coordinates and text, excluding original input, build scratch, allocator overhead and query workspace.

512 queries per group, k=10. Origins sampled from actual places, radii 500 m, 2 km or 10 km unless specified. Rare queries shorten a low-frequency name token and add another name prefix, half at their source. Local misses use 25 m. Adversarial pairs such as “restaurant park” use 80 km and return fewer than ten rows on average. This is a stress mix, not an estimate of user traffic.
