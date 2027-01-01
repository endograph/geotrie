# Core · the tree both projects share

`tree.h` finds the exact nearest ten in 2 to 24 dimensions (a template parameter), with an optional inclusive radius. Answers are row numbers in
(squared distance, row) order. Static, in memory, arm64 only. The caller's points
must outlive it. The gate covers 2 to 4 dimensions. `space/dimensions.sh` tests and
times up to 24, by hand.

[Earth](../earth/MISSION.md) uses it on unit-sphere points.
[Space](../space/MISSION.md) uses it on any coordinates.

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
- **Features both need belong here.** First is filtering by exact label.
  `gen4/opus/engine.h` has working parts: bitmaps over the shared tree for common
  labels, a small tree of their own for the rest, and plain lists for the rarest.
- Earlier generations are frozen. Read them, copy from them, do not edit them.
