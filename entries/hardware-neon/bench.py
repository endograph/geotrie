#!/usr/bin/env python3
"""Scale & latency benchmark for entries/hardware-neon (100k and 1M points)."""
import argparse
import math
import os
import random
import statistics
import subprocess
import tempfile
import time
from pathlib import Path

ENTRY = Path(__file__).resolve().parent


def gen_dataset(n, seed):
    g = random.Random(seed)
    lines = []
    # 75% city cluster (SF), 25% uniform sphere; Zipf-like tokens: 80% coffee, 19% ramen, 1% rare
    tokens = ['coffee', 'ramen', 'rare']
    weights = [80, 19, 1]
    for i in range(1, n + 1):
        if g.random() < 0.75:
            lat = max(-90.0, min(90.0, g.gauss(37.77, 0.03)))
            lon = g.gauss(-122.42, 0.04)
            if lon > 180.0:
                lon -= 360.0
            elif lon < -180.0:
                lon += 360.0
        else:
            lat = math.degrees(math.asin(g.uniform(-1.0, 1.0)))
            lon = g.uniform(-180.0, 180.0)
        tok = g.choices(tokens, weights)[0]
        lines.append(f"{i}\t{lat:.7f}\t{lon:.7f}\t{tok}\n")
    return lines


def gen_queries(seed, per_workload=200):
    g = random.Random(seed + 1)
    def pt():
        if g.random() < 0.75:
            return max(-90.0, min(90.0, g.gauss(37.77, 0.03))), g.gauss(-122.42, 0.04)
        return math.degrees(math.asin(g.uniform(-1.0, 1.0))), g.uniform(-180.0, 180.0)

    workloads = [
        ("k=1, all", 1, -1, "-"),
        ("k=10, all", 10, -1, "-"),
        ("k=10, coffee (80%)", 10, -1, "coffee"),
        ("k=10, ramen (19%)", 10, -1, "ramen"),
        ("k=10, rare (1%)", 10, -1, "rare"),
        ("k=10, missing", 10, -1, "missing"),
        ("k=100, r=50km, all", 100, 50000, "-"),
        ("k=0, r=1km, all", 0, 1000, "-"),
    ]
    out = {}
    for name, k, r, tok in workloads:
        qs = []
        for _ in range(per_workload):
            lat, lon = pt()
            qs.append(f"{lat:.7f}\t{lon:.7f}\t{k}\t{r}\t{tok}\n")
        out[name] = qs
    return out


def pct(vals, p):
    s = sorted(vals)
    idx = min(len(s) - 1, max(0, int(len(s) * p)))
    return s[idx]


def bench_scale(n, seed=42, per_workload=200):
    print(f"\n=== Benchmark N={n:,} (seed={seed}) ===")
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "points.tsv"
        idx = Path(tmp) / "index.gthw"
        t0 = time.perf_counter()
        with open(src, "w") as f:
            f.writelines(gen_dataset(n, seed))
        gen_s = time.perf_counter() - t0
        src_bytes = src.stat().st_size

        # Build with /usr/bin/time -l to capture peak RSS on macOS
        t0 = time.perf_counter()
        res = subprocess.run(
            ["/usr/bin/time", "-l", "./run", "build", str(src), str(idx)],
            cwd=ENTRY,
            stderr=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
            check=True,
        )
        build_s = time.perf_counter() - t0
        idx_bytes = idx.stat().st_size
        peak_rss = 0
        for line in res.stderr.splitlines():
            if "maximum resident set size" in line:
                peak_rss = int(line.strip().split()[0])
        print(f"input: {src_bytes/1e6:.2f} MB (gen {gen_s:.2f}s)")
        print(f"build: {build_s:.4f} s | index: {idx_bytes:,} B ({idx_bytes/n:.2f} B/pt) | build peak RSS: {peak_rss/1e6:.2f} MB")

        # Measure process open + first query latency
        t0 = time.perf_counter()
        proc = subprocess.Popen(
            ["./run", "query", str(idx)],
            cwd=ENTRY,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
        )
        proc.stdin.write("37.77\t-122.42\t1\t-1\t-\n")
        proc.stdin.flush()
        _ = proc.stdout.readline()
        open_first_ms = (time.perf_counter() - t0) * 1000.0
        print(f"process open + 1st query: {open_first_ms:.2f} ms")

        workloads = gen_queries(seed, per_workload=per_workload)
        print(f"{'workload':<22} {'p50 us':>9} {'p95 us':>9} {'p99 us':>9} {'qps':>10}")
        for name, qs in workloads.items():
            # Warmup 10 queries
            for q in qs[:10]:
                proc.stdin.write(q)
                proc.stdin.flush()
                _ = proc.stdout.readline()
            lat_us = []
            t_all = time.perf_counter()
            for q in qs:
                ts = time.perf_counter()
                proc.stdin.write(q)
                proc.stdin.flush()
                _ = proc.stdout.readline()
                lat_us.append((time.perf_counter() - ts) * 1e6)
            tot_s = time.perf_counter() - t_all
            print(
                f"{name:<22} {pct(lat_us, 0.50):9.1f} {pct(lat_us, 0.95):9.1f} "
                f"{pct(lat_us, 0.99):9.1f} {len(qs)/tot_s:10.0f}"
            )

        proc.stdin.close()
        proc.wait()

        # Also measure batch throughput (no Python per-line pipe round-trip overhead)
        batch_qs = workloads["k=10, all"] * 5  # 1000 queries
        batch_in = "".join(batch_qs)
        t0 = time.perf_counter()
        res_q = subprocess.run(
            ["/usr/bin/time", "-l", "./run", "query", str(idx)],
            cwd=ENTRY,
            input=batch_in,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=True,
        )
        batch_s = time.perf_counter() - t0
        q_rss = 0
        for line in res_q.stderr.splitlines():
            if "maximum resident set size" in line:
                q_rss = int(line.strip().split()[0])
        print(f"batch 1000x (k=10, all): {batch_s*1000:.2f} ms ({batch_s*1e6/len(batch_qs):.1f} us/q) | query peak RSS: {q_rss/1e6:.2f} MB")


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--sizes", nargs="+", type=int, default=[100000, 1000000])
    args = p.parse_args()
    for sz in args.sizes:
        bench_scale(sz)
