# Generation 4 · Exact nearby search

**Opus cleared 10× at both percentiles on 1M urban points. The broader goal is open.** That was the only passing nearest-ten case in the [27-trial series](results-81073/series.md). Its 167 ns median and 334 ns p99 were 10.98× and 10.85× faster than the best paired nanoflann control. Opus's earlier seeds missed urban p99, so repeatability remains open.

## What to keep

- [Opus](../../gen4/opus/README.md) stores short candidate lists together, duplicating points to reduce scattered reads. It had the fastest nearest-ten median on all three 1M shapes. At 10M, it still led the sphere median (292 ns) and common-term p99 on sphere and urban (1,208 and 1,542 ns).
- [Astra](../../gen4/astra/README.md) had the lowest nearest-ten p99 on all six 3M and 10M workloads. At 10M it used about 53 extra bytes per point on sphere and urban versus 112 for Opus. Its adaptive road windows cost 125 bytes per point, but built in 12.5 seconds for 10M road points.
- [Neon](../../gen4/neon/README.md) built fastest on 10M sphere and urban. Its per-token trees merit testing separately on selective queries. No design consistently beat the per-token nanoflann reference for rare terms.

## Interpretation

All 27 trials finished the driver checks. Across three engines, three sizes and 19 workload classes per size, the entries returned 2,052,000 checked answers, including 1,710,000 timed calls. The driver compares with a reference and samples exhaustive scans. It also tests adversarial ties and boundaries. These checks are empirical.

Synthetic spherical point data, top ten only, optional inclusive radius and one exact token. No explicit build warming. The controls include a global tree and a tree per token. Each trial uses four leaf sizes with the best time per metric. Each entry has its own control timings, so compare raw latencies across entries. On this shared M4, the clock ticks in roughly 42 ns steps. One seed per fixture cannot establish stable tail percentiles.

Neon's 10M road nearest p99 fell from 17,833 ns to 5,250 ns on a [separate repeat](results/neon-roads-10000000-81073-repeat.csv), still slower than its control. The original remains in the series. A separate Opus ASan and UBSan rerun passed 305,102 oracle queries on small indexes.

## Next experiment

Start with Astra's bounded tree as the fallback. Add Opus's contiguous candidate records where they reduce median latency, with a separate budget for common terms. Count fallback events and candidate-list lengths against p99 on repeated independent seeds. Include a real street network before generalizing results from synthetic parallel roads.

Reproduce on Apple arm64 using a fresh output directory ending in the seed.

```sh
sh arena/gen4/series.sh arena/gen4/repeat-81073 81073
python3 arena/gen4/report.py arena/gen4/repeat-81073
sh gen4/opus/test.sh san 81073
```
