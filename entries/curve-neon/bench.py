#!/usr/bin/env python3
"""Scale & ablation benchmark for entries/curve-neon.

Compares:
  1. Adaptive SAH-Hilbert (our data-optimized space-filling curve)
  2. Standard S2-Hilbert (fixed spherical Hilbert curve)
  3. Standard Morton (2D Z-order curve)
across 100k and 1M skewed urban+global datasets, measuring:
  - Build time, index size, bytes/point, average curve step (locality)
  - Per-query p50 / p95 / p99 latency across query classes (plain, common, rare, missing, radius)
"""
import argparse
import math
from pathlib import Path
import random
import statistics
import subprocess
import tempfile
import time

ENTRY_DIR = Path(__file__).resolve().parent


def gen_dataset(n, seed):
    g = random.Random(seed)
    # Realistic skewed distribution: 75% clustered in 5 metros, 25% global uniform
    metros = [
        (37.77, -122.42, 0.04),
        (40.71, -74.01, 0.06),
        (51.51, -0.13, 0.05),
        (35.68, 139.76, 0.06),
        (-33.87, 151.21, 0.04),
    ]
    tokens = ['coffee', 'ramen', 'rare']
    weights = [80, 19, 1]

    lines = []
    for i in range(1, n + 1):
        if g.random() < 0.75:
            clat, clon, sig = metros[i % len(metros)]
            lat = max(-90.0, min(90.0, g.gauss(clat, sig)))
            lon = ((g.gauss(clon, sig) + 180.0) % 360.0) - 180.0
        else:
            lat = math.degrees(math.asin(g.uniform(-1.0, 1.0)))
            lon = g.uniform(-180.0, 180.0)
        tok = g.choices(tokens, weights=weights)[0]
        lines.append(f'{i}\t{lat:.6f}\t{lon:.6f}\t{tok}\n')
    return ''.join(lines)


def gen_queries(n_per_class, seed):
    g = random.Random(seed + 1)
    metros = [
        (37.77, -122.42, 0.04),
        (40.71, -74.01, 0.06),
        (51.51, -0.13, 0.05),
        (35.68, 139.76, 0.06),
        (-33.87, 151.21, 0.04),
    ]

    def pt():
        if g.random() < 0.75:
            clat, clon, sig = g.choice(metros)
            lat = max(-90.0, min(90.0, g.gauss(clat, sig)))
            lon = ((g.gauss(clon, sig) + 180.0) % 360.0) - 180.0
            return lat, lon
        return math.degrees(math.asin(g.uniform(-1.0, 1.0))), g.uniform(-180.0, 180.0)

    classes = {
        'k10_any': (10, -1, '-'),
        'k10_coffee': (10, -1, 'coffee'),
        'k10_rare': (10, -1, 'rare'),
        'k10_missing': (10, -1, 'missing'),
        'r1km_any': (0, 1000, '-'),
        'k100_r50km_ramen': (100, 50000, 'ramen'),
    }
    out = {}
    for name, (k, r, tok) in classes.items():
        qs = []
        for _ in range(n_per_class):
            lat, lon = pt()
            qs.append(f'{lat:.6f}\t{lon:.6f}\t{k}\t{r}\t{tok}\n')
        out[name] = qs
    return out


def percentile(vals, p):
    s = sorted(vals)
    idx = min(len(s) - 1, int(len(s) * p / 100.0))
    return s[idx]


def bench_mode(pts_file, idx_file, mode, query_classes):
    t0 = time.perf_counter()
    subprocess.run(
        ['./run', 'build', str(pts_file), str(idx_file), f'--mode={mode}'],
        cwd=ENTRY_DIR,
        check=True,
    )
    build_s = time.perf_counter() - t0
    stats_out = subprocess.run(
        ['./run', 'stats', str(idx_file)],
        cwd=ENTRY_DIR,
        text=True,
        stdout=subprocess.PIPE,
        check=True,
    ).stdout.strip()

    # Open persistent query process and time individual round-trips
    t_open = time.perf_counter()
    proc = subprocess.Popen(
        ['./run', 'query', str(idx_file)],
        cwd=ENTRY_DIR,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    # Warm up 1 query to measure open+first-query
    proc.stdin.write('37.77\t-122.42\t1\t-1\t-\n')
    proc.stdin.flush()
    proc.stdout.readline()
    open_ms = (time.perf_counter() - t_open) * 1000.0

    results = {}
    for cname, qs in query_classes.items():
        latencies_us = []
        for q in qs:
            s = time.perf_counter()
            proc.stdin.write(q)
            proc.stdin.flush()
            _ = proc.stdout.readline()
            latencies_us.append((time.perf_counter() - s) * 1e6)
        results[cname] = (
            percentile(latencies_us, 50),
            percentile(latencies_us, 95),
            percentile(latencies_us, 99),
        )

    proc.stdin.close()
    proc.wait()

    # Also measure pure in-process kernel latency via ./run bench
    kernel_results = {}
    for cname, qs in query_classes.items():
        out = subprocess.run(
            ['./run', 'bench', str(idx_file)],
            cwd=ENTRY_DIR,
            input=''.join(qs),
            text=True,
            stdout=subprocess.PIPE,
            check=True,
        ).stdout.strip()
        kernel_results[cname] = out

    return build_s, open_ms, stats_out, results, kernel_results


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--n', type=int, default=100000)
    ap.add_argument('--queries', type=int, default=200)
    ap.add_argument('--seed', type=int, default=42)
    ap.add_argument('--modes', nargs='+', default=['adaptive', 'hilbert', 'morton'])
    args = ap.parse_args()

    print(f'Generating N={args.n:,} points and {args.queries} queries/class...')
    with tempfile.TemporaryDirectory() as tmp:
        pts_file = Path(tmp) / 'points.tsv'
        pts_file.write_text(gen_dataset(args.n, args.seed))
        qclasses = gen_queries(args.queries, args.seed)

        for mode in args.modes:
            idx_file = Path(tmp) / f'index_{mode}.bin'
            build_s, open_ms, stats, res, kres = bench_mode(pts_file, idx_file, mode, qclasses)
            print(f'\n=== MODE: {mode} (N={args.n:,}) ===')
            print(f'  build={build_s:.3f}s  open+1st={open_ms:.2f}ms  {stats}')
            for cname, (p50, p95, p99) in res.items():
                print(f'  {cname:18s} | pipe p50/p95/p99={p50:6.1f}/{p95:6.1f}/{p99:6.1f} us | kernel: {kres[cname]}')


if __name__ == '__main__':
    main()
