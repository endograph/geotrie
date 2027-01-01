# Astra verification · seed 81073

At 50,000 and 250,000 points all 16,384 held-out disk queries matched the reference by record ID. The independent ASan and UBSan suite passed. At p95, Astra touched fewer pages than Hilbert in 6 of 16 cases and tied in 10. Contiguous runs improved in 2 and tied in 14. Single-run p95 latency improved in 5, tied in 2 and regressed in 9. Page savings did not reliably translate into lower latency.

At 250K the model occupied 195,512–339,936 bytes. Encoding took 7.2–26.6 ns per point. The iterative Hilbert reference took about 30 ns. This is an implementation comparison, not a limit on optimized Hilbert codecs.

Quadrant order adapts, but every even-length prefix still denotes a square of the same area as Hilbert at that depth. An odd bit selects a half-square. This preserves resolution across the plane. It does not shorten city addresses. Recompilation may change keys, so persist the model with an index and pin its version for externally shared keys.

Reproduce with `sh arena/curves/run.sh astra 50000 81073`, then repeat at 250000. For sanitizers run `sh curves/astra/test.sh -fsanitize=address,undefined`.
