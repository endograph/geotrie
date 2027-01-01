# Opus verification · seed 81073

All 16,384 held-out disk results matched by record ID across 50K and 250K points. The optimized and ASan/UBSan suites each passed 3,059,851 checks. The test script now propagates failures from the sanitizer process.

At p95 over 16 workload groups, Opus touched fewer logical pages than Hilbert in 7 and tied in 9. It needed fewer contiguous runs in 5 and tied in 11. Search latency improved in 4, tied in 3 and regressed in 9. The 250K matched road workload went from 15 to 13 pages and from 1,917 to 1,833 ns. Timings are single runs, and small differences can be noise. The page counts are deterministic for this layout.

At 250K, compilation took 4.36–13.74 seconds, retained models used 120,196–187,940 bytes and encoding took 6.98–13.91 ns per point. Even-depth prefixes remain squares. Opus changes traversal order without shortening addresses. The compiler optimizes for the indexed records and page size. The entrant's fresh-record experiment found weaker results after replacing the data.

Use Hilbert as the default control. Test Opus on storage where page reads and seeks are expensive before paying the compile cost. Measure internal node visits and actual reads separately.

Run `sh arena/curves/run.sh opus 50000 81073` and repeat at 250000. Summarize the recorded trials with `python3 arena/curves/score.py arena/curves/results/opus-*.csv`. Run `sh curves/opus/test.sh` for independent codec tests.
