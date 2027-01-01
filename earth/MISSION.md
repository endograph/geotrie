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

1. **Real data.** Every result so far is synthetic. Add one real street network and one
   set of real places before tuning further, above all for roads.
2. **The median.** 167 ns is mostly one trip to memory. Look for smaller records or
   fewer lines, and use a timer finer than 42 ns steps to see small gains.
3. **Local and rare labels**, 1.2–2.8× at p99. They have no cells and use small trees.
4. **3M and 10M** with cells. Untested here. Generation 4 Astra had the best tails there.
5. **Ellipsoid.** Measure how often the nearest ten change under WGS84 before
   deciding whether to support it.

Report losses, seeds, host load, and what was not tested.
