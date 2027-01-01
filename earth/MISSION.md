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
Measure with `arena/gen4/run.sh`, which times single calls. `earth/run.sh` only
compares trees.

**Where it stands.** The core tree matches the Generation 4 tree it replaces:
pooled mean time is 0.99× at [1M](results/tree-1m.csv) (four seeds) and 1.01× at
[10M](results/tree-10m.csv) (three). The one exception is radius search on the
10M sphere, 8% slower at p50. Generation 4's cell lists are
[3.5–5.3× faster than either tree](results/cells-1m-42.csv) at p50, one seed. They
are why Earth is its own project.

## Owned here

- Latitude and longitude, poles, the date line, surface distance
- Precomputed cell lists on the sphere (`gen4/opus/atlas.h`, `build.h`)
- Printable addresses
- Real place and street data, with pinned versions and licences

The box tree and label filters are in [core](../core/README.md). Follow its rules to
change or fork them.

## Next, in order

1. **Cell lists over the core tree.** Use Generation 4 Opus's lists for the fast path
   and `core/tree.h` for queries they cannot answer. Count how often that happens
   and compare p99 with the fallback alone. Generation 4 Astra had the best 3M and
   10M tails, so try its tree as the fallback too.
2. **Roads.** The synthetic parallel strips are the weakest shape. Add one real
   street network before tuning further for them.
3. **Labels at p99.** The core tree filters by label number. Rare and long-tail labels
   gain least there, 1.6–1.7× at p99. Add token lookup and cell lists for common
   labels, as Generation 4 did.
4. **Ellipsoid.** Measure how often the nearest ten change under WGS84 before
   deciding whether to support it.

Report losses, seeds, host load, and what was not tested.
