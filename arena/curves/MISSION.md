# Curve Lab · Parallel to Generation 4

Design a deterministic, data-adaptive spatial order. Own the complete compiler
and codec in curves/NAME/entry.cpp, C++20, include "api.h" from arena/curves.
The spatial domain is a single planar 32-bit square per axis, reusable as a
cube face. Every coordinate must round-trip, including empty space. Every
64-bit key is used exactly once. Every high-bit prefix (depth 0..64) must
cover an exact axis-aligned rectangle of area 2^(64-depth). Discontinuous
orders are allowed. Models are immutable, valid for arbitrary new points.
Aim for <=1 MiB per model, deterministic recompilation and cheap operations.
Discuss how to serialize/version and how to extend to Earth. No global state.

The parent runner (forthcoming) uses identical 64-record pages and packed
8-way bounding boxes over sorted keys. Exact radius searches use the same
traversal for all models. Reduce p95 pages read and contiguous runs against
Morton and Hilbert without sacrificing prefix resolution or encoding speed.
Uniform, clustered, road corridors and coastal data, independent training
and held-out queries, including distribution shift. No fixture detection,
answer caching, threads, downloads or git writes. Work only in curves/NAME
including scratch. Use one CPU, small runs <=100k while G4 is active.
Provide tests for inversion, prefix coverage and boundaries, README with
costs and limitations, and measured ablation of one compiler choice.
Run sh arena/curves/run.sh NAME 50000 42 once available. Parent owns final runs.

## Measurement

Run `sh arena/curves/run.sh baseline 50000 42` to reproduce the included CSV.
Substitute a team name to include its compiler alongside the controls.
Each synthetic fixture provides 2,048 training disks and 1,024 new queries
per evaluation group. Shifted queries double radii and draw half the centers
uniformly. Points are fixed between training and evaluation. City centers,
roads, and coastlines are procedurally generated. No Earth data is used.

Primary measures are the 95th percentiles of intersected leaf pages and
separate contiguous runs of those pages. A page holds 64 consecutive sorted
records. Groups of eight pages or nodes recursively form a bounding hierarchy.
These counts measure logical locality. They do not count physical disk reads.
Search time includes traversal, exact filtering and collecting matching IDs.
It excludes sorting answers for verification. Key generation is timed separately
during bulk indexing. Times depend on the implementation and host, especially
the simple iterative Hilbert encoder. The compiler timer excludes sorting and
tree construction. p95_span16 is the longer side of a depth-16 prefix divided
by 2^24, the side of a square at that depth. Lower is better, minimum 1.

The harness checks all input round trips and samples arbitrary keys, corners,
deterministic recompilation, rectangle area, containment and unused suffix bits
at all 65 depths. Every query result must match Morton by record ID. Sixteen
queries per fixture are also checked by exhaustive scan with wide arithmetic.
The rectangular prefix rule isolates one family of adaptive curves. It excludes
variable-area cells at a fixed bit depth. Denser regions can still receive
more detail by selecting deeper prefixes. A variable-length human address
requires a separate coding experiment.
