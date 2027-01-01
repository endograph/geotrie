# Generation 4 · Rotating series

Seed 81073. Single-run speedups use the fastest nanoflann leaf size per percentile. Each result covers 10,000 timed searches after 2,000 untimed calls. Missing terms are omitted because medians can fall below timer resolution. A dash means unavailable. Build time and extra bytes cover the whole index.

## 1,000,000 points

Nearest-ten speedups and index cost. Both percentiles must reach 10×.

| Shape | Engine | Build s | Extra B/pt | p50 ns | p99 ns | p50 gain | p99 gain | Goal |
|---|---|---:|---:|---:|---:|---:|---:|---|
| sphere | astra | 6.28 | 52.4 | 292 | 625 | 6.14× | 6.40× | no |
| sphere | neon | 10.99 | 106.4 | 500 | 1333 | 3.08× | 2.09× | no |
| sphere | opus | 9.82 | 111.4 | 167 | 334 | 9.48× | 8.23× | no |
| urban | astra | 9.13 | 55.0 | 375 | 666 | 5.44× | 8.32× | no |
| urban | neon | 15.51 | 117.4 | 584 | 2041 | 3.00× | 1.49× | no |
| urban | opus | 15.17 | 116.5 | 167 | 334 | 10.98× | 10.85× | yes |
| roads | astra | 1.08 | 124.9 | 250 | 375 | 4.33× | 4.55× | no |
| roads | neon | 6.07 | 105.4 | 500 | 1458 | 2.25× | 1.20× | no |
| roads | opus | 22.75 | 101.3 | 167 | 458 | 6.49× | 3.82× | no |

Additional p99 speedups. Term searches include a radius limit.

| Shape | Engine | Radius | Common | Local | Rare | Off-road |
|---|---|---:|---:|---:|---:|---:|
| sphere | astra | 5.33× | 1.58× | 1.51× | 1.30× | – |
| sphere | neon | 1.78× | 1.64× | 0.76× | 0.70× | – |
| sphere | opus | 7.11× | 7.42× | 2.14× | 1.87× | – |
| urban | astra | 8.01× | 2.18× | 2.32× | 1.72× | – |
| urban | neon | 1.46× | 1.56× | 1.39× | 0.89× | – |
| urban | opus | 9.86× | 9.23× | 3.04× | 1.33× | – |
| roads | astra | 3.90× | 3.90× | 3.75× | 0.94× | 4.40× |
| roads | neon | 1.27× | 1.60× | 1.14× | 0.84× | 0.80× |
| roads | opus | 3.72× | 2.35× | 1.27× | 1.67× | 1.12× |

## 3,000,000 points

Nearest-ten speedups and index cost. Both percentiles must reach 10×.

| Shape | Engine | Build s | Extra B/pt | p50 ns | p99 ns | p50 gain | p99 gain | Goal |
|---|---|---:|---:|---:|---:|---:|---:|---|
| sphere | astra | 20.12 | 52.5 | 417 | 667 | 4.10× | 4.56× | no |
| sphere | neon | 33.90 | 101.9 | 791 | 6375 | 2.53× | 0.59× | no |
| sphere | opus | 36.39 | 114.1 | 167 | 959 | 10.98× | 3.69× | no |
| urban | astra | 26.12 | 53.9 | 459 | 1042 | 4.54× | 3.64× | no |
| urban | neon | 32.22 | 107.1 | 1250 | 7292 | 1.63× | 0.50× | no |
| urban | opus | 41.92 | 113.6 | 208 | 1250 | 10.41× | 2.93× | no |
| roads | astra | 5.32 | 124.5 | 291 | 1375 | 5.01× | 1.70× | no |
| roads | neon | 13.02 | 100.0 | 667 | 2083 | 2.00× | 1.02× | no |
| roads | opus | 63.56 | 100.0 | 375 | 5209 | 4.33× | 0.50× | no |

Additional p99 speedups. Term searches include a radius limit.

| Shape | Engine | Radius | Common | Local | Rare | Off-road |
|---|---|---:|---:|---:|---:|---:|
| sphere | astra | 4.00× | 1.16× | 1.23× | 1.05× | – |
| sphere | neon | 0.52× | 1.81× | 0.46× | 0.51× | – |
| sphere | opus | 3.52× | 7.99× | 1.52× | 1.32× | – |
| urban | astra | 3.64× | 1.11× | 1.08× | 0.57× | – |
| urban | neon | 0.52× | 0.49× | 0.51× | 0.72× | – |
| urban | opus | 2.90× | 8.89× | 2.72× | 1.57× | – |
| roads | astra | 1.64× | 4.42× | 4.92× | 1.12× | 1.56× |
| roads | neon | 1.07× | 1.43× | 1.14× | 0.74× | 1.03× |
| roads | opus | 0.45× | 2.00× | 0.43× | 0.41× | 0.29× |

## 10,000,000 points

Nearest-ten speedups and index cost. Both percentiles must reach 10×.

| Shape | Engine | Build s | Extra B/pt | p50 ns | p99 ns | p50 gain | p99 gain | Goal |
|---|---|---:|---:|---:|---:|---:|---:|---|
| sphere | astra | 76.30 | 52.7 | 542 | 1166 | 3.69× | 3.00× | no |
| sphere | neon | 53.19 | 94.7 | 1916 | 3042 | 1.04× | 1.16× | no |
| sphere | opus | 118.51 | 112.2 | 292 | 1750 | 8.13× | 2.83× | no |
| urban | astra | 78.86 | 53.0 | 500 | 1209 | 4.58× | 3.34× | no |
| urban | neon | 40.55 | 99.9 | 1917 | 3125 | 1.17× | 1.28× | no |
| urban | opus | 123.71 | 112.4 | 542 | 1791 | 3.92× | 2.02× | no |
| roads | astra | 12.53 | 124.8 | 333 | 2209 | 4.88× | 1.11× | no |
| roads | neon | 29.71 | 97.6 | 2667 | 17833 | 0.56× | 0.13× | no |
| roads | opus | 173.20 | 107.5 | 541 | 3542 | 2.93× | 0.67× | no |

Additional p99 speedups. Term searches include a radius limit.

| Shape | Engine | Radius | Common | Local | Rare | Off-road |
|---|---|---:|---:|---:|---:|---:|
| sphere | astra | 2.72× | 0.72× | 0.33× | 0.26× | – |
| sphere | neon | 1.15× | 1.14× | 1.50× | 1.26× | – |
| sphere | opus | 2.54× | 3.38× | 0.72× | 0.51× | – |
| urban | astra | 3.27× | 1.42× | 0.59× | 0.35× | – |
| urban | neon | 1.35× | 1.30× | 1.28× | 0.73× | – |
| urban | opus | 2.00× | 2.19× | 1.33× | 0.52× | – |
| roads | astra | 1.18× | 1.34× | 1.03× | 1.06× | 1.50× |
| roads | neon | 0.14× | 0.14× | 0.18× | 0.16× | 0.17× |
| roads | opus | 0.72× | 0.79× | 0.24× | 0.25× | 0.29× |
