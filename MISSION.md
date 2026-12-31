# GeoTrie2 · generation 1

Build the spatial engine you would want on a disconnected phone with a
planet's worth of places. Own the entire path from a human code to storage
to exact nearby search. Earth is the first application. No compatibility
requirements. Can the encoding itself be the spatial index?

Each of Trie, Curve, Tree, Compiler, Hardware and Wildcard gets independent
Neon, Opus and Astra implementations. Start from the same commit. Do not
read other entries or coordinate until freeze. Work only in your assigned
directory under entries/ (including docs, tests and build files). No agents,
remote services, pushes or external datasets. Use available local toolchains.
Blood is welcome if available. No language advantage in scoring.

## Submission

Provide an executable named run (portable shell wrapper fine). Working
directory is your entry. No prompts, diagnostics on stderr, LF text.
If needed, provide ./prepare for compilation. Use absolute paths as supplied.
The judge calls these commands as separate processes.

* ./run build POINTS INDEX reads a headerless tab-separated file of
  integer ID, latitude, longitude, token. Build a persistent single file.
  IDs are unique positive integers, token is one lowercase ASCII word.
* ./run query INDEX reads lines of latitude, longitude, k, radius, token
  separated by tabs on stdin. Emit one line of space-separated IDs per
  query, blank for no matches. Flush after each line, support many requests.
  k=0 means unlimited. Radius in meters inclusive, -1 means unlimited.
  Token '-' means any, else exact match. Apply both filters before limiting.
  Sort by spherical distance then numeric ID. Sphere radius 6371000 m.
  Canonicalize both date-line representations and pole longitudes.
* ./run encode reads tab-separated latitude, longitude, max error in meters
  (3, 100 or 10000). Emit one self-contained printable ASCII code without
  whitespace per line. No record lookup or session state.
* ./run decode reads one code per line, emits tab-separated lat and lon.
  Center must be within requested great-circle error. Count all metadata
  including decoder tables. Geographic inputs and outputs in degrees,
  latitude [-90,90], longitude [-180,180].

Run python3 arena/judge.py entries/TEAM-MODEL from repo root. Include
tests and a README covering the architectural bet, correctness argument,
costs, counterexample or failure mode, and how to reproduce. Prioritize
a complete runnable vertical slice. Avoid special casing the fixtures.

## Evaluation

Public smoke cases precede a private seed and distribution shift. Freeze
commits before cross-review. A wrong ordered answer or exceeded error
bound disqualifies that workload. Run performance trials sequentially on
one host. Separate prepare, build, open, persistent round-trip and kernel
time. Compare p50/p95/p99 by workload, index and auxiliary bytes, peak
memory and address length at equal precision. Report censored timeouts.
Smoke timings are diagnostics only. Grow from 100k to 1M after correctness.
No speedup claims without matched external baselines.

First compare within each architecture across models, then within each
model across architectures. One run per pairing cannot establish a model
ranking. Re-run surprises. In generation 2 rotate reviewers, reproduce
the strongest competitor's result and remove one proposed advantage to
learn what actually mattered before combining designs.
