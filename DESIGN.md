# Which ideas earn a place in geotrie2?

## Two independent proposals

Neon would build a frozen, versioned atlas with short, order-preserving
prefixes for busy stretches of a spherical Hilbert curve. Use the same keys
in a flat radix index with small token or trigram filters inside branches,
and inverted lists for rare terms. Blood's effects could isolate storage
access. The attractive property is one ordering from code to disk. The risk
is coupling permanent addresses to changing data and saturated filters.

Opus would keep a geometric ID, apply a frozen monotone density transform
for display, and optimize storage for each dataset. Reserve a minimum share
of code space for land. Give each term its own map of spatially bounded
posting blocks. The attractive property is that a whale tracker can optimize
for oceans even if a restaurant app optimizes for cities. The risks are
irregular display regions and duplicating geometry for every word.

Both favor a single immutable file, spherical distance comparisons, variable
precision and offline use. Their size and latency estimates remain hypotheses.
The experiments here approximate individual ideas. Neither implements a
full Hilbert projection, a continuous warp or an on-disk engine.

## Proposed contract, open to replacement

1. **Cell.** Start with six cube faces and two Hilbert bits per level.
   A candidate 64-bit key uses three face bits, up to 30 child pairs,
   a one-bit terminator and zero padding. The lowest set bit marks depth.
   Removing one pair and moving the terminator yields the parent. Specify
   face ties and rotations with golden vectors before freezing the layout.
   Return a footprint and an enclosing error bound. Pick the coarsest level
   meeting a requested error in metres. A prefix cannot prove proximity.
2. **Human code.** Decode to a cell without contacting a service. Try a
   permanent global code plus an explicitly scoped suffix. For example,
   a station sign can supply a parent cell and a ticket can carry the path
   to an entrance. Bind the check symbol to both parts. Reject unknown scope
   or edition, never guess from GPS. Shorten at valid levels and recompute
   the check. Compare against a frozen atlas at equal maximum error.
   A truncated code gives no anonymity guarantee.
3. **Place.** Keep a durable entity ID separate from location. A venue can
   move or have multiple entrances. Store measurement uncertainty separately
   from cell precision. Floor, height, validity time and accessibility belong
   to the record. A geofence can use a conservative cell cover plus a precise
   boundary check.
4. **Query.** First contract is nearest k by spherical distance, optional
   exact normalized token, then ascending unique ID for ties. Keep original
   coordinates for ranking. Use squared chord distance between unit vectors,
   which increases with central angle on [0, π]. Each tree box contains all
   descendant vectors, so distance to that box is a lower bound. Stop only
   when the next bound strictly exceeds the kth score. A compressed index
   must expand rounded bounds outward and refine ambiguous candidates.
   The Python experiment checks agreement under one numeric implementation.
   It does not establish ellipsoidal accuracy.
5. **Artifact.** Compile records into a read-only file with a versioned
   directory, spatially ordered coordinate columns, token dictionary,
   postings and optional bounds. Keep display data cold until winners are
   known. Run the same reader over mapped bytes or HTTP ranges. Count bytes
   and round trips. An explain command should show the chosen plan, branches
   skipped, and the final bound that justified stopping.

## Next experiments, in order

**1. Spend index bytes where they buy the most.** Replay real queries or
a published synthetic mix over a pinned, licensed POI extract. Compare
64/256/1024-row blocks. For tiny lists scan directly. For other terms
compare masks, bounded posting blocks in shared spatial order, and dedicated
trees. Rank terms by query frequency times measured time saved per additional
byte. Build under a fixed extra storage budget and evaluate on held-out
queries. Include globally common but locally absent terms, clustered chains,
no hits, duplicate coordinates, and origins across seams. Drop any feature
that loses to a simpler plan at the same budget.

**2. Make 10× falsifiable.** Publish fixture hashes, tokenizer, machine,
versions, plans and scripts. Start with 1M places and 10k queries, k=10.
Compare tuned PostGIS spatial and token indexes, a packed in-process tree,
and original geotrie where semantics permit. Include exact refinement and
token filtering in every adapter. Require identical ordered IDs against an
independent spherical oracle. Separate plain and filtered, city and rural,
cold and warm, single-thread and concurrent, in-process and end-to-end.
Report p50/p95/p99, throughput, build time, resident and disk bytes.
Call a workload 10× only if both p50 and p99 are ≤10% of the fastest
equivalent baseline at each percentile. Publish losses.

**3. Buy a whole character.** Train on population and POIs, hold out regions
and newer places. Compare fixed cells, Neon’s alphabetic prefixes, Opus’s
land-floor warp and explicit parent context at 3/10/100 m. Charge edition,
scope, length and typo detection. Report standalone and shared-context
lengths separately, including rural, coastal and ocean tails, decoder bytes
and p99 footprint diameter. Test every single-symbol error and adjacent
unequal swap. Keep global weighting only if it saves a median full symbol
for real users without lengthening land codes. Otherwise keep scope local.
*Population weighting tried, and it did not save one:
[result](experiments/DECISIONS.md#population-weighted-address-prefixes).*

**4. Try Blood on the winning kernel.** [Blood](https://blood-lang.org/)
describes itself as early pre-alpha. Pin a compiler, port block bounds and
top-k selection, and compare native and Wasm results to shared vectors.
Measure mapped-file access, allocations and SIMD against a scalar native
control. Keep the format language-independent. Defer live writes and
travel-time ranking until the static reader earns its complexity.
*Kernel ported, correct but no faster:
[result](experiments/DECISIONS.md#blood-for-the-search-kernel).*
