#!/usr/bin/env python3
"""Comprehensive correctness and benchmark suite for entries/trie-neon."""
import argparse
import math
import os
from pathlib import Path
import random
import statistics
import subprocess
import sys
import tempfile
import time

ENTRY_DIR = Path(__file__).resolve().parent.parent
RUN_BIN = ENTRY_DIR / "run"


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
        if term == "-" or term == t:
            d = distance(a, b, x, y)
            if r < 0 or d <= r:
                hits.append((d, i))
    return [i for _, i in sorted(hits)[: k or None]]


def run_cmd(args, data=""):
    res = subprocess.run(
        [str(RUN_BIN), *args],
        cwd=ENTRY_DIR,
        input=data,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
        timeout=180,
    )
    return res.stdout.splitlines()


def fmt_lines(rows):
    return "".join("\t".join(map(str, r)) + "\n" for r in rows)


def test_edge_cases():
    print("[test] edge cases (poles, antimeridian, duplicates, ties, empty, 64-bit IDs)...")
    # 1. Empty index
    with tempfile.TemporaryDirectory() as tmp:
        pts, idx = Path(tmp) / "pts", Path(tmp) / "idx"
        pts.write_text("")
        run_cmd(["build", str(pts), str(idx)])
        ans = run_cmd(["query", str(idx)], fmt_lines([(0, 0, 10, -1, "-"), (0, 0, 0, 1000, "coffee")]))
        assert ans == ["", ""], f"empty index failed: {ans}"

    # 2. Adversarial points: poles, date line, antipodes, 100 identical coords, large 64-bit IDs
    big = (1 << 60) + 12345
    rows = [
        (big + 2, 0.0, 180.0, "seam"),
        (big + 1, 0.0, -180.0, "seam"),
        (10, 90.0, 123.45, "pole"),
        (5, 90.0, -45.67, "pole"),
        (20, -90.0, 180.0, "pole"),
        (15, -90.0, 0.0, "pole"),
        (30, 0.0, 179.99999, "seam"),
        (31, 0.0, -179.99999, "seam"),
        (40, 0.0, 0.0, "antipode"),
        (41, 0.0, 180.0, "antipode"),
    ]
    # 100 identical points to force a >LEAF_SIZE single-key leaf
    for i in range(100):
        rows.append((1000 + (99 - i), 37.7749, -122.4194, "dup" if i % 2 == 0 else "dup2"))

    queries = [
        (0.0, 180.0, 0, 0.0, "-"),
        (0.0, -180.0, 2, 0.0, "seam"),
        (0.0, 179.999995, 10, 5.0, "-"),
        (90.0, 0.0, 0, 0.0, "-"),
        (90.0, 99.0, 1, 0.0, "pole"),
        (-90.0, -99.0, 2, 0.0, "pole"),
        (90.0, 0.0, 0, -1.0, "pole"),
        (37.7749, -122.4194, 10, 0.0, "-"),
        (37.7749, -122.4194, 0, 0.0, "dup"),
        (37.7749, -122.4194, 5, 0.0, "dup2"),
        (0.0, 0.0, 0, -1.0, "-"),
        (0.0, 0.0, 10, 100.0, "nonexistent"),
    ]

    with tempfile.TemporaryDirectory() as tmp:
        pts, idx = Path(tmp) / "pts", Path(tmp) / "idx"
        pts.write_text(fmt_lines(rows))
        run_cmd(["build", str(pts), str(idx)])
        ans = run_cmd(["query", str(idx)], fmt_lines(queries))
        for q, line in zip(queries, ans, strict=True):
            exp = oracle(rows, q)
            got = list(map(int, line.split()))
            assert got == exp, f"query {q}: expected {exp[:10]}, got {got[:10]}"
    print("  OK")


def test_encode_decode():
    print("[test] encode/decode bounds, canonicalization, and prefix ordering...")
    rng = random.Random(2026)
    test_pts = [
        (0.0, 0.0), (0.0, 180.0), (0.0, -180.0),
        (90.0, 0.0), (90.0, 137.5), (-90.0, -42.0),
        (45.0, 45.0), (-45.0, -135.0),
        # Cube corners: lat = +/- atan(1/sqrt(2)) ~= +/- 35.264389682754654, lon = +/-45, +/-135
        (35.264389682754654, 45.0), (35.264389682754654, 135.0),
        (-35.264389682754654, -45.0), (-35.264389682754654, -135.0),
        # Cube face edges
        (0.0, 45.0), (0.0, -45.0), (0.0, 135.0), (0.0, -135.0),
        (45.0, 0.0), (-45.0, 180.0),
    ]
    for _ in range(1000):
        lat = math.degrees(math.asin(rng.uniform(-1.0, 1.0)))
        lon = rng.uniform(-180.0, 180.0)
        test_pts.append((lat, lon))

    requests = [(lat, lon, e) for lat, lon in test_pts for e in (3, 100, 10000)]
    codes = run_cmd(["encode"], fmt_lines(requests))
    assert len(codes) == len(requests)
    for c in codes:
        assert c and all(33 <= ord(ch) <= 126 for ch in c), f"bad code: {c!r}"
    decoded = run_cmd(["decode"], fmt_lines((c,) for c in codes))
    max_err_seen = {3: 0.0, 100: 0.0, 10000: 0.0}
    lengths = {3: [], 100: [], 10000: []}
    for (lat, lon, e), c, line in zip(requests, codes, decoded, strict=True):
        dlat, dlon = map(float, line.split("\t"))
        assert -90.0 <= dlat <= 90.0 and -180.0 <= dlon <= 180.0
        err = distance(lat, lon, dlat, dlon)
        assert err <= e, f"exceeded error {e}: got {err} for {(lat, lon)} -> {c} -> {(dlat, dlon)}"
        max_err_seen[e] = max(max_err_seen[e], err)
        lengths[e].append(len(c))

    # Verify canonicalization: (0, 180) and (0, -180) produce identical codes; poles too.
    canon = run_cmd(
        ["encode"],
        fmt_lines([(0.0, 180.0, 3), (0.0, -180.0, 3), (90.0, 10.0, 3), (90.0, -170.0, 3)]),
    )
    assert canon[0] == canon[1], f"date line not canonical: {canon[:2]}"
    assert canon[2] == canon[3], f"pole not canonical: {canon[2:]}"

    # Verify prefix property: 10km code is exact prefix of 100m code, which is prefix of 3m code!
    for i in range(0, len(codes), 3):
        c3, c100, c10k = codes[i], codes[i + 1], codes[i + 2]
        assert c3.startswith(c100) and c100.startswith(c10k), (c3, c100, c10k)

    print(
        f"  OK ({len(requests)} codes) max_err={ {k: round(v, 2) for k, v in max_err_seen.items()} } "
        f"mean_len={ {k: round(statistics.mean(v), 2) for k, v in lengths.items()} }"
    )


def test_distribution_shift():
    print("[test] distribution shift (globally common / locally absent, multi-cluster)...")
    rng = random.Random(777)
    rows = []
    # Cluster A (San Francisco): 2000 points, tokens coffee/ramen
    for i in range(1, 2001):
        lat = max(-90.0, min(90.0, rng.gauss(37.77, 0.05)))
        lon = max(-180.0, min(180.0, rng.gauss(-122.42, 0.05)))
        rows.append((i, lat, lon, "coffee" if i % 5 != 0 else "ramen"))
    # Cluster B (Tokyo): 2000 points, token sushi (globally common, absent in SF!)
    for i in range(2001, 4001):
        lat = max(-90.0, min(90.0, rng.gauss(35.68, 0.05)))
        lon = max(-180.0, min(180.0, rng.gauss(139.76, 0.05)))
        rows.append((i, lat, lon, "sushi"))
    # Uniform rare: 20 points
    for i in range(4001, 4021):
        lat = math.degrees(math.asin(rng.uniform(-1.0, 1.0)))
        lon = rng.uniform(-180.0, 180.0)
        rows.append((i, lat, lon, "rare"))
    rng.shuffle(rows)

    queries = [
        (37.77, -122.42, 10, 50000, "sushi"),   # globally common, locally absent -> empty
        (37.77, -122.42, 10, -1, "sushi"),      # nearest Tokyo points from SF
        (35.68, 139.76, 10, 5000, "coffee"),    # locally absent
        (35.68, 139.76, 5, -1, "rare"),
        (37.77, -122.42, 0, 2000, "ramen"),
        (35.68, 139.76, 20, -1, "-"),
    ]
    with tempfile.TemporaryDirectory() as tmp:
        pts, idx = Path(tmp) / "pts", Path(tmp) / "idx"
        pts.write_text(fmt_lines(rows))
        run_cmd(["build", str(pts), str(idx)])
        ans = run_cmd(["query", str(idx)], fmt_lines(queries))
        for q, line in zip(queries, ans, strict=True):
            exp = oracle(rows, q)
            got = list(map(int, line.split()))
            assert got == exp, f"shift query {q}: expected {exp[:10]}, got {got[:10]}"
    print("  OK")


def benchmark(n, num_queries, seed):
    print(f"\n[bench] N={n:,}, queries={num_queries} per workload, seed={seed}")
    rng = random.Random(seed)
    with tempfile.TemporaryDirectory() as tmp:
        pts, idx = Path(tmp) / "pts", Path(tmp) / "idx"
        # Generate points directly to file to keep Python memory modest
        t_gen = time.perf_counter()
        with pts.open("w") as f:
            for i in range(1, n + 1):
                if rng.random() < 0.75:
                    lat = max(-90.0, min(90.0, rng.gauss(37.77, 0.03)))
                    lon = max(-180.0, min(180.0, rng.gauss(-122.42, 0.04)))
                else:
                    lat = math.degrees(math.asin(rng.uniform(-1.0, 1.0)))
                    lon = rng.uniform(-180.0, 180.0)
                r = rng.random()
                tok = "coffee" if r < 0.80 else ("ramen" if r < 0.99 else "rare")
                f.write(f"{i}\t{lat:.7f}\t{lon:.7f}\t{tok}\n")
        gen_s = time.perf_counter() - t_gen
        raw_bytes = pts.stat().st_size

        t0 = time.perf_counter()
        run_cmd(["build", str(pts), str(idx)])
        build_s = time.perf_counter() - t0
        idx_bytes = idx.stat().st_size
        pts.unlink()
        print(
            f"  gen={gen_s:.2f}s raw={raw_bytes:,}B | build={build_s:.3f}s "
            f"index={idx_bytes:,}B ({idx_bytes / n:.2f} B/pt)"
        )

        # Open persistent query process and measure open + per-query round-trip latency
        t_open = time.perf_counter()
        proc = subprocess.Popen(
            [str(RUN_BIN), "query", str(idx)],
            cwd=ENTRY_DIR,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
            bufsize=1,
        )
        # Warmup / open check
        proc.stdin.write("37.77\t-122.42\t1\t-1\tmissing\n")
        proc.stdin.flush()
        _ = proc.stdout.readline()
        open_ms = (time.perf_counter() - t_open) * 1000.0
        print(f"  open + first-query round-trip: {open_ms:.2f} ms")

        workloads = [
            ("k=10 plain (-)", 10, -1, "-"),
            ("k=10 common (coffee)", 10, -1, "coffee"),
            ("k=10 rare (rare)", 10, -1, "rare"),
            ("k=10 missing", 10, -1, "missing"),
            ("k=100 r=50km (-)", 100, 50000, "-"),
            ("k=0 r=1km (-)", 0, 1000, "-"),
        ]
        for label, k, rad, tok in workloads:
            latencies_us = []
            for _ in range(num_queries):
                if rng.random() < 0.75:
                    qlat = max(-90.0, min(90.0, rng.gauss(37.77, 0.03)))
                    qlon = max(-180.0, min(180.0, rng.gauss(-122.42, 0.04)))
                else:
                    qlat = math.degrees(math.asin(rng.uniform(-1.0, 1.0)))
                    qlon = rng.uniform(-180.0, 180.0)
                qline = f"{qlat:.7f}\t{qlon:.7f}\t{k}\t{rad}\t{tok}\n"
                ts = time.perf_counter()
                proc.stdin.write(qline)
                proc.stdin.flush()
                _ = proc.stdout.readline()
                latencies_us.append((time.perf_counter() - ts) * 1e6)
            latencies_us.sort()
            p50 = latencies_us[len(latencies_us) // 2]
            p95 = latencies_us[int(len(latencies_us) * 0.95)]
            p99 = latencies_us[int(len(latencies_us) * 0.99)]
            print(f"  {label:22s}: p50={p50:7.1f} us  p95={p95:7.1f} us  p99={p99:7.1f} us")

        proc.stdin.close()
        proc.wait(timeout=10)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--bench", action="store_true", help="Run 100k and 1M scale benchmarks")
    p.add_argument("--bench-n", type=int, default=0, help="Run single benchmark at N points")
    args = p.parse_args()

    test_edge_cases()
    test_encode_decode()
    test_distribution_shift()

    if args.bench_n > 0:
        benchmark(args.bench_n, 200, 42)
    elif args.bench:
        benchmark(100_000, 200, 42)
        benchmark(1_000_000, 200, 42)


if __name__ == "__main__":
    main()
