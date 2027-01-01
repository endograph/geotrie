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
