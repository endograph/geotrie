# Earth · nearby search for real places

This is GeoTrie2, the flagship. Given a place on Earth, find the nearest ten, or the
nearest ten coffee shops, exactly, from one offline file. Everything here may
assume points on a sphere. That assumption is the advantage, so use it.

## Target

**10× the fastest tuned nanoflann at both p50 and p99**, unfiltered nearest ten at
1M points, on sphere, urban and roads, for three independent seeds. Generation 4
did this in one of 27 trials ([results](../arena/gen4/RESULTS.md)).

Also hold: exact answers, at most 128 extra bytes per point, and at most 30 s of
build per million. No answer caching, batching or cache warming during the build.
Measure with `earth/trial.sh`, the Generation 4 driver, which times single calls.
`earth/run.sh` only compares trees.

**Where it stands.** [Cell lists over the core tree](README.md) work and are exact. At
1M places, three seeds, single calls ([raw](results/trials)), speedup over nanoflann:

| | Nearest p50 | Nearest p99 | Bytes per place | Build |
|---|---:|---:|---:|---:|
| Sphere | 7.4–10.2× | 4.3–8.1× | 106 | 9 s |
| Urban | 8.4–10.2× | 2.7–7.9× | 111 | 14–15 s |
| Roads | 6.2–7.2× | 5.0–5.6× | 105 | 25–27 s |
| Beside roads | 7.0–8.2× | 3.9–4.2× | | |

No trial reached 10× at both. Generation 4 did no better in the same conditions, and
beside roads it managed 1.2–1.5× at p99. The low urban and sphere p99s are probably host noise:
the same index gave 8.6–9.6× on urban in an earlier series (`first-*`, before
close calls got faster, with its own outlier of 3.1× on the sphere). Times move in
steps of 42 ns, and the median sits at 167.

On roads, records answer 99% of searches from places and 95% from beside the road.
Close calls are nearly all the rest. Only 0.01% there fell to the tree
([one seed](results/paths-roads-1m-42.csv)), so a better fallback would not help.

**On real data**, Tokyo from OpenStreetMap, three query seeds, against the best of four
nanoflann leaf sizes ([places](results/real-tokyo-places.csv),
[streets](results/real-tokyo-streets.csv), `real.sh`):

| | 115,088 places, p50 | p99 | 1,016,439 street points, p50 | p99 |
|---|---:|---:|---:|---:|
| Near a street | 7.3–10.0× | 5.1–5.9× | 8.0–8.2× | 5.4–7.3× |
| Near a place | 5.5–9.4× | 4.4–5.6× | 8.2–8.5× | 5.6–7.9× |
| Anywhere in the map | 7.7–10.4× | 2.0–2.3× | 8.2× | 2.1–2.7× |
| One common label | 1.4–1.5× | 1.6–1.8× | 7.2–7.5× | 5.6–7.2× |
| The label of a random point | 1.7–1.9× | 1.9–2.2× | 5.7–5.8× | 1.9–2.5× |
| Bytes per point | 109 | | 126 | |
| Build | 4.8 s | | **37.6 s**, over the limit | |

- A later run with seed 45 under more load agreed, give or take: near a place 5.0× at p50,
  streets up to 9.2× at p99. Its rows are not in the files.
- The synthetic roads were a fair stand-in, a little harder than real streets.
- **Labels are the weak spot.** Only restaurants, 12.5% of places, are common enough for
  cells. Cafes (the common label above) are 3.6%, so they use the tree. On streets the
  common label is `highway=residential`, which has cells.
- "Anywhere" has a slow tail because 16–20% of it has no record. In builds without labels
  nearly all of that was over 500 m from any data: Tokyo Bay, and beyond the extract's edge.
- Street cells for three common labels push the build past 30 s. Without real data this
  was not visible, since the official trials have no labels.

The core tree alone matches the Generation 4 tree: 0.99× the time at
[1M](results/tree-1m.csv), 1.01× at [10M](results/tree-10m.csv), with one exception,
radius search on the 10M sphere, 8% slower at p50.

## Owned here

- Latitude and longitude, poles, the date line, surface distance
- Precomputed cell lists on the sphere
- Printable addresses
- Real place and street data, with pinned versions and licences

The box tree and label filters are in [core](../core/README.md). Follow its rules to
change or fork them.

## Next, in order

1. **Labels below an eighth of places**, 1.4–2.1× at p50 on Tokyo's places. "Nearest ten
   coffee shops" is the query this project exists for, and it has no cells.
2. **Build time with labels**, 38 s per million on Tokyo's streets against a limit of 30.
3. **The median.** 167 ns is mostly one trip to memory. Look for smaller records or
   fewer lines, and use a timer finer than 42 ns steps to see small gains.
4. **3M and 10M** with cells. Untested here. Generation 4 Astra had the best tails there.
5. **Ellipsoid.** Measure how often the nearest ten change under WGS84 before
   deciding whether to support it.

Report losses, seeds, host load, and what was not tested.
