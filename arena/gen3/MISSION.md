# Generation 3 · two independent tracks

Read prior entries freely. Work only inside gen3/NAME including scratch.
No git writes, delegation, downloads or shared temp cleanup. Include
runnable source, correctness tests, README with design, reproduction,
memory and build costs, limitations and one controlled comparison.
Do not modify frozen generations. Prioritize an end-to-end working entry.

## Point track

Meet arena/gen2/MISSION.md and api.h under gen3/NAME. Run
`sh arena/gen3/run.sh NAME 100000 42`. Target 10× over best nanoflann
at both p50 and p99, especially at 1M. No answer caching or batching.
Atlas Opus and Wildcard Opus are starting material. Parent runs final
timings. Include a concrete way to share data with region indexing.

## Region track

Test whether a hierarchical address can index five kinds of geometry.
Build a persistent spatial index with exact refinement. Work in a local
Cartesian frame first, integers in [-1000000,1000000] for space and time.
No spherical assumptions here. Explain how you would handle a sphere,
holes and moving objects in a later spec. Aim to share machinery with
the point track. Compare against a simple baseline. No fixed level of
rasterization can replace exact boundary checks.

Provide executable ./run and optional ./prepare in gen3/NAME.
./run build INPUT INDEX reads one ASCII record per line and creates a
single file. ./run query INDEX reads queries from stdin until EOF and
flushes one line per query, ascending space-separated unique numeric IDs
or a blank line. Files and streams are space-delimited. Paths absolute.
Input rows have unique positive 32-bit IDs and these forms:

    P id x y
    L id count x1 y1 x2 y2 ...
    G id count x1 y1 x2 y2 ...
    V id xlo ylo zlo xhi yhi zhi
    T id count x1 y1 t1 x2 y2 t2 ...

L is a polyline, G a simple filled polygon (implicit closing edge, either
winding, no holes), V a solid axis-aligned box, T a piecewise linear
trajectory with strictly increasing times and no extrapolation.
Query format:

    Q xlo ylo zlo tlo xhi yhi zhi thi

Return every object intersecting that closed 4D window. Bounds ordered,
equality legal, all touching counts. P/L/G/T lie at z=0. P/L/G/V exist
at all times. T must be in the spatial window during the time interval.
An instantaneous point query tests containment. Use exact arithmetic
including for intersections between trajectory samples. The judge will
include crossings, edge contacts, concavity, misses and mixed scales.
Use `python3 arena/gen3/judge.py NAME` from repo root. Aim for input
sizes from 1 to 100k objects. Include tests for your own implementation.
