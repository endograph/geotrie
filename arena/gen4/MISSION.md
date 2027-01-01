# Generation 4 · One engine for nearby search

Build an independent, end-to-end C++20 static engine in gen4/NAME/entry.cpp
implementing arena/gen4/api.h. Prior generations are frozen. Read arena/gen3/RESULTS.md.
Own the whole design. Compare at least one design choice against an alternative.

Given n >= 10 finite unit XYZ points with unique arbitrary uint32 IDs and three
nonempty lowercase ASCII alphanumeric tokens per point (duplicates allowed),
return up to ten closest eligible IDs in exact (dist2, id) order. Return the
count. Include points with dist2 <= radius2, including equality at zero.
The term must equal any complete token by value. Empty disables filtering.
The query ID is ignored. No normalization, substrings or relevance ranking.
All query work including term lookup is timed. No caching queries, batching,
threads, fixture detection, mutation, or explicit cache warming during build.
Use one immutable index for all query types. Report bytes including capacities.
Aim for <=128 extra bytes per point, <=30 s build per million, exact first.
Target 10x at p50 AND p99 against tuned nanoflann on unfiltered nearest ten.
Explore radius and term performance against a predicate-aware reference.
Expect uniform sphere, clustered cities and narrow roads including off-road
origins. Test seams, duplicates, ties, arbitrary IDs, tiny and huge radii,
absent, rare, common and locally clustered terms. Explain scaling to 10M.

Parent provides sh arena/gen4/run.sh NAME 100000 42 sphere (also urban,
roads) shortly. Use your own tests too. Keep local runs <=1M and one CPU
at a time for shared-host fairness. Parent handles larger serial trials.
Only write inside gen4/NAME including scratch. Ignore build products. No git
writes, delegation or downloads. Deliver source, tests, README with methodology,
limitations, memory and build cost, and honest measured comparison.

## Shared driver

Run from repository root. The runner pins the Generation 2 nanoflann header.
Use NAME=baseline for controls only or NAME=scan for a small exhaustive check.

```sh
sh arena/gen4/run.sh scan 256 42 roads > /tmp/g4-check.csv
python3 arena/gen4/score.py /tmp/g4-check.csv
# Parent only, after all three entries are ready
sh arena/gen4/series.sh arena/gen4/results-81073 81073
```

The serial suite rotates engine order at 1M, 3M and 10M. Each process
shuffles four control leaf sizes and the entry. The stream interleaves
unbounded nearest, bounded nearest, and bounded searches for a common
term (about 25%), local longitude band, rare term (about 1/4096), and
absent term. Roads add unbounded off-strip origins. Finite chord radii
span 1e-6 to 1 logarithmically. Each class has 2,000 untimed and 10,000
timed calls. A zero clock reading makes that speedup unresolved.

The unfiltered control uses one nanoflann tree over caller points. The
filtered control uses a token dictionary and one additional tree per
distinct token over copied points. Build and memory cover both. Reported
control bytes approximate tree pools, index arrays, point capacities,
partition objects, keys and buckets, excluding allocator and hash node
overhead. Caller inputs cost 32 bytes per point plus 48 bytes of token
views and shared string storage on arm64. All engines receive identical
inputs. This synthetic workload does not measure fuzzy or multiword search.

Reference answers use the 16-leaf control, with exhaustive scans on sampled
queries and disagreements. The separate edge gate always uses exhaustive
answers. The synthetic timing corpus uses continuous random coordinates.
Nanoflann does not guarantee the agreed ID tie-break, so deliberate ties
are tested outside the timed corpus. Control labels refer to leaf capacity.
