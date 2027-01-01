# Generation 2 · exact nearest ten

Paired Apple M4 trials, seed 81073. Each number is the best nanoflann
latency across leaf sizes 8/16/32/64 divided by the entry latency.
Columns show median / p99 speedup. Only Atlas Opus on the 100k sphere
cleared both 10× thresholds. Treat that result as provisional given
42 ns clock ticks, the synthetic workload and one run per implementation.
Build cost is separate. Entries ran at different times. The replay mean
benefits from recently accessed records and does not decide the target.
See [methodology](MISSION.md) and [Atlas costs](../../gen2/atlas-opus/README.md).

## 100,000 points

Entry | Sphere | Urban | Roads
---|---:|---:|---:
[atlas-opus](results/atlas-opus-100000.csv) | 16.86× / 14.88× | 19.83× / 7.99× | 10.93× / 8.93×
[curve-astra](results/curve-astra-100000.csv) | 3.61× / 1.18× | 4.99× / 1.18× | 5.46× / 0.68×
[graph-neon](results/graph-neon-100000.csv) | 2.42× / 1.94× | 2.85× / 0.97× | 2.75× / 0.55×
[simd-neon](results/simd-neon-100000.csv) | 2.58× / 1.89× | 2.62× / 1.09× | 2.60× / 1.83×
[tree-astra](results/tree-astra-100000.csv) | 1.33× / 1.43× | 1.50× / 1.26× | 1.22× / 1.06×
[wildcard-opus](results/wildcard-opus-100000.csv) | 7.94× / 4.67× | 6.34× / 4.71× | 11.90× / 4.00×

## 1,000,000 points

Entry | Sphere | Urban | Roads
---|---:|---:|---:
[atlas-opus](results/atlas-opus-1000000.csv) | 8.78× / 8.99× | 9.48× / 8.26× | 11.55× / 5.28×
[curve-astra](results/curve-astra-1000000.csv) | 3.67× / 1.36× | 4.11× / 1.49× | 3.84× / 0.69×
[graph-neon](results/graph-neon-1000000.csv) | 2.92× / 2.48× | 3.15× / 2.09× | 2.67× / 0.81×
[simd-neon](results/simd-neon-1000000.csv) | 3.33× / 2.03× | 2.47× / 1.04× | 2.00× / 1.35×
[tree-astra](results/tree-astra-1000000.csv) | 1.50× / 1.24× | 1.60× / 1.53× | 1.62× / 1.48×
[wildcard-opus](results/wildcard-opus-1000000.csv) | 8.48× / 6.78× | 7.21× / 7.98× | 5.74× / 1.37×
