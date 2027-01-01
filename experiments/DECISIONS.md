# Experiments that did not go in

What was tried, what it measured, and why main does not use it. All on one Apple M4,
a shared host, December 31 2026 and January 1 2027. Code and raw results for the first two stay on local
branches, at the commits named here.

| Question | Decision |
|---|---|
| [Can a searched curve beat Hilbert?](#a-searched-curve-instead-of-hilbert) | No. Keep Hilbert |
| [Can population shorten an address?](#population-weighted-address-prefixes) | No. Keep uniform addresses |
| [Is Blood faster than C++ on the search kernel?](#blood-for-the-search-kernel) | No. Keep C++ |
| [Would Blood help the storage runtime?](#blood-for-the-storage-runtime) | Not as its language. Its crash simulator found a bug |

## A searched curve instead of Hilbert

**Question.** Hilbert visits the four quadrants of every square in a fixed order. If each
square picks its own order to suit the data, do radius searches read fewer pages?

**Result.** Slightly fewer pages, but no faster. Four synthetic regions, three seeds,
three radii, 65,536 points each, orders chosen without seeing the test regions.

| Order | Pages | Contiguous runs | Mean time, paired | Build |
|---|---:|---:|---:|---:|
| Morton | 40.198 | 6.124 | 1.405× | 3.70 ms |
| Hilbert | 36.615 | 4.103 | 1 | 5.54 ms |
| Searched | 36.215 | 4.053 | 1.038× | 53.06 ms |

Pages improved in all 36 groups, by 1.09% on average, for 9.6× the build time. Timing was
noisy in 17 of 36 groups. Without those the searched order is still 1.033×. All 9,216
distinct queries matched a full scan.

**Decision.** Keep Hilbert. A 1% saving in pages cannot pay for that build, and the order
would depend on the data, so it could never serve as a public key.

**Reopen if** reads become expensive, such as static road data fetched over a network.
Roads saved the most, 3.5% of pages and 5.8% of runs. Physical I/O was not measured.

Code: `experiments/curves-research` at `676249d`, branch
`t3/curve-discovery-can-we-beat-hilbert`.

## Population-weighted address prefixes

**Question.** Give busy regions shorter prefixes, from an atlas frozen at release. Do
addresses get shorter where people are?

**Result.** Only near places the atlas was trained on, and only against an address that
already carries a version. GeoNames settlements weighted by population, 3 m precision.
The uniform address is 51 bits, 11 characters.

| Held out | Weighted bits | Characters | Share that got longer |
|---|---:|---:|---:|
| Quarter-degree tiles | 48.175 | 10.037 | 6.3% |
| Whole countries | 51.433 | 10.843 | 86.9% |
| Anywhere on the sphere | 51.645 | 10.903 | 85.7% |

The best case saves 2.83 bits. The atlas needs three version bits, and a uniform address
without them is 48 bits, 10 characters. So the saving is gone before it starts.

**Decision.** Keep uniform addresses. An atlas is also 11 KB that must ship, unchanged,
forever. This answers step 3 of [DESIGN.md](../DESIGN.md), which asked for a full
character without lengthening codes elsewhere.

**Reopen if** addresses need a version field for another reason. Then test on real trips.
Settlement populations are not where people ask for directions.

Code: `experiments/human-research` at `e6289e5`, branch
`t3/human-geography-shorter-codes-where`.

## Blood for the search kernel

**Question.** Step 4 of [DESIGN.md](../DESIGN.md): port the winning kernel to
[Blood](https://blood-lang.org/) and compare, native and wasm.

**Result.** The same answers, a little slower. 1M points, six shapes, Blood 0.0.30.

| Blood against C++ | Mean time | Code size, gzipped |
|---|---:|---:|
| Native | 1.08× | 47 KB against 10 KB |
| Native, C++ without prefetch | 0.98× | |
| Wasm | 1.05× | 8.4 KB against 7.0 KB |
| Wasm, built for size | 1.02× | 5.6 KB against 5.5 KB |

**Decision.** Keep C++. Most of the native gap is prefetch, which Blood lacks. C++ already
compiles to wasm, so a browser search does not need the port either.

**Reopen if** Blood gains prefetch, or the project starts to read index files from
strangers. Blood checks every array access. Corrupted files were not tested.

Code, rerun script and raw results: [blood](blood/README.md). Nothing else uses it.

## Blood for the storage runtime

**Question.** Would the native store in [paged](../paged/NATIVE.md) gain from Blood, in speed or
in safety?

**Result.** Not in speed. Of 0.26 s for 384,000 durable moves, 0.10 s is our own code, and the
kernel port was no faster. In safety, yes: a small model of the commit protocol, run
through Blood's simulated power cuts, showed that a torn journal tail made the store
refuse to open. It reproduced in the C++ and is fixed there, with a regression test.

**Decision.** Keep C++. Keep the model as a check to rerun when the commit protocol changes.
It is not part of any test suite. It covers one layout and no threads, and it cannot see a lost
directory or some skipped directory syncs.

**Reopen if** the commit protocol is redesigned, or Blood can run its simulated disk under
C++ code. Then the real store could be tested instead of a model.

Code and rerun script: [blood/crash](blood/README.md#the-storage-runtime).
