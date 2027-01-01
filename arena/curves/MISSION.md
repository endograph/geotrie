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
