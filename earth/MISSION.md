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
| Sphere | 8.8–9.5× | 4.4–8.7× | 126 | 14–15 s |
| Urban | 8.8–10.2× | 3.1–3.6× | 126 | 21–22 s |
| Roads | 6.5–7.0× | 4.3–4.7× | 124–125 | 15–16 s |
| Beside roads | 7.5–8.0× | 3.7–4.0× | | |

No trial reached 10× at both. Runs were kept only if the host load was under 7 before
and after. Generation 4 did no better, and beside roads it managed 1.2–1.5× at p99.
Times move in steps of 42 ns, and the median sits at 167.

**Urban p99 is a cold start.** All three trials gave 792–1125 ns. In one alternating
comparison of this index with the one before it, both gave 333–375 ns once warm, and
both were slow in the first round after the build, 1041 and 791 ns. The trial times only
early calls. That is fair to count, and the cause is not known.

On roads, records answer 99% of searches from places and 95% from beside the road. Close
calls are the rest, and none fell to the tree ([one seed](results/paths-roads-1m-42.csv)).
An earlier version of this page said the same of a build whose default settings in fact
sent 5% of searches beside roads to the tree.

**On real data**, Tokyo from OpenStreetMap, three query seeds, against the best of four
nanoflann leaf sizes ([places](results/real-tokyo-places.csv),
[streets](results/real-tokyo-streets.csv), `real.sh`), at a load of 6 to 7:

| | 115,088 places, p50 | p99 | 1,016,439 street points, p50 | p99 |
|---|---:|---:|---:|---:|
| Near a street | 9.5–12.4× | 5.6–10.3× | 7.2–9.7× | 7.5–9.4× |
| Near a place | 8.0–9.4× | 5.0–10.0× | 9.0–10.2× | 7.8–11.6× |
| Anywhere in the map | 10.5–13.4× | 7.0–10.3× | 9.0–10.0× | 3.3–4.6× |
| Cafes, or residential roads | 7.5–8.9× | 6.2–6.8× | 8.0–9.5× | 6.6–11.0× |
| The label of a random point | 2.1–2.4× | 1.8–3.1× | 6.2–7.0× | 2.9–3.6× |
| Bytes per point | 125 | | 126 | |
| Build | 1.8 s | | 18.8 s | |

- Labels on 1,000 places or more get cells while the byte budget lasts, largest first.
  Their cells go where places of any kind are, since that is where people search from.
  Cafes were 1.4–1.5× at p50 before this.
- **Rarer labels are the weak spot.** 65% of searches for the label of a random place
  still use the tree, and the budget is spent.
- The builder used to spend its spare effort on the far side of the globe from a city,
  where no record can hold the points. It now gives up there, and on space where few
  searches are expected.
- The price: indexes use the whole budget, 126 bytes against 105–111 before, and sphere
  and urban take 5 to 7 s longer to build. On urban about 0.3% of searches for a label on
  a quarter of places now reach the tree, which took their p99.9 from 0.6 to 2 µs.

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

1. **Rarer labels**, about 2× on Tokyo's places. There is no room for more cells, so
   make records smaller or the small trees faster.
2. **The cold start** that sets p99 on urban.
3. **The median.** 167 ns is mostly one trip to memory. Look for smaller records or
   fewer lines, and use a timer finer than 42 ns steps to see small gains.
4. **3M and 10M** with cells. Untested here. Generation 4 Astra had the best tails there.
5. **Ellipsoid.** Measure how often the nearest ten change under WGS84 before
   deciding whether to support it.

Report losses, seeds, host load, and what was not tested.
