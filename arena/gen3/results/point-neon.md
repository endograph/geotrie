# Point Neon verification

The shared driver passed both sizes on seed 81073. A fresh optimized test build with arguments `81073 2000` passed 63,904 adversarial queries, including exact and tree fallbacks.

Only 100K sphere passed both speed targets on this run. At 1M the roads median cleared 10×, but p99 reached only 4.88×. The entrant measured 5.99× median on the same roads seed. The timer advances in roughly 42 ns steps, so 84 vs 167 ns doubles the apparent ratio. Control times also varied substantially. Treat this as one observation on a shared host. Repeat in rotation before ranking. The replay mean does not count toward either target.

Reproduce from the repository root.

```sh
for n in 100000 1000000; do
  sh arena/gen3/run.sh point-neon "$n" 81073 > "/tmp/point-neon-$n.csv"
done
python3 arena/gen2/score.py /tmp/point-neon-{100000,1000000}.csv
```
