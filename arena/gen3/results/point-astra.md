# Point Astra validation

Both seed 81073 runs passed the arena correctness gates at 100K and 1M points. The host was under heavy load during timing. Treat these CSVs as diagnostic runs only. The workloads clearing 10× at both p50 and p99 changed from the entrant's seed 42 trials. Neither trial reached the full 1M goal. Repeat on an idle host before ranking.

The most promising result is the specialized index for separated, nearly parallel strips. On 1M synthetic road points it built in 0.48 s and used 23.3 extra bytes per point beyond the retained 32-byte input. It checks whether a small sorted window suffices and falls back to exact search when needed. Test on curved, intersecting roads before generalizing.

Validation also corrected an undefined shift in the shared prefix range helper at depth 64. A full key now covers only itself. A dedicated UBSan check passed at depths 0 through 64. The timed point search does not call this helper.

Reproduce from the repo root with `ATLAS_STATS=1 sh arena/gen3/run.sh point-astra 100000 81073` and repeat with 1000000.
