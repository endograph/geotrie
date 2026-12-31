# GeoTrie2 · first independent implementations

All 18 prototypes are frozen at `5b3d5bd`. Each owns its code format,
persistent storage and exact-search implementation. The teams shared
one working tree and were instructed to work independently in their
own directories. There was one implementation per model and architectural
brief. Language, tuning effort and layout vary, so these are comparisons
of implementations, not estimates of model or architecture effects.

## What to carry forward

* Keep [Trie Opus](../entries/trie-opus/README.md) as the prefix baseline.
  It has the smallest index on the first shifted trial. The team's internal
  test suggests a small amount of measured bounding data can preserve
  contiguous prefixes while avoiding many unnecessary block reads.
* Challenge it with [Curve Opus](../entries/curve-opus/README.md). In the
  [controlled layout comparison](results/curve-opus-layouts.txt), data-dependent
  cuts reduced average blocks visited for plain nearest queries on all four
  synthetic distributions relative to fixed Hilbert order.
* Test the [Hardware Opus](../entries/hardware-opus/README.md) candidate
  selection strategy on both layouts. Preserve full coordinates for final
  decisions and check ambiguous ties against the oracle.
* Test [Compiler Opus](../entries/compiler-opus/README.md) lossless
  decimal compression on real coordinate distributions. Its internal trials
  found 38–55% savings at 5–6 decimals and none on full-precision random
  doubles. Its region-specific token layout helped mainly when every query
  included a word. Try a workload shift before adopting that optimization.
* Keep [Wildcard Opus](../entries/wildcard-opus/README.md) as a graph control
  and [Tree Opus](../entries/tree-opus/README.md) as a spoken-code control.

## How to read the trials

Apple M4, synthetic date-line cluster, 32 distinct origins per workload,
one warm pass and ten timed passes. Times are **p50 / p99 microseconds**
including process communication on an already-open reader. Some trials
experienced severe host contention. Do not rank small differences or tails.
Index sizes exclude binaries, decoder tables and working memory. A printable
character may include punctuation. Code length alone cannot measure usability.
No external baseline or 10× speedup has been established.

Nearest, common and rare request ten results. Radius returns all points
within 500 m. Bounded requests up to ten matching the sampled point's
token within 5 km. Each run also checks 600 address round trips. The
second seed changes the points, queries and order of entries.

```sh
python3 arena/bench.py --seed 239071 entries/*
python3 arena/bench.py --prepared --seed 752031 entries/*
python3 arena/report.py arena/results/{generation1,replication}.jsonl
```

## [100,000 points](results/generation1.jsonl) · seed 239071 · 10 timed passes

Entry | B/point | Build ms | Nearest | Common | Rare | Radius | Bounded | 3 m chars
---|---:|---:|---:|---:|---:|---:|---:|---:
[compiler-astra](../entries/compiler-astra/README.md) | 20.46 | 85.68 | 245.42 / 276.50 | 16.33 / 21.71 | 15.12 / 19.96 | 290.62 / 498.25 | 15.08 / 20.00 | 7.00
[compiler-neon](../entries/compiler-neon/README.md) | 65.71 | 25.59 | 11.62 / 15.88 | 11.96 / 16.04 | 11.29 / 19.79 | 36.42 / 111.67 | 11.17 / 17.71 | 7.00
[compiler-opus](../entries/compiler-opus/README.md) | 15.48 | 346.31 | 28.08 / 3472.46 | 27.71 / 3951.08 | 29.46 / 8288.62 | 57.25 / 4605.75 | 25.67 / 2202.79 | 7.00
[curve-astra](../entries/curve-astra/README.md) | 35.16 | 58.68 | 12.62 / 16.42 | 21.17 / 36.21 | 13.04 / 17.08 | 49.62 / 151.29 | 14.54 / 34.88 | 7.00
[curve-neon](../entries/curve-neon/README.md) | 42.90 | 73.2 | 13.58 / 20.04 | 13.62 / 21.58 | 11.04 / 15.12 | 40.79 / 121.96 | 11.38 / 20.83 | 7.00
[curve-opus](../entries/curve-opus/README.md) | 15.82 | 24.68 | 7.71 / 10.25 | 7.79 / 11.25 | 7.67 / 11.08 | 19.46 / 52.33 | 7.75 / 10.75 | 7.00
[hardware-astra](../entries/hardware-astra/README.md) | 38.85 | 48.92 | 14.88 / 7368.54 | 15.62 / 13418.88 | 14.29 / 2070.17 | 55.08 / 928.67 | 14.50 / 1247.12 | 7.00
[hardware-neon](../entries/hardware-neon/README.md) | 52.87 | 50.13 | 7.71 / 10.88 | 8.42 / 12.00 | 7.92 / 11.46 | 25.75 / 76.58 | 7.25 / 10.62 | 7.00
[hardware-opus](../entries/hardware-opus/README.md) | 22.58 | 23.86 | 7.54 / 10.71 | 7.58 / 10.75 | 9.83 / 13.21 | 15.75 / 42.21 | 7.62 / 12.08 | 6.99
[tree-astra](../entries/tree-astra/README.md) | 30.15 | 67.76 | 10.62 / 15.29 | 11.58 / 15.58 | 10.96 / 14.54 | 44.54 / 133.38 | 10.58 / 14.96 | 7.00
[tree-neon](../entries/tree-neon/README.md) | 53.31 | 55.67 | 9.38 / 54.58 | 9.50 / 63.79 | 8.21 / 48.42 | 27.00 / 112.79 | 8.17 / 33.75 | 7.00
[tree-opus](../entries/tree-opus/README.md) | 16.26 | 27.86 | 8.33 / 10.79 | 8.54 / 11.08 | 8.67 / 12.29 | 26.38 / 76.29 | 8.12 / 12.29 | 7.00
[trie-astra](../entries/trie-astra/README.md) | 42.60 | 75.61 | 16.04 / 21.25 | 16.46 / 20.67 | 15.04 / 20.46 | 57.00 / 170.79 | 14.71 / 19.08 | 7.00
[trie-neon](../entries/trie-neon/README.md) | 43.41 | 50.63 | 13.00 / 73.92 | 13.21 / 389.71 | 11.54 / 76.33 | 41.33 / 228.71 | 12.46 / 78.17 | 8.00
[trie-opus](../entries/trie-opus/README.md) | 14.56 | 55.99 | 11.25 / 14.42 | 11.21 / 15.33 | 14.29 / 19.00 | 35.71 / 99.79 | 10.62 / 18.17 | 6.99
[wildcard-astra](../entries/wildcard-astra/README.md) | 31.74 | 63.32 | 24.29 / 36.79 | 25.62 / 36.33 | 15.00 / 18.58 | 52.62 / 151.42 | 17.04 / 29.88 | 7.00
[wildcard-neon](../entries/wildcard-neon/README.md) | 55.60 | 35.32 | 10.62 / 15.75 | 10.46 / 15.04 | 8.62 / 11.92 | 37.50 / 126.54 | 8.79 / 14.33 | 7.00
[wildcard-opus](../entries/wildcard-opus/README.md) | 41.76 | 582.02 | 9.12 / 12.58 | 9.38 / 12.29 | 9.29 / 13.04 | 38.04 / 133.54 | 8.75 / 12.00 | 7.00

## [100,000 points](results/replication.jsonl) · seed 752031 · 10 timed passes

Entry | B/point | Build ms | Nearest | Common | Rare | Radius | Bounded | 3 m chars
---|---:|---:|---:|---:|---:|---:|---:|---:
[compiler-astra](../entries/compiler-astra/README.md) | 20.51 | 83.07 | 247.29 / 271.83 | 16.67 / 22.38 | 14.96 / 20.17 | 323.33 / 533.71 | 15.50 / 21.92 | 7.00
[compiler-neon](../entries/compiler-neon/README.md) | 65.78 | 24.39 | 11.58 / 15.21 | 11.79 / 16.25 | 11.21 / 15.75 | 51.33 / 112.96 | 11.00 / 15.79 | 7.00
[compiler-opus](../entries/compiler-opus/README.md) | 15.49 | 45.21 | 8.33 / 11.21 | 8.29 / 11.08 | 8.88 / 12.25 | 25.33 / 49.17 | 8.42 / 11.92 | 7.00
[curve-astra](../entries/curve-astra/README.md) | 35.13 | 58.22 | 13.71 / 36.75 | 27.50 / 99.71 | 13.62 / 36.38 | 85.67 / 322.54 | 18.67 / 88.17 | 7.00
[curve-neon](../entries/curve-neon/README.md) | 42.95 | 70.79 | 14.88 / 20.96 | 15.42 / 19.96 | 11.12 / 14.29 | 61.21 / 130.54 | 11.88 / 20.29 | 7.00
[curve-opus](../entries/curve-opus/README.md) | 15.82 | 21.66 | 7.83 / 11.21 | 7.75 / 10.42 | 7.67 / 10.62 | 25.50 / 53.29 | 7.67 / 10.54 | 7.00
[hardware-astra](../entries/hardware-astra/README.md) | 38.83 | 38.24 | 11.38 / 14.79 | 12.12 / 16.25 | 11.88 / 15.17 | 46.71 / 103.75 | 11.29 / 15.38 | 7.00
[hardware-neon](../entries/hardware-neon/README.md) | 52.80 | 47.03 | 8.12 / 11.38 | 8.08 / 11.38 | 7.83 / 11.58 | 38.62 / 80.12 | 7.75 / 10.96 | 7.00
[hardware-opus](../entries/hardware-opus/README.md) | 22.49 | 21.35 | 7.46 / 9.29 | 7.58 / 9.58 | 9.46 / 12.83 | 21.12 / 47.54 | 7.92 / 12.62 | 7.00
[tree-astra](../entries/tree-astra/README.md) | 30.15 | 51.17 | 11.17 / 14.75 | 11.83 / 15.88 | 11.54 / 17.12 | 70.62 / 161.00 | 11.62 / 15.71 | 7.00
[tree-neon](../entries/tree-neon/README.md) | 53.24 | 38.59 | 8.96 / 12.17 | 9.17 / 12.38 | 8.25 / 11.25 | 31.96 / 79.08 | 7.62 / 11.00 | 7.00
[tree-opus](../entries/tree-opus/README.md) | 16.26 | 26.41 | 8.42 / 10.62 | 8.33 / 11.08 | 8.62 / 12.08 | 36.58 / 77.12 | 8.46 / 11.71 | 6.99
[trie-astra](../entries/trie-astra/README.md) | 42.67 | 73.41 | 15.75 / 20.12 | 16.08 / 20.71 | 14.58 / 18.25 | 80.58 / 178.33 | 15.12 / 20.46 | 7.00
[trie-neon](../entries/trie-neon/README.md) | 43.37 | 32.03 | 12.50 / 17.12 | 12.54 / 16.71 | 11.29 / 16.12 | 49.58 / 114.62 | 11.62 / 16.08 | 8.00
[trie-opus](../entries/trie-opus/README.md) | 14.56 | 52.68 | 11.12 / 15.96 | 11.33 / 16.33 | 14.50 / 19.71 | 49.08 / 105.62 | 12.04 / 19.71 | 6.98
[wildcard-astra](../entries/wildcard-astra/README.md) | 31.73 | 62.54 | 20.04 / 33.08 | 24.71 / 33.75 | 11.46 / 17.12 | 71.62 / 160.38 | 13.54 / 27.62 | 7.00
[wildcard-neon](../entries/wildcard-neon/README.md) | 55.57 | 32.22 | 11.88 / 16.50 | 11.21 / 16.17 | 8.33 / 11.25 | 59.92 / 125.12 | 8.96 / 15.46 | 7.00
[wildcard-opus](../entries/wildcard-opus/README.md) | 41.76 | 69.68 | 9.33 / 12.79 | 9.42 / 12.54 | 9.04 / 12.21 | 56.96 / 141.42 | 8.92 / 11.71 | 6.99
