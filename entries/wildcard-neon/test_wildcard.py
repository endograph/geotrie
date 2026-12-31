#!/usr/bin/env python3
"""Comprehensive correctness tests and scale benchmarks for entries/wildcard-neon."""
import argparse
import math
import os
import random
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ENTRY_DIR = Path(__file__).resolve().parent


def distance(a, b, x, y):
    b = -180.0 if b == 180.0 else b
    y = -180.0 if y == 180.0 else y
    if a == x and (abs(a) == 90.0 or (b - y) % 360.0 == 0.0):
        return 0.0
    if abs(a) == 90.0 or abs(x) == 90.0:
        return 6371000.0 * math.radians(abs(a - x))
    d = math.radians((y - b + 180.0) % 360.0 - 180.0)
    p, q = math.radians(a), math.radians(x)
    h = math.sin((p - q) / 2.0) ** 2 + math.cos(p) * math.cos(q) * math.sin(d / 2.0) ** 2
    return 12742000.0 * math.asin(math.sqrt(min(1.0, h)))


def oracle(rows, query):
    a, b, k, r, term = query
    hits = []
    for i, x, y, t in rows:
        if term == '-' or term == t:
            d = distance(a, b, x, y)
            if r < 0 or d <= r:
                hits.append((d, i))
    hits.sort()
    if k > 0:
        hits = hits[:k]
    return [i for _, i in hits]


def fmt_lines(rows):
    return ''.join('\t'.join(map(str, row)) + '\n' for row in rows)


def run_cmd(*args, data=''):
    res = subprocess.run(
        ['./run', *args],
        cwd=ENTRY_DIR,
        input=data,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
        timeout=120,
    )
    return res.stdout.splitlines()


def check_dataset(name, rows, queries):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'points'
        idx = Path(tmp) / 'index'
        src.write_text(fmt_lines(rows))
        run_cmd('build', str(src), str(idx))
        src.unlink()
        ans = run_cmd('query', str(idx), data=fmt_lines(queries))
        assert len(ans) == len(queries), f"{name}: line count mismatch {len(ans)} != {len(queries)}"
        for q, line in zip(queries, ans):
            got = list(map(int, line.split()))
            exp = oracle(rows, q)
            if got != exp:
                raise AssertionError(
                    f"{name} FAILED for query {q}\n  expected ({len(exp)}): {exp[:15]}\n  got      ({len(got)}): {got[:15]}"
                )
    print(f"  [PASS] {name}: {len(rows)} pts, {len(queries)} queries")


def test_edge_cases():
    print("Running edge-case correctness tests...")

    # 1. Empty dataset
    check_dataset("empty", [], [(0.0, 0.0, 10, -1, '-'), (0.0, 0.0, 0, 1000, 'coffee')])

    # 2. Single point + huge 64-bit ID
    big_id = (1 << 62) + 123456789
    check_dataset(
        "single-64bit-id",
        [(big_id, 37.77, -122.42, 'solo')],
        [
            (37.77, -122.42, 1, 0, '-'),
            (37.77, -122.42, 1, 0, 'solo'),
            (37.77, -122.42, 1, 0, 'other'),
            (-37.77, 57.58, 1, -1, '-'),          # antipode
            (-37.77, 57.58, 1, 25000000, 'solo'), # radius > pi*R
        ],
    )

    # 3. Poles, date line, exact duplicates, tie-breaking by ascending ID
    rows_ties = [
        (500, 0.0, 180.0, 'a'),
        (100, 0.0, -180.0, 'a'),
        (300, 0.0, -180.0, 'b'),
        (900, 90.0, 120.0, 'a'),
        (200, 90.0, -45.0, 'a'),
        (400, -90.0, 179.0, 'a'),
        (50, -90.0, -179.0, 'b'),
        (700, 37.77, -122.42, 'a'),
        (600, 37.77, -122.42, 'a'),
        (800, 37.77, -122.42, 'b'),
    ]
    queries_ties = [
        (0.0, 180.0, 0, 0, '-'),
        (0.0, -180.0, 2, 0, '-'),
        (0.0, 180.0, 1, 0, 'a'),
        (90.0, 0.0, 0, 0, '-'),
        (90.0, 179.0, 1, 0, 'a'),
        (-90.0, 0.0, 0, 0, '-'),
        (37.77, -122.42, 2, 0, '-'),
        (37.77, -122.42, 0, -1, '-'),
        (90.0, 0.0, 0, -1, '-'),
    ]
    check_dataset("poles-dateline-ties", rows_ties, queries_ties)

    # 4. Boundary leaf sizes (64, 65) and small-token slab boundary (256, 257)
    rng = random.Random(7)
    for n in [64, 65, 256, 257]:
        rows = [
            (i + 1, math.degrees(math.asin(rng.uniform(-1, 1))), rng.uniform(-180, 180), 'tok')
            for i in range(n)
        ]
        # Add a second token so token forest is active
        rows.append((n + 1, 0.0, 0.0, 'other'))
        qs = [
            (0.0, 0.0, 10, -1, '-'),
            (0.0, 0.0, 10, -1, 'tok'),
            (0.0, 0.0, 0, 5000000, 'tok'),
            (0.0, 0.0, 5, -1, 'other'),
        ]
        check_dataset(f"boundary-n{n}", rows, qs)

    # 5. High token cardinality (1000 distinct tokens across 3000 points)
    rng = random.Random(99)
    rows_hi = [
        (
            i + 1,
            math.degrees(math.asin(rng.uniform(-1, 1))),
            rng.uniform(-180, 180),
            f"t{rng.randrange(1000)}",
        )
        for i in range(3000)
    ]
    qs_hi = [
        (0.0, 0.0, 10, -1, '-'),
        (37.77, -122.42, 5, 1000000, '-'),
        (0.0, 0.0, 5, -1, 't0'),
        (0.0, 0.0, 5, -1, 't999'),
        (0.0, 0.0, 5, -1, 't1000'),
    ]
    check_dataset("high-cardinality-tokens", rows_hi, qs_hi)

    # 6. All-duplicate coordinates (stress tree split termination)
    rows_dup = [(i + 1, 12.3456, 78.9012, 'dup' if i % 2 == 0 else 'alt') for i in range(500)]
    qs_dup = [
        (12.3456, 78.9012, 10, 0, '-'),
        (12.3456, 78.9012, 10, 0, 'dup'),
        (12.3456, 78.9012, 0, 0, 'alt'),
    ]
    check_dataset("all-duplicates", rows_dup, qs_dup)


def test_codec():
    print("Running encode/decode stress tests...")
    rng = random.Random(2026)
    pts = [
        (90.0, 0.0), (90.0, 30.0), (90.0, -179.9),
        (-90.0, 0.0), (-90.0, 178.0),
        (0.0, 180.0), (0.0, -180.0), (0.0, 0.0),
        (35.264389682754654, 45.0),   # cube corner (+1,+1,+1)/sqrt(3)
        (-35.264389682754654, -135.0),
        (45.0, 0.0), (0.0, 45.0),     # cube edges
    ]
    for _ in range(2000):
        pts.append((math.degrees(math.asin(rng.uniform(-1, 1))), rng.uniform(-180, 180)))

    errors = [0.05, 1, 3, 10, 100, 1000, 10000, 100000]
    reqs = [(lat, lon, e) for (lat, lon) in pts for e in errors]
    codes = run_cmd('encode', data=fmt_lines(reqs))
    assert len(codes) == len(reqs)
    for c in codes:
        assert c and all(33 <= ord(ch) <= 126 for ch in c), f"Invalid code: {c!r}"

    # Verify pole and dateline canonicalization
    pole_codes = [c for c, r in zip(codes, reqs) if r[0] == 90.0 and r[2] == 3]
    assert len(set(pole_codes)) == 1, f"Pole codes not canonical: {pole_codes}"
    dl_codes = [c for c, r in zip(codes, reqs) if r[0] == 0.0 and abs(r[1]) == 180.0 and r[2] == 3]
    assert len(set(dl_codes)) == 1, f"Date-line codes not canonical: {dl_codes}"

    decoded = run_cmd('decode', data=fmt_lines((c,) for c in codes))
    assert len(decoded) == len(reqs)

    max_obs = {e: 0.0 for e in errors}
    lens = {e: set() for e in errors}
    for (lat, lon, e), c, line in zip(reqs, codes, decoded):
        x, y = map(float, line.split('\t'))
        assert -90.0 <= x <= 90.0 and -180.0 <= y <= 180.0, f"Out of range: {x}, {y}"
        d = distance(lat, lon, x, y)
        if d > e:
            raise AssertionError(f"Error exceeded for ({lat}, {lon}, e={e}): code={c}, dec=({x},{y}), d={d}")
        if d > max_obs[e]:
            max_obs[e] = d
        lens[e].add(len(c))

    print(f"  [PASS] {len(reqs)} encode/decode round-trips across {len(pts)} points:")
    for e in errors:
        print(f"    err<={e:8g} m -> len={sorted(lens[e])}, max_observed={max_obs[e]:.4f} m")


def benchmark_scale(n, seed=42, n_queries_per_wl=200):
    print(f"\n=== Scale Benchmark: N={n:,} (seed={seed}) ===")
    rng = random.Random(seed)
    tokens_pool = ['coffee', 'ramen', 'rare']
    weights = [80, 19, 1]

    def gen_pt():
        if rng.random() < 0.75:
            return rng.gauss(37.77, 0.03), rng.gauss(-122.42, 0.04)
        return math.degrees(math.asin(rng.uniform(-1, 1))), rng.uniform(-180, 180)

    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'points'
        idx = Path(tmp) / 'index'

        t0 = time.perf_counter()
        with src.open('w') as f:
            for i in range(1, n + 1):
                lat, lon = gen_pt()
                tok = rng.choices(tokens_pool, weights)[0]
                f.write(f"{i}\t{lat:.7f}\t{lon:.7f}\t{tok}\n")
        gen_s = time.perf_counter() - t0

        t0 = time.perf_counter()
        subprocess.run(['./run', 'build', str(src), str(idx)], cwd=ENTRY_DIR, check=True)
        build_s = time.perf_counter() - t0
        idx_bytes = idx.stat().st_size
        src.unlink()
        print(f"  generate: {gen_s:.3f}s | build: {build_s:.4f}s | index: {idx_bytes:,} bytes ({idx_bytes/n:.2f} B/pt)")

        workloads = [
            ("k10_any",        10, -1,       '-'),
            ("k10_common",     10, -1,       'coffee'),
            ("k10_rare",       10, -1,       'rare'),
            ("k10_missing",    10, -1,       'missing'),
            ("r1km_any_k0",     0, 1000,     '-'),
            ("k100_r50km_any",100, 50000,    '-'),
            ("k10_r10Mm_rare", 10, 10000000, 'rare'),
        ]

        # Open persistent query process and measure open + per-query round-trip latency
        t_open0 = time.perf_counter()
        proc = subprocess.Popen(
            ['./run', 'query', str(idx)],
            cwd=ENTRY_DIR,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
            bufsize=1,
        )
        # Send 1 warmup query to measure cold open + first query
        proc.stdin.write("37.77\t-122.42\t1\t-1\t-\n")
        proc.stdin.flush()
        _ = proc.stdout.readline()
        open_ms = (time.perf_counter() - t_open0) * 1000.0
        print(f"  open + first query: {open_ms:.3f} ms")
        print(f"  {'workload':<18} {'p50 (us)':>10} {'p95 (us)':>10} {'p99 (us)':>10} {'mean_hits':>10}")

        for name, k, r, tok in workloads:
            latencies_us = []
            hit_counts = []
            for _ in range(n_queries_per_wl):
                qlat, qlon = gen_pt()
                line = f"{qlat:.7f}\t{qlon:.7f}\t{k}\t{r}\t{tok}\n"
                t1 = time.perf_counter()
                proc.stdin.write(line)
                proc.stdin.flush()
                out = proc.stdout.readline()
                t2 = time.perf_counter()
                latencies_us.append((t2 - t1) * 1e6)
                hit_counts.append(len(out.split()))
            latencies_us.sort()
            p50 = latencies_us[int(0.50 * len(latencies_us))]
            p95 = latencies_us[int(0.95 * len(latencies_us))]
            p99 = latencies_us[int(0.99 * len(latencies_us))]
            mh = statistics.mean(hit_counts)
            print(f"  {name:<18} {p50:10.1f} {p95:10.1f} {p99:10.1f} {mh:10.1f}")

        proc.stdin.close()
        proc.wait()


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--bench', action='store_true', help='Run 100k and 1M scale benchmarks')
    p.add_argument('--bench-100k', action='store_true', help='Run 100k benchmark only')
    args = p.parse_args()

    test_edge_cases()
    test_codec()
    if args.bench or args.bench_100k:
        benchmark_scale(100_000, seed=42, n_queries_per_wl=200)
    if args.bench:
        benchmark_scale(1_000_000, seed=42, n_queries_per_wl=200)


if __name__ == '__main__':
    main()
