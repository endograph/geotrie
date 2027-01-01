# Astra independent verification

Seed 81073 on Apple M4, one million points per shape. All 228,000 calls across 19 interleaved classes agreed with the shared driver, including 190,000 timed calls. The separate ASan and UBSan run passed 54,600 exhaustive comparisons. Clang reported two loop unrolling warnings. Explicit build warming is disabled.

| Dataset | Build seconds | Extra bytes per point | Nearest p50 / p99 gain | Bounded p50 / p99 gain |
|---|---:|---:|---:|---:|
| Sphere | 5.76 | 52.40 | 5.15× / 4.84× | 2.42× / 4.15× |
| Urban | 7.18 | 54.96 | 5.85× / 5.30× | 4.50× / 5.07× |
| Roads | 0.85 | 124.88 | 4.78× / 4.11× | 4.39× / 4.00× |

Off-road p99 was 375 ns (4.55×). Common and local token p99 gains reached 4.00× and 4.20× on synthetic strips. Rare token p99 ranged from 0.90× to 1.12× across shapes. Absent-token medians fell below timer resolution. These are single-host validation runs. Use the rotating series for cross-engine ranking.

```sh
sh gen4/astra/test.sh -O1 -fsanitize=address,undefined -fno-sanitize-recover=all
for shape in roads sphere urban; do
    sh arena/gen4/run.sh astra 1000000 81073 "$shape" > "/tmp/astra-$shape.csv"
    python3 arena/gen4/score.py "/tmp/astra-$shape.csv"
done
```
