# Generation 3 · Six exact search experiments

All six entries passed the shared correctness gates. **Point Opus is the leading 1M prototype. The full 10× goal remains open.** Region Opus led batch query speed on the shared region fixture. Region Neon built the smallest file fastest.

## Exact nearest ten

[Point Opus](../../gen3/point-opus/README.md) stores four nearby points per row. Overlapping cells reference runs of those rows instead of copying coordinates into each candidate list. When quantized distances cannot establish rank, the engine refines with the original doubles. The frequently accessed data at 1M is roughly 12–13 MB. Total extra storage is about 21–23 bytes per point for sphere and urban and 88 for roads, plus the retained 32-byte input per point.

Median of five [entrant runs](../../gen3/point-opus/results) at 1M with explicit warming. Each speedup divides the fastest nanoflann time among four leaf sizes by the entry time for the same percentile and seed.

| Workload | p50 | p99 | Both ≥10× |
|---|---:|---:|---:|
| Sphere | 17.36× | 16.82× | 4/5 |
| Urban | 13.34× | 12.50× | 3/5 |
| Synthetic roads | 12.54× | 7.00× | 0/5 |

Build warming reads the working set 48 times on these fixtures. It uses no query data and counts toward build cost. Both variants still receive 2,000 untimed queries followed by 10,000 individually timed queries. The replay mean is excluded. The M4 clock advances in roughly 42 ns steps. Host activity and timer granularity make small differences unreliable.

Independent runs, seed 81073. Each pair is p50 / p99 speedup.

| Workload | [100K default](results/point-opus-100000.csv) | [1M default](results/point-opus-1000000.csv) | [1M without sweeps](results/point-opus-no-warm-1000000.csv) |
|---|---:|---:|---:|
| Sphere | 15.88 / 14.38 | 17.36 / 10.50 | 8.23 / 6.01 |
| Urban | 19.83 / 16.86 | 17.86 / 10.66 | 9.23 / 5.81 |
| Roads | 11.90 / 8.93 | 12.05 / 6.17 | 5.99 / 3.80 |

The 1M default builds took 5.4–12.8 seconds. This is a static index. Warming changed first-pass results markedly. Separate runs cannot isolate hardware effects. In the entrant's [3M comparison](../../gen3/point-opus/results/paired-3m.txt), Generation 2 Atlas was faster on both tested shapes.

[Point Neon](results/point-neon.md) demonstrated smaller 20-bit candidate records. [Point Astra](results/point-astra.md) built a specialized index for parallel strips in 0.48 seconds at 1M. Their timing runs had different host loads, especially Astra's. Avoid ranking by single-run ratios across entries.

## Regions and shared addresses

All three engines matched the exact oracle on the [shared 100K fixture](results/regions.md). [Six timed batches](results/regions.csv) of 104 windows each included startup and output. Region Opus led at 21.48 ms using precomputed cell facts. Region Neon's packed bounding hierarchy took 31.43 ms and built a 9.81 MB file in 53 ms. Region Astra took 63.42 ms using Morton covers. These are Cartesian window intersections. The nanoflann target applies only to points.

The [shared address experiment](../../gen3/point-opus/share.h) passed a fresh ASan/UBSan run against scans with 104,786 box containments and 104,271 points in windows. General polygon and trajectory integration remains open.

## Next experiment

Keep one address interface and let the engine choose its physical index. Test shared rows against Atlas at 1M, 3M and 10M with alternating indexes, sustained independent queries, and near-road misses. Measure explicit warming separately. Then compare region cell facts and packed bounds on the same long coastlines and intersecting roads. Add variable radius and term filters with their own exact controls before claiming a general nearby-search win.

```sh
sh arena/gen3/run.sh point-opus 1000000 81073
sh arena/gen3/run.sh point-opus 1000000 81073 no-warm
python3 arena/gen2/score.py arena/gen3/results/point-opus-*.csv
python3 -B arena/gen3/compare_regions.py
```
