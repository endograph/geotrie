# Neon independent verification

Seed 81073, Apple M4, one million points per workload. All 228,000 calls across 19 interleaved classes agreed with the reference, including 190,000 timed calls. The separate ASan and UBSan run passed 17,724 exhaustive comparisons.

| Dataset | Build seconds | Extra bytes per point | Nearest p50 / p99 gain | Common term p50 / p99 gain |
|---|---:|---:|---:|---:|
| Sphere | 10.51 | 106.45 | 4.11× / 3.56× | 1.75× / 3.33× |
| Urban | 14.96 | 117.39 | 3.31× / 1.70× | 3.00× / 1.83× |
| Roads | 5.35 | 105.39 | 2.89× / 1.38× | 2.75× / 2.37× |

The common-term atlas is worth isolating in a hybrid. Rare-term p99 was 0.94–1.09× and off-road p99 was 1,833 ns (1.05×). Absent-term medians were below clock resolution. These are single-run checks. Reserve comparative ranking for the rotating series. Memory stalls remain a hypothesis pending profiling.

Reproduce with `sh arena/gen4/run.sh neon 1000000 81073 roads`, replacing roads with sphere and urban. Run `python3 arena/gen4/score.py arena/gen4/results/neon-*.csv` to score the archived trials.
