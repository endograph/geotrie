# Space · nearby search in any small coordinate system

The general engine (working name). Same job as [Earth](../earth/MISSION.md) without
the planet: exact nearest ten, filtered by label, over a fixed set of points. The focus
is 2, 3 and 4 dimensions. Nothing here may assume a sphere, a unit range or an origin.

Typical users: cells on a tissue slide ("ten nearest T cells"), 2D embedding maps,
indoor and projected maps, color matching, static point clouds.

## Target

**At least 2× the fastest tuned nanoflann at p50 and p99, and never slower than a
uniform grid**, on uniform, clustered and surface data, at 100K and 1M points, for
three seeds. Then keep that with label filters, against one nanoflann tree per label.

First runs, 1M points, one seed, no labels. [3D and 4D](results/1m-42.csv) pass.
[2D](results/2d-1m-42.csv) falls short: 1.8–1.9× nanoflann at p50, and only level
with the grid on uniform points. (The surface shape is just uniform in 2D.)

Also hold: exact answers at any scale or offset, at most 32 extra bytes per point
without labels, and a build of at most 2 s per million.

## Owned here

- Weighted axes, wraparound coordinates, other distances
- Flat cell lists, if they earn their place
- Fixtures modeled on the users above

The box tree and label filters are in [core](../core/README.md). Follow its rules to
change or fork them.

## Next, in order

1. **Labels**, in core, tested here on tissue-like data: many clustered points, a few
   common labels, a long tail of rare ones, and labels that cluster by region.
2. **2D**, the one dimension missing its target. Then 100K at three seeds.
3. **Weighted axes**, with weights that can change per query. Test against a scan
   using the same weights.
4. **Wraparound**, per axis. Test origins at every seam and corner.
5. **Flat cell lists.** Keep them only if they beat the tree by 1.5× at p50 without
   hurting p99, and count their bytes. 2D is the likeliest place.

Not now: points that move, or L1 distance without a user.

## How many dimensions?

`sh space/dimensions.sh` races the tree, nanoflann and a plain SIMD scan from 2 to 24
dimensions and appends to [a log](results/dimensions.csv). It takes about three
minutes and is **not part of the gate**. Run it after changing how the tree prunes or
stores points, or before a release, and compare with earlier rows.

First run, 1M points, one seed, median speed of the tree against the scan:

| Dimensions | Uniform | Clustered | Surface (2 factors) | Gaussian (worst case) |
|---:|---:|---:|---:|---:|
| 4 | 160× | 133× | 309× | 117× |
| 8 | 51× | 52× | 712× | 28× |
| 12 | 12× | 18× | 1,335× | 4.7× |
| 16 | 2.5× | 9.8× | 1,091× | 1.3× |
| 24 | **0.39×** | 7.7× | 1,267× | **0.36×** |

The tree beat nanoflann in every row, but nanoflann itself loses to the scan on
unstructured data by 12 to 16 dimensions, so the scan is the baseline that counts.
Fewer points move the crossover lower. These shapes are synthetic: real embeddings
lie between the surface and Gaussian columns.

Up to 16 dimensions belongs here. Beyond that, approximate search is a different
project with a different promise. Start it as `vectors/` once there is a real
embedding set to aim at.

Report losses, seeds, host load, and what was not tested.
