# Curve Lab · First round

**Use fixed Hilbert with Neon's lookup tables as the next baseline.** Compiling
Neon with no observations produces a fixed Hilbert leaf. All 1,000,000 input
keys across four 250K fixtures matched the iterative Hilbert implementation
bit for bit. The [fixed-table trial](results/fixed-neon-250000-81073.csv)
encoded in 4.41–4.52 ns per point versus 28.8–29.3 ns for the loop. Adaptive
Neon took 4.44–4.49 ns. The tables account for the encoding gain. Morton
was still faster at 1.33–2.28 ns, with more pages touched in all four
matched 250K workloads.

## Independent verification

Each entry matched all 16,384 held-out disk query results on seed 81073.
The 16 groups combine four synthetic shapes, two query distributions and
two sizes (50K and 250K). Counts below are better / tied / worse against
the paired Hilbert control at p95. Timings are single runs on an M4. Small
differences can be noise, including different timings for identical layouts.

| Entry | Pages | Contiguous runs | Search latency | Compile at 250K | Model at 250K |
|---|---|---|---|---|---|
| [Astra](results/astra.md) | 6/10/0 | 2/14/0 | 5/2/9 | 210–288 ms | 196–340 KB |
| [Opus](results/opus.md) | 7/9/0 | 5/11/0 | 4/3/9 | 4.36–13.74 s | 120–188 KB |
| [Neon](../../curves/neon/README.md) | 1/9/6 | 0/13/3 | 3/0/13 | 5.9–12.4 ms | 33–37 KB |

Neon's standalone tests also passed under ASan and UBSan. All three retain
square cells at even depths. This experiment does not compress addresses
for populated areas. Learned orders can change keys after a rebuild.

Search traverses a common packed tree and does not encode a key at query
time. Page counts represent logical locality. Measure actual reads and upper
tree visits before choosing a storage layout. Opus is worth testing for
static data on slow storage. Keep public address stability separate from
physical record ordering. A follow-up for human addresses should measure
bits required to guarantee a chosen physical accuracy on held-out locations.

## Reproduce

See [method](MISSION.md). Run each entrant at both sizes. The fixed control
checks exact key equality before timing the table encoder.

```sh
sh arena/curves/fixed-neon.sh 250000 81073
for e in astra opus neon; do
    python3 arena/curves/score.py arena/curves/results/$e-*.csv
done
```
