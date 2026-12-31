# tree-opus

An exact nearby-search tree and a short place code, which share one formula and
nothing else. Rust standard library only, no crates, one memory-mapped file.

```sh
./prepare                                # rustc, about 2 s
python3 -B -m unittest discover tests    # differential tests against the arena oracle
python3 -B ../../arena/judge.py .        # public judge
```

`run` compiles on first use if `prepare` was skipped. After editing, run `prepare`.

## The bet

*Can the encoding itself be the spatial index?* This entry bets that it should
not be. A curve or trie makes one string serve as name, sort key and search
path, and each job pays for the others. Here:

- **The index** cuts latitude or longitude, whichever leaves less perimeter,
  at every step. No key order limits a cut. Token is the last axis: rows in a
  leaf are grouped by token, so a filter reads one slice.
- **The code** is a number naming one circle in a near-hexagonal covering of
  the sphere. Neighbouring codes mean nothing. That freedom lets the shortest
  codes go where people are without lengthening the longest code.

Both rest on `hav(d) = sin²(Δφ/2) + cos φ₁ cos φ₂ sin²(Δλ/2)`. Every term is
non-negative, so bounding each term bounds the distance.

## Did it matter?

`tests/ablate.py` swaps one choice at compile time and keeps the reader and
format. `hilbert` fills leaves along a Hilbert curve over plain lat/lon; a
curve on a better projection may do better. 1M rows, k=10, no filter, mean
work per query and best p50 of five rounds:

| data | leaves, tree | leaves, Hilbert | µs, tree | µs, Hilbert |
|---|--:|--:|--:|--:|
| judge mix | 2.0 | 2.8 | 2.46 | 3.12 |
| uniform sphere | 2.0 | 2.5 | 2.38 | 2.75 |
| 300 metros | 2.0 | 3.9 | 2.17 | 3.04 |

So the freedom saves 19–48% of the rows scanned, but only 13–29% of the kernel
time and under 1% of the bytes. **Through a pipe most of that disappears**
beneath the round trip. Other lessons:

- Exact token-to-leaf lists cut a rare-word query from 32 to 2.8 µs with 5,000
  words, and by about 15% with three words.
- Leaves of 32 rows are up to 14% faster unfiltered and cost 5–13% more bytes. 128
  saves 2–7% of bytes and is 9–13% slower. 64 stayed.
- Cutting only latitude scans 6–37 times more rows.

## Index

A complete 16-way tree with 64-row leaves and no pointers: child *c* of node *i*
is `16i + c`. Each node stores its children's bounds by field, rounded outwards
to 2³² units per turn, so longitude wraps like the integer does. Leaves store
each column as offsets from a base, using short decimals when they reproduce
every double exactly and the raw bits otherwise. Each token has a sorted list of
its leaves, or a bitmap when that is smaller. Lists of up to 64 leaves skip
the tree.

A query visits nodes best first with an f32 kernel, pools candidates, then
computes real distances for the survivors.

### Why the answers are exact

1. A box's bound minimises each term of the formula separately, so it never
   exceeds the distance to any row inside.
2. The f32 kernel has under 1e-6 relative error per sine (tested over 4M
   inputs). Differences are taken in f64 first, so nothing cancels. Limits are
   widened by 2e-5 relative and 1e-14 absolute. I estimate the reference
   formula's own rounding at under 2e-15.
3. Search stops only when the next bound strictly exceeds the limit, so a tie
   can still win on ID.
4. Final order uses the judge's formula, operation for operation, on the
   original doubles. That includes calling libm `pow`: on macOS `pow(x, 2)`
   differs from `x*x` about once in 750 inputs.

"Exact" therefore means equal to that double-precision formula on the same
libm. Points closer together than its rounding may order differently elsewhere.

## Codes

| | 3 m | 100 m | 10 km |
|---|--:|--:|--:|
| Longest code | 7 | 6 | 4 |
| Mean, uniform sphere | 6.97 | 5.62 | 3.59 |
| Mean, near listed cities | 6.07 | 4.77 | 2.73 |
| Mean, judge seed 42 | 6.55 | 4.85 | 2.85 |

**Covering.** The sphere is 180 one-degree strips. In each, rows of radius-*e*
circles sit *e + d* apart with alternate rows shifted half a cell and columns
2√(*e*² − *d*²) apart, where *d* is the gap from strip edge to first row. Every
gap triangle then has circumradius at most *e*. Using the strip's widest
cosine makes the flat distance an upper bound on the true one, up to a 1e-7
correction, inside the 1e-6 taken off *e*. Tests aim at the deepest holes.

**Numbering.** All 10 km cells come first, then 100 m, then 3 m, in
bijective base 94. Length and precision need no header. Within a precision,
tiles near a frozen list of cities come first, then a rough land sketch, then
the rest. The encoder picks the shortest code within the error, then the closest.

The prior is 3,000 bytes, hand-written from general knowledge without a dataset.
It includes San Francisco, where the judge's points cluster, at its rough
population rank. The "near listed cities" row samples the list itself, so it is
a best case, not evidence about real users. A bad prior can only cost length.

**Speaking.** Base 94 is short but awful to read aloud. `encode spoken` and
`decode spoken` write the same numbers in 32 forgiving symbols: at most 9, 7 and
5 characters.

## Costs

Apple M4, 1M rows, 1,000 queries per line. Other jobs were running and moved
some rows by 2x or more, so treat these as diagnostics. **No external engine was
measured and no speedup is claimed.** Kernel time excludes the pipe.

| judge mix | kernel p50 / p95 / p99 µs | pipe p50 / p95 / p99 µs |
|---|--:|--:|
| k=1 | 1.5 / 2.3 / 3.3 | 5 / 7 / 9 |
| k=10 | 2.2 / 3.5 / 4.2 | 8 / 11 / 12 |
| k=10, 80% word | 2.1 / 3.2 / 4.3 | 8 / 10 / 12 |
| k=10, 1% word | 3.0 / 5.5 / 7.1 | 8 / 12 / 14 |
| k=100 in 50 km | 7.7 / 9.4 / 10.9 | 16 / 20 / 21 |
| k=1000 | 56.5 / 61.1 / 65.1 | 72 / 78 / 84 |
| all in 1 km | 477 / 1252 / 1328 | 577 / 1486 / 1556 |

| | |
|---|---|
| Build, 1M rows | about 0.2 s, 45–50 MB peak, up to 8 threads |
| Index, 17-digit doubles | 12.8–15.7 bytes per row, IDs and tokens included |
| Index, 6 decimals, 5k words | 9.1 bytes per row |
| Query process, 1M rows | 1.4 MB private, 18 MB resident after 20,000 worldwide queries (mapped file) |
| Open | about 0.1 ms, warm file cache |
| Codec | about 3–4 µs per line, tables expand to 1.3 MB in under 1 ms |
| Binary | 531 KB, both directions and the index |

## Where it breaks

- **A million rows at one point.** No box can separate them, so nearest-1 opens
  every leaf: 26 ms. The first version took 15.9 s because ties made its
  candidate pool quadratic. A smallest ID per node would fix the rest.
- **Every token unique.** 43 bytes per row, mostly dictionary and directory.
- **Data far from every query.** Bounds loosen with distance. With all rows in
  one city and queries worldwide, k=10 opens a median of 7 leaves, not 2.
- **Unlimited results** cost one real distance per row, on one thread.
- **Static file.** Any change means a rebuild. IDs must fit in 64 bits.
- **Codes have no check symbol.** Many typos are other valid places. A shortened
  code is a different place, not a wider area. Editing the prior breaks every
  published code, which `frozen_edition` guards.
- **Damage.** Size and layout are checked at open, content is not checksummed.
- **Portability.** Tested on arm64 macOS only. It assumes a little-endian Unix.

A fuzz test also caught a box spanning the whole globe: 2³² units wrapped to
zero width and hid its rows. The public judge never triggered it.

## Reproduce

```sh
rustc --edition 2021 -O --test -o bin/unit src/main.rs && bin/unit
FUZZ=8 SEED=1 python3 -B -m unittest tests.test_entry.Search.test_shapes
python3 -B ../../arena/judge.py . --n 1000000 --seed 77    # about a minute
python3 -B tests/bench.py 1000000     # run these three alone
python3 -B tests/ablate.py 1000000
python3 -B tests/worst.py 1000000
```

`./run bench INDEX` takes ordinary query lines and prints nanoseconds, nodes,
leaves, rows, exact distances and results for each.
