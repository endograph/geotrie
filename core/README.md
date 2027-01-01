# Core · the tree both projects share

`tree.h` finds the exact nearest ten in 2 to 24 dimensions (a template parameter), with an optional inclusive radius. Answers are row numbers in
(squared distance, row) order. Static, in memory, arm64 only. The caller's points
must outlive it. The gate covers 2 to 4 dimensions. `space/dimensions.sh` tests and
times up to 24, by hand.

[Earth](../earth/MISSION.md) uses it on unit-sphere points.
[Space](../space/MISSION.md) uses it on any coordinates.

## Labels

A row can carry any number of labels, numbered from zero, and `searchLabel` ranks
only rows with one of them. Names, and looking them up, are up to each project.

| Rows with the label | Stored as |
|---|---|
| up to 12 | a list, ranked directly |
| up to half of all rows | a tree of its own |
| more | bitmaps over the main tree, which skip branches without the label |

Against one nanoflann tree per label, 1M points with three labels each, three seeds
([results](results/labels-1m.csv), `sh core/labels.sh`), geometric mean speedup:

| | p50 | p99 | Extra bytes per point |
|---|---:|---:|---:|
| City places, 3D | 2.0–3.1× | 1.6–8.1× | 42 against 169–235 |
| Tissue slide, 2D | 1.6–2.4× | 1.4–2.3× | 36 against 126–177 |

nanoflann's bytes include its copy of each label's points. These are best of five
passes, not single-call tails.

[Two choices were measured](results/labels-sweep-1m.csv). Generation 4 used bitmaps
from an eighth of the rows. For labels on 25–32% of rows that is 30–50% slower than a
tree and saves 3 bytes per point. And without branch skipping, p99 for a label found
only in some regions rose from 2.7 to 25 us.

## Changing it

```sh
sh core/gate.sh            # against the committed tree.h
sh core/gate.sh OLD_TREE_H # against any earlier copy
```

The gate checks answers against exhaustive scans, then races old against new on
both projects' data. It fails on a wrong answer, or if any workload gets more
than 5% slower or larger. On a busy host a narrow failure can be noise: rerun with
another `SEED`, and record both runs. Never raise the limit to pass.

- **A win for one project that costs the other does not go in.** Fork it instead.
- **Forking needs proof.** A project may copy a core piece into its own directory
  once its version is at least 10% faster at p50 or p99 on two of its three data
  shapes, over three seeds. Say in the README what was forked and why.
- **Features both need belong here.** Exact label filters are in.
- Earlier generations are frozen. Read them, copy from them, do not edit them.
