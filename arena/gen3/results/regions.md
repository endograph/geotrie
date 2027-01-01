# Region track verification

Run `python3 -B arena/gen3/compare_regions.py` for the paired CSV. On the M4 all three matched every ID from the rational oracle for 104 windows on 100,000 objects (seed 81073). One warmup preceded six timed batches with rotating order. Each batch includes CLI startup, opening the persistent index and writing results, including a window returning all objects. Build times are single samples with compilation excluded. These are throughput observations on a shared host, not individual lookup latencies. This fixture has small polygons and short trajectories. Test complex boundaries and selective queries separately before picking a default.

Region Opus also passed the 10,000-object judge at the same seed and 28,800 randomized sanitizer queries via `python3 -B test.py 60 81073 3` in its directory.
