# Native and service reference trials

Run from the repository root on ARM64 with Docker.

```sh
sh arena/refs/run.sh > arena/results/references.json
docker run --rm --network none gt2-refs python3 compare.py 239071 > arena/results/references-2.json
```

Hardware Opus and all four adapters run sequentially in the same Ubuntu
24.04 container. One process per engine stays open. The driver times a
tab-separated query through a pipe until it has parsed and, where needed,
reranked the reply. Index construction and startup are excluded. All data
are synthetic. These are adapter costs for this workload, not a comparison
of bare kernels, server throughput or storage. No concurrent updates.

Each seed starts with the arena's date-line fixture and excludes latitudes
outside Redis GEO's range for **every** engine. Take 64 origins slightly
offset from sampled places. Ask for ten nearest overall, ten coffee and ten
shopab, in shuffled order. Repeat the same 192 queries for three warm passes
and ten timed passes. Results give p50, p95 and p99 microseconds. Count
distinct queries whose ordered IDs differ from a full haversine scan.

* Hardware Opus is the frozen generation 1 engine, with arbitrary token
  search. The references get dedicated spatial structures for the two
  measured tokens as well as the global set. This favors lookup speed and
  duplicates data. It does not measure general text search.
* Google S2 0.10.0 uses S2ClosestPointQuery. nanoflann 1.5.4 indexes unit
  sphere XYZ with squared Euclidean distance, 16 points per leaf.
* Lucene Core 10.3.1 runs on Java 21 with the vector module, one in-memory
  segment and LatLonPoint.nearest on separate fields. Redis 7.0.15 runs
  via redis-py over a Unix socket. GEOSEARCH starts at 200 m (5 km for
  shopab) and quadruples the radius until 16 candidates or 21,000 km.
  That client and the extra server round trips are included in Redis time.
* Lucene and Redis use quantized coordinates. The driver retrieves 16
  candidates, then sorts them using original doubles in Python. Raw mismatch
  counts compare the first ten before refinement. Candidate p50 excludes
  refinement. Passing these cases does not guarantee arbitrary ties or
  recall, especially if a true neighbor falls outside the 16 candidates.

## PostgreSQL diagnostic

With the [pilot image](../POSTGIS.md) built, run
`python3 arena/postgis.py --diagnose > arena/results/pg-diagnostic.json`.
This separate test uses the full 100k date-line fixture and PostgreSQL
server timing. Both plans use GiST and return the same ordered IDs as the
oracle over 32 plain top-ten queries. After a warmup, five passes gave
3,200 µs median with PostGIS geography and 297 µs with PostgreSQL cube
over unit vectors. Chord length preserves spherical distance order.
One representative plan touched 413 shared buffers versus 93 for cube.
The vector table omits tokens. This changes the data type, table layout,
index and distance operator together. It cannot isolate their individual
costs or substitute for general geography support.

## Measured medians in microseconds

Each pair is [seed 752031](../results/references.json) / [seed 239071](../results/references-2.json).

Engine | Nearest | Coffee | Shopab
---|---:|---:|---:
hardware-opus | 2.92 / 3.67 | 3.0 / 3.75 | 5.04 / 6.04
nanoflann | 4.54 / 5.62 | 4.5 / 5.5 | 3.88 / 4.71
s2 | 15.62 / 19.96 | 14.42 / 20.29 | 5.04 / 6.0
lucene | 101.25 / 102.88 | 101.04 / 100.42 | 47.58 / 54.33
redis | 145.96 / 165.42 | 128.38 / 147.17 | 104.38 / 115.75

All five adapters matched the oracle on 384 distinct cases after refinement.
Before refinement Lucene differed on 2 and Redis on 15. Hardware Opus led
on nearest and coffee. nanoflann won on shopab. A useful next test is to
replace the small-token scan with an optional compact k-d tree, measuring
the crossover in latency and bytes against posting count.

## Four-way artifact trial

From the repo root, build both Docker images as above and in the PostGIS
pilot, then run `sh arena/refs/four.sh > arena/results/four.json`. The
[recorded run](../results/four.json) uses the full 100K date-line workload
with seed 752031, 32 origins, three top-ten request types, three warm-ups
and ten measured passes. Each engine receives the same shuffled sequence.
Each sample spans writing a request through a pipe to parsing all ten IDs.
The arrays are p50, p95 and p99 in microseconds. Every ordered result
is checked against the exhaustive oracle outside the timer.

Clients run in the reference container. PostGIS uses prepared queries via
psql and a Unix socket to a disposable database with networking disabled.
Hardware Opus reports file size, PostgreSQL reports total relation size,
S2 reports SpaceUsed and nanoflann counts the trees and point/ID capacity.
The in-memory adapters maintain separate indexes for both measured terms.
These are distinct storage models and include neither complete process
memory nor database installation costs.
