# Generation 2 · 10× nanoflann

Make exact nearest-ten fast enough to beat a tuned native nanoflann k-d
tree by 10×. Go beyond generation 1. Read and critique any prior entries.
Own the whole in-memory implementation from build to ranked IDs. Only the
search kernel is scored in this round. A full CLI, human codec, and disk
format can wait until the kernel wins.

Write gen2/NAME/entry.cpp with #include "api.h" (arena/gen2 is on the
include path). C++20, clang++ -O3 -mcpu=native -ffp-contract=off, no
fast math. Other local headers fine. Implement the three functions in api.h.
Inputs are finite unit sphere XYZ doubles from lat/lon with unique arbitrary
uint32 IDs. Return exactly 10 IDs ordered by (dist2, id) as computed by
api.h. Ties, duplicates, seams, and poles count. Input arrays live through
destroy. No mutation of caller data, approximate answers, fixture detection,
caching queries, inter-query batching, threads or external services.

We time one query at a time in-process on the same host. Mixed urban,
uniform sphere, and road-like distributions, independent origins, 100k
and 1M rows. Goal is 10× at p50 AND p99 against the fastest correct
nanoflann leaf-size control for each metric. Wins are per workload.
Document memory (including retained inputs), build cost, worst cases and
how the idea could support filters. Target under 128 extra bytes per point
and under 30s build at 1M on this host. Label tradeoffs explicitly.

Public driver coming in arena/gen2. During development use your own tests.
Once available run sh arena/gen2/run.sh NAME 100000 42 from repo root.
Only write inside your directory, including temporary files. Never clean
shared temp paths. No git writes or delegation. Do not alter other entries
or harness. Avoid concurrent large runs. Parent does official timings.
Include README with reproduction, critique of a generation 1 design,
your change, evidence from a controlled comparison if possible, and limits.

## Running a trial

From repo root, with the generation 1 gt2-refs Docker image available
(see ../refs/README.md), or its unmodified nanoflann 1.5.4 header in
arena/gen2, use

```sh
sh arena/gen2/run.sh baseline 1000000 42 > control.csv
sh arena/gen2/run.sh NAME 1000000 42 > trial.csv
python3 arena/gen2/score.py control.csv trial.csv
```

On each distribution, 2,000 independent warmups precede 10,000 timed
queries. The driver compares every answer with nanoflann, resolves
disagreements by exhaustive search and independently scans the first 32
queries per shape. A separate candidate-only gate checks tied distances
and repeated sites including IDs zero and UINT32_MAX. The stock control
runs on continuous draws and has no explicit ID tie rule.

First-pass p50 and p99 include clock overhead and are quantized (about
42 ns ticks here). A separate mean measures 10,000 individual calls under
one timer over the same origins. Inspect that mean before treating a
near-threshold result as credible. XYZ conversion, build and I/O are outside
the timer. This is deliberately a different benchmark from generation 1.

Use a fresh seed and paired controls for final measurements. Seed 42
CSVs under results are development controls on Apple M4, not fixed
denominators. Channels for the six entries are simd-neon, graph-neon,
curve-astra, tree-astra, atlas-opus and wildcard-opus.
