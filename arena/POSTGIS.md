# PostGIS pilot

On an Apple M4, compare a PostgreSQL 16.16 / PostGIS 3.7.1 ARM Linux
container against three native macOS entries. From the repo root run

```sh
docker build -t geotrie2-pgbench:16 - < arena/PostGIS.Dockerfile
python3 arena/postgis.py > arena/results/postgis.json
python3 arena/postgis.py --city > arena/results/postgis-city.json
```

Each run creates an isolated disposable database with no network listener.
Postgres stores integer IDs, exact tokens and geography points. Count the
vacuumed table, GiST geography index and token B-tree, excluding database
installation, WAL, primary key and system catalogs. GeoTrie2 counts its
entire static index file, excluding program code and embedded codec tables.
This compares searchable datasets, not equivalent transactional features.

Each fixture has 100k synthetic points, 32 sampled locations offset slightly
from stored points and three top-10 workloads. The city control restores
the original SF cluster with the same token assignments. Both systems must
match exhaustive spherical search in order, including ID ties. The inner
KNN query keeps all ties for tenth place so adding an ID tiebreaker does
not force a full sort over the entire table. Representative plans are saved.
These are exact single-token filters, not full-text search.

Timings are warm microseconds (p50/p95/p99), ten passes after one warmup.
SQL runs inside PL/pgSQL and collects IDs into an array. Native measurements
include a local pipe round trip. Host scheduling, virtualized Linux, query
order, and those different measurement boundaries limit speed conclusions.
Use a native same-host replication, more origins, real POIs, additional
index designs and matched timing boundaries before claiming a speedup.

## [Date line](results/postgis.json)

Engine | Bytes per point | Nearest | Common | Rare
---|---:|---:|---:|---:
postgis | 165.89 | 3225 / 3727 / 5573 | 3276 / 3674 / 3959 | 30 / 38 / 50
trie-opus | 14.56 | 10.62 / 13.29 / 14.25 | 11.04 / 13.46 / 14.46 | 13.96 / 16.79 / 17.75
curve-opus | 15.82 | 7.75 / 9.58 / 11.62 | 7.71 / 8.96 / 10.12 | 7.71 / 9.25 / 10.96
hardware-opus | 22.49 | 6.92 / 8.29 / 8.88 | 7.08 / 8.75 / 9.88 | 9.54 / 11.54 / 13.5

## [San Francisco](results/postgis-city.json)

Engine | Bytes per point | Nearest | Common | Rare
---|---:|---:|---:|---:
postgis | 165.64 | 2766 / 3123 / 3186 | 2804 / 3153 / 3235 | 28 / 30 / 32
trie-opus | 14.74 | 11.71 / 15.83 / 16.71 | 11.62 / 15.38 / 16.21 | 13.92 / 18.5 / 19.62
curve-opus | 16.0 | 7.25 / 8.92 / 10.54 | 7.12 / 9.08 / 10.79 | 7.42 / 9.46 / 10.67
hardware-opus | 22.54 | 7.29 / 8.58 / 9.29 | 7.17 / 8.83 / 9.79 | 9.5 / 11.25 / 11.92
