# curve-opus

A space-filling curve is a recursive bisection with a rule for which way to
cut and which half to visit first. Morton and Hilbert fix the rule before
seeing any data. This entry generates it.

- **Index.** `build` cuts the places into a curve made for them, 64 to a block.
  With `--workload QUERIES` it can also cut by word, and picks the cuts that
  cost those queries the least.
- **Addresses.** One frozen curve over the Earth visits likely places first.
  A code is a position on it, so likely places get short codes.

Rust, standard library only. No dependencies, no network, one file per index.

```sh
./prepare                                 # rustc; ./run does this if needed
./run build POINTS INDEX [--workload QUERIES | --curve hilbert|morton]
./run query INDEX
./run encode
./run decode
./run stats INDEX QUERIES                 # ns, blocks, box groups, exact, hits
./run shelves                             # code space used per length
```

## What we learned

1M places, in-process kernel, best of 5 repeats per query, Apple M4. k is 1 or
10. Hilbert and Morton order raw latitude/longitude and use the same blocks,
boxes and search code, so only the order differs.

| Plain nearest | Blocks read: generated / Hilbert / Morton | p50 us | p99 us |
|---|---:|---:|---:|
| city (public fixture's mix) | 1.71 / 2.81 / 7.95 | 1.58 / 2.54 / 5.67 | 3.2 / 4.2 / 8.4 |
| sphere (uniform) | 1.71 / 2.24 / 4.17 | 1.21 / 1.75 / 2.75 | 2.5 / 3.3 / 4.7 |
| towns (Zipf towns and words) | 1.64 / 3.31 / 5.39 | 1.25 / 2.29 / 3.58 | 2.5 / 4.1 / 6.2 |
| roads (thin diagonal lines) | 1.21 / 2.40 / 3.08 | 1.04 / 1.79 / 2.38 | 2.0 / 3.5 / 4.8 |

**Adapting to the data works.** 1.3 to 2 times fewer blocks than Hilbert.

**Training on a guessed workload did not.** We trained on synthetic queries
near the places. With plain queries it matched the simple rule "halve the
longer side" within a few percent. Guessing that a fifth of queries carry a word
slowed plain p50 by 38% on towns and sped up filtered p95 by 7%
(roads: 52% and 20%). So the
default is the simple rule, and training needs a workload you supply.

**Training on a real skew does work,** measured on held-out queries, k=10:

| Who is asking (1M places) | Blocks: default / trained | p50 us | p99 us |
|---|---:|---:|---:|
| towns, plain | 1.86 / 1.85 | 1.50 / 1.50 | 2.8 / 2.5 |
| towns, one of 8 common words | 8.63 / 2.46 | 1.58 / 1.12 | 2.7 / 2.2 |
| towns, mid-frequency words | 121 / 87 | 14.8 / 11.4 | 41 / 30 |
| towns, half plain and half mid | 60 / 45 | 2.25 / **3.25** | 35 / 29 |
| city, one of 3 words | 6.06 / 2.60 | 1.50 / 1.58 | 2.9 / 2.9 |

The bold cell is the price: the median asker pays for the tail. The last row
halves the blocks and saves no time.

**Can the encoding itself be the spatial index?** Not here. An address must
never change and a good storage order must follow the data. They share the idea
of a generated curve, not the curve.

## Costs

`tests/perf.py`, 1M places. A smoke run on a desktop, not a phone. Other
entries were being built on the same machine, so tails may be inflated. No external
engine was measured, so there is no speedup claim against one.

| | city | sphere | towns | roads |
|---|---:|---:|---:|---:|
| Build, s | 0.17 | 0.18 | 0.16 | 0.19 |
| Build peak memory, MB | 141 | 144 | 93 | 150 |
| Index, bytes per place | 13.7 | 15.6 | 10.0 | 17.6 |
| Start to first answer, ms | 4.5 | 11.8 | 4.6 | 5.0 |
| Plain round trip p50/p95/p99, us | 9/25/28 | 13/17/20 | 6/22/29 | 6/25/29 |
| Filtered round trip p50/p95/p99, us | 10/25/33 | 12/17/20 | 7/30/48 | 9/34/46 |
| Query peak memory, MB | 17 | 18 | 12 | 20 |

Round trips are mostly pipe and scheduler: the kernel is about 1 us. Bytes
include coordinates, IDs, words and boxes. Query memory counts mapped file pages.

Mean code length, 94 printable symbols:

| | 3 m | 100 m | 10 km |
|---|---:|---:|---:|
| One length for the whole Earth | 7 | 6 | 4 |
| Within 5 km of an atlas city | 5.68 | 3.92 | 1.86 |
| Near 130 towns not in the atlas | 6.65 | 4.88 | 2.88 |
| Uniform over the sphere | 6.98 | 5.73 | 3.73 |

No code is longer than the first row. The decoder needs the atlas, 476 cities
at 6 bytes plus a tile list, under 4 KB. The binary is 563 KB.

## Index

1. **Curve** (`src/curve.rs`). Each cut lands on a multiple of 64 x 16^j, so all
   blocks but the last are full and the 16-way tree over them needs no pointers.
   Each half is entered from the side the curve arrives on.
2. **Training.** Build a draft, run the sample on it, and note how far each query
   had to look. Regenerate. At each step try up to 15 cuts on latitude,
   longitude and word, and take the fewest extra visits per bit of address
   resolved. Extra visits sum exactly to total block visits, and bits sum to a
   constant, so the greedy ratio spends against a fixed bill. Greedy is not
   optimal. The visit test is the same function the search runs.
3. **Blocks** (`src/index.rs`). Coordinates are exact: integers over a power of
   two or ten, whichever is narrower, bit-packed from the block minimum. Places
   in a block are grouped by word, so a filter reads one range.
4. **Search.** Best first by a lower bound on distance, skipping nodes without
   the word. A word with at most 512 places is scanned from a position list.

## Codes

Length picks a shelf of 94^length numbers. The shelf is divided among city
squares and 5 degree tiles, each covered by a square or hexagonal grid
numbered along a generalised Hilbert curve. Shelves 1 to 6 are 95 to 100% full.
City positions, sizes and settled tiles were typed from general knowledge, with
no external dataset. San Francisco is one of the 476, with its ordinary
centre and population, which helps on the public fixture. The last two rows of
the table above are the ones to compare on.

## Why the answers are exact

- **Reference.** Order and radius are decided by the judge's haversine in f64,
  operation by operation, including libm `pow(x, 2)`, which differs from `x * x`
  about once in a thousand.
- **Fast metric.** Blocks are scored with polynomials as h = sin^2(angle / 2),
  within `slack(h)` of the reference. Over a million random, polar and antipodal
  pairs the worst error was 6% of that slack. This is measured, not proved.
- **Pruning.** For a box, each haversine term is taken at its own minimum:
  nearest latitude, nearest longitude around the circle, smallest cosine.
  Boxes are padded by 2 cm and the bound shaved by 1e-5. Search drops only what
  exceeds the kth h by more than twice the slack.
- **Final order.** Sorted by fast h. Any run of neighbours closer than the slack,
  and anything that close to the radius, is redone with the reference.
- **Codes.** Cells are sized in a plane that never understates distance beyond
  a relative 1e-6, with a 2e-6 margin. Geometry uses only + - * / and sqrt, so
  the same code should decode identically on any IEEE machine. Tested on one.

## Where it loses

- **Mid-frequency words.** 512 to 4,000 places in a million means reading around
  100 mostly irrelevant blocks, roughly 5 to 45 us. A separate curve per word would
  fix it for more bytes.
- **Huge answers.** `k=0` over a dense city returns about a millisecond of work.
- **A stale workload.** A trained curve is worse for plain queries than the default.
- **Ties follow the platform's libm.** Built and judged on macOS arm64 only.
  Near ties could order differently if judge and entry used different libms.
- **Codes are short, not friendly.** They mix case and punctuation and have no
  typo check. A human alphabet would cost one or two characters.
- **Codes ignore new cities.** Changing the atlas changes every code, so it needs
  an edition mark. `tests/vectors.txt` guards against doing it by accident.
- **No updates.** Rebuild instead. Damage is detected in the header and length,
  not by a checksum over the data.

## Tests

```sh
sh tests/all.sh                           # everything, in parallel, about 6 s
```

That covers the public judge at 20k places on four seeds, unit tests, and
end-to-end checks against the judge's oracle: clouds a few ulps wide, radii one
ulp either side of a distance, seams, poles, antipodes, 5,000 identical places,
63-bit IDs, bad input and damaged files. Four deliberate breaks (no slack,
`x * x`, an inflated bound, no longitude wrap) were each caught.

Numbers above, with D any scratch directory:

```sh
for s in city sphere towns roads; do
  python3 tests/data.py $s 1000000 7 $D/$s.1000000.p $D/$s.1000000.q &
done; wait
python3 tests/curves.py $D 1000000        # curve comparison
python3 tests/trained.py $D/towns.1000000.p $D
python3 tests/perf.py $D 1000000          # macOS: uses /usr/bin/time -l
```
