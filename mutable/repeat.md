# Mutable index measurements

Medians across three seeds. ¹ Whole transaction including commit. Peak includes WAL after writes.

### Changes per commit = 64

| Traffic | Engine | Writes/s | Commit p50 / p99 µs¹ | Search p50 / p99 µs | DB / peak B per point | Tree B per point | Open + query ms |
|---|---|---:|---:|---:|---:|---:|---:|
| local | plain | 141,281 | 256.42 / 3173.79 | — | 16.3 / 58.7 | 0.0 | 5.17 |
| local | rtree | 32,292 | 1151.29 / 7058.25 | 7.38 / 20.88 | 56.6 / 104.7 | 0.0 | 0.41 |
| local | hybrid | 142,946 | 260.92 / 3016.08 | 0.50 / 1.71 | 16.3 / 58.7 | 35.1 | 6.99 |
| cluster | plain | 129,166 | 266.29 / 3734.58 | — | 16.0 / 58.7 | 0.0 | 3.10 |
| cluster | rtree | 18,656 | 1367.83 / 15905.21 | 12.58 / 43.25 | 59.4 / 107.0 | 0.0 | 0.51 |
| cluster | hybrid | 123,379 | 272.46 / 3490.33 | 0.71 / 1.88 | 16.0 / 58.7 | 34.0 | 7.53 |
| jump | plain | 122,293 | 272.58 / 3611.08 | — | 17.1 / 59.9 | 0.0 | 2.94 |
| jump | rtree | 7,623 | 1805.21 / 229858.12 | 7.83 / 38.42 | 60.4 / 108.4 | 0.0 | 0.63 |
| jump | hybrid | 126,735 | 275.00 / 4767.67 | 0.46 / 1.67 | 17.1 / 59.9 | 36.7 | 7.20 |

### Changes per commit = 1

| Traffic | Engine | Writes/s | Commit p50 / p99 µs¹ | Search p50 / p99 µs | DB / peak B per point | Tree B per point | Open + query ms |
|---|---|---:|---:|---:|---:|---:|---:|
| local | plain | 6,491 | 34.96 / 141.54 | — | 16.0 / 57.2 | 0.0 | 2.66 |
| local | rtree | 8,006 | 60.83 / 855.42 | 7.62 / 19.46 | 53.8 / 95.1 | 0.0 | 0.68 |
| local | hybrid | 22,306 | 34.12 / 83.62 | 0.54 / 1.46 | 16.0 / 57.2 | 34.5 | 7.57 |
| cluster | plain | 23,121 | 36.54 / 116.21 | — | 16.0 / 57.2 | 0.0 | 2.50 |
| cluster | rtree | 3,086 | 65.92 / 678.04 | 12.92 / 52.92 | 54.7 / 96.0 | 0.0 | 0.65 |
| cluster | hybrid | 24,028 | 34.96 / 92.21 | 0.75 / 1.71 | 16.0 / 57.2 | 33.1 | 8.09 |
| jump | plain | 23,115 | 36.33 / 87.83 | — | 16.1 / 57.3 | 0.0 | 2.60 |
| jump | rtree | 2,572 | 70.54 / 7479.17 | 7.79 / 16.92 | 54.4 / 96.5 | 0.0 | 0.47 |
| jump | hybrid | 17,247 | 46.21 / 168.33 | 0.67 / 1.75 | 16.1 / 57.3 | 34.7 | 7.34 |

### Paired trials

Each ratio exceeds 1 when the hybrid wins. Each pair uses the same seed, traffic and batch size.

| Baseline | Metric | Wins | Min | Median | Max |
|---|---|---:|---:|---:|---:|
| rtree | writes_s | 16/18 | 0.34 | 7.13 | 19.03 |
| rtree | txn_p50_us | 18/18 | 1.39 | 3.35 | 7.38 |
| rtree | txn_p99_us | 17/18 | 0.09 | 7.40 | 86.92 |
| rtree | move_p50_us | 18/18 | 8.90 | 11.56 | 15.84 |
| rtree | insert_p50_us | 18/18 | 4.55 | 6.06 | 7.61 |
| rtree | delete_p50_us | 18/18 | 6.53 | 7.76 | 11.46 |
| rtree | query_p50_us | 18/18 | 11.26 | 15.38 | 26.83 |
| rtree | query_p99_us | 18/18 | 8.64 | 18.96 | 46.12 |
| rtree | disk_Bpp | 18/18 | 3.36 | 3.44 | 3.73 |
| rtree | peak_db_wal_Bpp | 18/18 | 1.66 | 1.76 | 1.85 |
| plain | writes_s | 11/18 | 0.11 | 1.02 | 6.22 |
| plain | txn_p50_us | 9/18 | 0.68 | 1.01 | 1.33 |
| plain | txn_p99_us | 12/18 | 0.01 | 1.09 | 78.33 |
| plain | move_p50_us | 0/18 | 0.65 | 0.80 | 1.00 |
| plain | insert_p50_us | 0/18 | 0.75 | 0.83 | 1.00 |
| plain | delete_p50_us | 0/18 | 0.52 | 0.68 | 0.92 |
| plain | disk_Bpp | 0/18 | 1.00 | 1.00 | 1.00 |
| plain | peak_db_wal_Bpp | 0/18 | 1.00 | 1.00 | 1.00 |
