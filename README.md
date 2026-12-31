# geotrie2

Short codes where people are. Exact nearby search in one file.

Imagine sending a friend a short code for a station entrance. Their phone can
decode it offline, find the nearest ten coffee shops, and explain why it stopped
searching. A new station across town can change tomorrow's search index without
changing the meaning of the code you sent today.

This is a research repo. The first two experiments run on stock Python 3.10+.

```sh
python3 -m unittest
python3 nearby.py
python3 atlas.py
```

[Design notes](DESIGN.md) compare Neon and Opus and describe what to build next.
The [original geotrie](https://github.com/rt2zz/geotrie) used lexicographic order
in LevelDB for spatial lookup. Here the public code, storage order and query
plan can evolve independently. There is no compatibility target.

## What the experiments say

**Nearby.** For 20,000 synthetic points and 50 origins, find the nearest 10.
80% of draws come from a single city cluster, the rest from a uniform sphere.
Two independent-of-location tag assignments stand in for normalized tokens.
The common tag matches 4,946 points and the rare one matches 40.
All 600 ranked result lists matched exhaustive search under the same
floating-point metric. The tests also exercise ties, poles, the date line,
missing terms and fewer than ten results.

Median leaf rows inspected, including rejected rows, or posting entries scanned

| Plan | No filter | Common | Rare |
|---|---:|---:|---:|
| Spatial tree, filter at leaf | 79.5 | 157 | 5,663.5 |
| Skip branches by exact token mask | 79.5 | 157 | 429 |
| Separate spatial tree per term | 79.5 | 77 | 40 |
| Scan lists of ≤128 matches, else use masks | 79.5 | 157 | 40 |

The per-term trees hold 4,986 extra row references plus nodes, alongside
the postings. The script counts node visits separately. A row in a contiguous
list may cost much less than a random read. **These counts measure work,
not latency.** No PostGIS or geotrie speedup has been measured.

**Codes.** Take a synthetic 44-bit address. Replace its 16-bit head with
a compressed prefix and keep the 28-bit tail intact. Charge five bits per
address for a dictionary edition. Compare a 32-entry shortcut table with
a recursively weight-balanced alphabetic code that preserves sort order.
Both books are checked for prefix freedom over all 65,536 heads.

| Mean base32 symbols, rounded up per address | Fixed | Shortcuts | Alphabetic |
|---|---:|---:|---:|
| Held-out draws, same hotspots | 9 | 8.40 | 8.44 |
| Hotspots moved | 9 | 10.00 | 10.16 |
| Uniform | 9 | 10.00 | 10.19 |

The training set has 100,000 draws, 80% concentrated in 32 adjacent heads.
The shifted case moves that 80% to a disjoint group. This is an optimistic
compression test on ordered integers. It omits framing, checks, dictionary
storage and actual geometry. Even here neither scheme saves a full character
on average. Try shared context before standardizing an atlas.
