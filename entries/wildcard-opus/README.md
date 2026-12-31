# wildcard-opus: no cells

Most spatial systems cut the world into cells, then name and search the cells.
This entry has none, in the address or in the index.

* **The places are the index.** Each place links to its neighbours in the exact
  Delaunay triangulation of the sphere. A nearest search walks these links.
  A radius search floods them.
* **An address is a rank, not a path.** Every region is covered by hexagonally
  staggered points. The shortest strings go to the places people are most
  likely to name. Prefixes mean nothing.

So can the encoding be the spatial index? Here the answer is that it should not
be. Codes must stay fixed forever, and links should change with the data.

Needs a C++20 compiler. No other dependencies.

```sh
./prepare                                          # optional, run does it once
python3 ../../arena/judge.py .
python3 test.py                                    # exact oracles, about 6 s
python3 bench.py 1000000 clustered                 # or uniform, grid
```

## Why the answers are exact

**Graph.** Places are projected from the north pole onto a plane. Circles stay
circles, so planar Delaunay plus a vertex at infinity is the spherical
triangulation of the places plus the north pole. Orientation and in-circle
signs are filtered in doubles, then settled with exact expansions. Rounding in
the projection moves a site by about 1e-15 rad. The search allows for it.

**Nearest k.** Take a site `p` that is not the closest to `q`. Shrink the disc
around `q` through `p`, keeping it tangent at `p`, until its interior is empty.
Another site on that circle is a neighbour of `p` and is closer to `q`. So every
site has a downhill path to the nearest one, and the sites within any distance
of `q` are connected. Expanding the closest frontier site first therefore finds
sites in order. The same fact makes a flood fill complete for a radius.

**Rounding.** Search limits are widened by 2e-14·√h, where h is the haversine
sin². Ambiguous nearest candidates are flooded, not trusted. Everything inside
the widened limit is then ranked with the judge's formula, operation for
operation, and ties go to the lower ID. Places at identical sites share a node.
Places at the north pole live on the vertex at infinity.

**Filters.** Each token has its own graph, so rare or locally absent words do
not cause wandering. Lists of 32 or fewer are scanned.

**Codes.** In a thin latitude strip, scale longitude by the strip's largest
cosine. Planar distance then bounds great-circle distance, up to a factor of
1+1e-7, and the lattice is shrunk by 1e-6 to absorb that. A hexagonal covering
in this plane is thus a covering on the sphere. Address arithmetic avoids libm.

## Code lengths

Base 94, no whitespace. Length and rank identify the precision, so there is no
separate metadata.

| Max error | City core | Metro | Settled | Land | Anywhere |
|---|---:|---:|---:|---:|---:|
| 10 km | 1 | 2 | 3 | 3 | 4 |
| 100 m | 4 | 4 | 5 | 5 | 6 |
| 3 m | 5 | 6 | 6 | 7 | 7 |

For 100,000 uniform points per precision, the means are 3.66, 5.67 and 6.97
characters at 10 km, 100 m and 3 m. The last column covers the globe by itself and is never exceeded. The prior in
`prior.hpp` takes 2,624 bytes: 94 city cores, 294 metros and coarse boxes for
settlement and land. It was written from general knowledge, not a dataset.
**San Francisco is one of the 94 cores, and the public judge clusters there**,
so its average lengths flatter this entry. Judge codes on shifted hotspots.

## Measurements

Apple M4, one run each, in-process, warm memory, 2,000 queries per workload.
Other jobs may have been running on the host. Diagnostics, not a speedup claim.
Clustered means 75% of places and queries around 200 hubs.

| 1M places | Clustered p50 / p95 / p99 µs | Uniform p50 / p95 / p99 µs |
|---|---:|---:|
| nearest 1 | 1.7 / 5.9 / 8.2 | 1.2 / 4.5 / 7.1 |
| nearest 10 | 2.3 / 4.7 / 9.2 | 2.8 / 6.2 / 10.2 |
| nearest 10, rare token | 1.9 / 8.2 / 15.7 | 2.1 / 6.1 / 15.6 |
| nearest 100 within 50 km | 10.7 / 21.4 / 24.2 | 4.0 / 8.1 / 12.7 |
| all within 1 km | 3.0 / 53.9 / 136.8 | 2.2 / 5.0 / 6.8 |

Building 1M clustered places took 0.94 s and peaked at 343 MB. The file is
41 bytes per place: 16 for coordinates, 4 for the ID, about 16 for links in the
two graphs, and the rest for token maps and offsets. Coordinates with at most
seven decimals are stored losslessly in 8 bytes, giving 33.

**What matters?** Set `GEOTRIE_COLD=1` to ignore the sorted starting hints
(0.25 bytes per node). Answers do not change, but nearest 10 goes from 2.3 to
25.5 µs at the median. The hints use Hilbert order, which also lays out memory.
So a curve still earns its place for locality, though no answer depends on it.
`GEOTRIE_SCAN=1` measures every match instead, 23 ms at the median.

## Where it loses

* **Rings.** Put 100,000 places on one parallel and ask from the pole. All are
  tied, so nearest 1 measures 200,005 distances and takes 14 ms. Any site with
  very many neighbours has this problem.
* **Updates.** The file is immutable. A new place means a rebuild.
* **Building on a phone.** Memory is about 340 bytes per place, so 100M places
  would need about 34 GB. Build elsewhere, then ship the file. Nothing above
  1M was tested.
* **Cold storage.** Links are followed one at a time. No cold-page or phone
  timings were taken, and a paged tree may win there.
* **Human codes.** Codes include quotes and backslashes, are case-sensitive,
  and have no typo check. Nearby places can have unrelated codes, and a code
  cannot be shortened by truncation.
* **Frozen prior.** Any edit to `prior.hpp` changes issued codes. There is no
  edition marker. `golden.txt` guards the current meanings.
* **Portability.** Codes match between -O0 and -O3 on arm64. An x86-64 build
  compiles but was not run. The index is little-endian.
* **Trust.** Truncated files are rejected. There is no checksum, so do not open
  files from untrusted sources.
* **Near-ties** follow the host's libm, as the judge's do. Exact agreement
  with an oracle on a different libm is not promised.

Extra commands: `bench`, `audit` (checks symmetric links, triangulation edge
count and connectivity), `stats`, `codebook`.
