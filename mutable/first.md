# Mutable index measurements

Medians across three seeds. ¹ Whole transaction including commit. Peak includes WAL after writes.

### Changes per commit = 64

| Traffic | Engine | Writes/s | Commit p50 / p99 µs¹ | Search p50 / p99 µs | DB / peak B per point | Tree B per point | Open + query ms |
|---|---|---:|---:|---:|---:|---:|---:|
| local | plain | 140,978 | 257.42 / 3444.21 | — | 16.3 / 58.7 | 0.0 | 2.93 |
| local | rtree | 32,945 | 1146.67 / 6655.62 | 7.33 / 15.71 | 56.6 / 104.7 | 0.0 | 0.37 |
| local | hybrid | 145,008 | 267.17 / 3093.71 | 0.46 / 1.25 | 16.3 / 58.7 | 35.1 | 6.96 |
| cluster | plain | 75,927 | 339.04 / 6665.62 | — | 16.0 / 58.7 | 0.0 | 4.58 |
| cluster | rtree | 9,324 | 1938.17 / 55009.67 | 13.96 / 162.29 | 59.4 / 107.0 | 0.0 | 0.86 |
| cluster | hybrid | 84,908 | 364.29 / 5157.33 | 1.04 / 4.62 | 16.0 / 58.7 | 34.0 | 12.88 |
| jump | plain | 78,252 | 297.46 / 4848.71 | — | 17.1 / 59.9 | 0.0 | 4.20 |
| jump | rtree | 18,929 | 2314.46 / 11194.58 | 8.92 / 57.54 | 60.4 / 108.4 | 0.0 | 0.53 |
| jump | hybrid | 75,000 | 315.92 / 7987.42 | 0.54 / 2.00 | 17.1 / 59.9 | 36.7 | 10.20 |

### Changes per commit = 1

| Traffic | Engine | Writes/s | Commit p50 / p99 µs¹ | Search p50 / p99 µs | DB / peak B per point | Tree B per point | Open + query ms |
|---|---|---:|---:|---:|---:|---:|---:|
| local | plain | 18,325 | 41.79 / 183.12 | — | 16.0 / 57.2 | 0.0 | 2.99 |
| local | rtree | 8,810 | 70.67 / 699.46 | 7.79 / 50.58 | 53.8 / 95.1 | 0.0 | 0.42 |
| local | hybrid | 20,498 | 41.71 / 95.62 | 0.58 / 1.75 | 16.0 / 57.2 | 34.5 | 7.34 |
| cluster | plain | 24,287 | 31.25 / 176.42 | — | 16.0 / 57.2 | 0.0 | 2.53 |
| cluster | rtree | 8,547 | 64.29 / 810.38 | 13.00 / 61.75 | 54.7 / 96.0 | 0.0 | 0.61 |
| cluster | hybrid | 26,657 | 31.67 / 92.88 | 0.88 / 2.04 | 16.0 / 57.2 | 33.1 | 7.96 |
| jump | plain | 16,321 | 33.62 / 93.58 | — | 16.1 / 57.3 | 0.0 | 2.54 |
| jump | rtree | 8,631 | 72.17 / 733.17 | 7.67 / 16.00 | 54.4 / 96.5 | 0.0 | 0.41 |
| jump | hybrid | 23,059 | 32.21 / 66.75 | 0.54 / 1.38 | 16.1 / 57.3 | 34.7 | 7.15 |

### Paired trials

Each ratio exceeds 1 when the hybrid wins. Each pair uses the same seed, traffic and batch size.

| Baseline | Metric | Wins | Min | Median | Max |
|---|---|---:|---:|---:|---:|
| rtree | writes_s | 18/18 | 2.05 | 3.32 | 10.51 |
| rtree | txn_p50_us | 18/18 | 1.64 | 2.87 | 9.56 |
| rtree | txn_p99_us | 18/18 | 1.00 | 4.92 | 27.71 |
| rtree | move_p50_us | 18/18 | 8.43 | 10.60 | 15.79 |
| rtree | insert_p50_us | 18/18 | 5.03 | 5.90 | 10.08 |
| rtree | delete_p50_us | 18/18 | 5.27 | 7.69 | 9.66 |
| rtree | query_p50_us | 18/18 | 10.72 | 15.33 | 20.19 |
| rtree | query_p99_us | 18/18 | 10.92 | 20.74 | 76.84 |
| rtree | disk_Bpp | 18/18 | 3.36 | 3.44 | 3.73 |
| rtree | peak_db_wal_Bpp | 18/18 | 1.66 | 1.76 | 1.85 |
| plain | writes_s | 13/18 | 0.55 | 1.12 | 2.08 |
| plain | txn_p50_us | 7/18 | 0.73 | 0.98 | 1.36 |
| plain | txn_p99_us | 12/18 | 0.43 | 1.10 | 1.96 |
| plain | move_p50_us | 0/18 | 0.54 | 0.74 | 0.88 |
| plain | insert_p50_us | 0/18 | 0.64 | 0.82 | 0.89 |
| plain | delete_p50_us | 0/18 | 0.54 | 0.66 | 0.78 |
| plain | disk_Bpp | 0/18 | 1.00 | 1.00 | 1.00 |
| plain | peak_db_wal_Bpp | 0/18 | 1.00 | 1.00 | 1.00 |
