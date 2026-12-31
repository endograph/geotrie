#!/usr/bin/env python3
"""Scaling benchmark for entries/tree-neon (100k and 1M points)."""
import argparse
import math
import random
import re
import statistics
import subprocess
import tempfile
import time
from pathlib import Path

ENTRY_DIR = Path(__file__).resolve().parent


def pct(vals, p):
    if not vals:
        return 0.0
    s = sorted(vals)
    idx = min(len(s) - 1, int(math.ceil(p / 100.0 * len(s))) - 1)
    return s[max(0, idx)]


def generate_points(n, seed, path):
    rng = random.Random(seed)
    lines = []
    for i in range(1, n + 1):
        if rng.random() < 0.75:
            lat = max(-90.0, min(90.0, rng.gauss(37.77, 0.03)))
            lon = max(-180.0, min(180.0, rng.gauss(-122.42, 0.04)))
        else:
            lat = math.degrees(math.asin(rng.uniform(-1.0, 1.0)))
            lon = rng.uniform(-180.0, 180.0)
        if i <= 40:
            tok = "tiny"
        else:
            r = rng.random()
            tok = "coffee" if r < 0.80 else ("ramen" if r < 0.99 else "rare")
        lines.append(f"{i}\t{lat:.7f}\t{lon:.7f}\t{tok}\n")
    path.write_text("".join(lines))


def run_build_with_rss(pts_path, idx_path):
    t0 = time.perf_counter()
    res = subprocess.run(
        ["/usr/bin/time", "-l", str(ENTRY_DIR / "run"), "build", str(pts_path), str(idx_path)],
        cwd=ENTRY_DIR,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        check=True,
    )
    dt = time.perf_counter() - t0
    m = re.search(r"(\d+)\s+maximum resident set size", res.stderr)
    rss_bytes = int(m.group(1)) if m else 0
    return dt, rss_bytes


def bench_queries(idx_path, n_queries=200, seed=101):
    rng = random.Random(seed)

    def rand_pt():
        if rng.random() < 0.75:
            return max(-90.0, min(90.0, rng.gauss(37.77, 0.03))), max(-180.0, min(180.0, rng.gauss(-122.42, 0.04)))
        return math.degrees(math.asin(rng.uniform(-1.0, 1.0))), rng.uniform(-180.0, 180.0)

    workloads = [
        ("all_k1", 1, -1, "-"),
        ("all_k10", 10, -1, "-"),
        ("common_k10", 10, -1, "coffee"),
        ("medium_k10", 10, -1, "ramen"),
        ("rare_k10", 10, -1, "rare"),
        ("tiny_k10", 10, -1, "tiny"),
        ("missing_k10", 10, -1, "missing"),
        ("range_1km", 0, 1000, "-"),
        ("range_50km_k100", 100, 50000, "ramen"),
    ]

    # Measure cold open + first query
    t_open = time.perf_counter()
    proc = subprocess.Popen(
        [str(ENTRY_DIR / "run"), "query", str(idx_path)],
        cwd=ENTRY_DIR,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    proc.stdin.write("37.77\t-122.42\t1\t-1\t-\n")
    proc.stdin.flush()
    _ = proc.stdout.readline()
    open_ms = (time.perf_counter() - t_open) * 1000.0

    # Warmup
    for _ in range(20):
        lat, lon = rand_pt()
        proc.stdin.write(f"{lat:.7f}\t{lon:.7f}\t10\t-1\t-\n")
        proc.stdin.flush()
        _ = proc.stdout.readline()

    results = {}
    for name, k, r, tok in workloads:
        latencies_us = []
        pts = [rand_pt() for _ in range(n_queries)]
        for lat, lon in pts:
            line = f"{lat:.7f}\t{lon:.7f}\t{k}\t{r}\t{tok}\n"
            t0 = time.perf_counter()
            proc.stdin.write(line)
            proc.stdin.flush()
            _ = proc.stdout.readline()
            latencies_us.append((time.perf_counter() - t0) * 1e6)
        results[name] = (pct(latencies_us, 50), pct(latencies_us, 95), pct(latencies_us, 99))

    proc.stdin.close()
    proc.stdout.close()
    proc.stderr.close()
    proc.wait(timeout=10)
    return open_ms, results


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--sizes", type=int, nargs="+", default=[100000, 1000000])
    parser.add_argument("--queries", type=int, default=200)
    args = parser.parse_args()

    t0 = time.perf_counter()
    subprocess.run([str(ENTRY_DIR / "prepare")], cwd=ENTRY_DIR, check=True)
    print(f"prepare: {time.perf_counter() - t0:.3f}s")

    for n in args.sizes:
        with tempfile.TemporaryDirectory() as tmp:
            pts = Path(tmp) / "points.tsv"
            idx = Path(tmp) / "index.bin"
            generate_points(n, 42, pts)
            build_s, rss_b = run_build_with_rss(pts, idx)
            idx_bytes = idx.stat().st_size
            pts.unlink()
            open_ms, wl = bench_queries(idx, n_queries=args.queries)
            print(f"\n=== N = {n:,} ===")
            print(f"build: {build_s:.3f}s | peak RSS: {rss_b / (1024*1024):.1f} MiB | index: {idx_bytes:,} B ({idx_bytes/n:.2f} B/pt) | open+1st: {open_ms:.2f} ms")
            print(f"{'workload':18s} {'p50 (us)':>10s} {'p95 (us)':>10s} {'p99 (us)':>10s}")
            for name, (p50, p95, p99) in wl.items():
                print(f"{name:18s} {p50:10.1f} {p95:10.1f} {p99:10.1f}")


if __name__ == "__main__":
    main()
