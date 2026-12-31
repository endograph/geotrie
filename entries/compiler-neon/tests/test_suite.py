#!/usr/bin/env python3
"""Comprehensive correctness, adversarial, scale, and ablation test suite for compiler-neon."""

import math
import os
import random
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ENTRY_DIR = Path(__file__).resolve().parent.parent
RUN_BIN = ENTRY_DIR / "run"


def distance(a, b, x, y):
    b = -180 if b == 180 else b
    y = -180 if y == 180 else y
    if a == x and (abs(a) == 90 or (b - y) % 360 == 0):
        return 0.0
    if abs(a) == 90 or abs(x) == 90:
        return 6371000 * math.radians(abs(a - x))
    d = math.radians((y - b + 180) % 360 - 180)
    p, q = math.radians(a), math.radians(x)
    h = math.sin((p - q) / 2) ** 2 + math.cos(p) * math.cos(q) * math.sin(d / 2) ** 2
    return 12742000 * math.asin(math.sqrt(min(1.0, h)))


def oracle(rows, query):
    a, b, k, r, term = query
    hits = []
    for i, x, y, t in rows:
        if term == "-" or term == t:
            d = distance(a, b, x, y)
            if r < 0 or d <= r:
                hits.append((d, i))
    return [i for _, i in sorted(hits)[: k or None]]


def run_cmd(args, data="", env=None):
    res = subprocess.run(
        [str(RUN_BIN), *args],
        cwd=ENTRY_DIR,
        input=data,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
        env=env,
        timeout=180,
    )
    return res.stdout.splitlines()


def fmt_lines(rows):
    return "".join("\t".join(map(str, r)) + "\n" for r in rows)


def verify_dataset(name, rows, queries, force_modes=("auto", "bvh", "grid", "flat", "no_token_index")):
    expected = [oracle(rows, q) for q in queries]
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "points"
        src.write_text(fmt_lines(rows))
        for mode in force_modes:
            idx = Path(tmp) / f"index_{mode}"
            env = os.environ.copy()
            env["GEOTRIE_FORCE_LAYOUT"] = mode
            run_cmd(["build", str(src), str(idx)], env=env)
            ans = run_cmd(["query", str(idx)], data=fmt_lines(queries), env=env)
            if len(ans) != len(expected):
                raise AssertionError(f"{name} ({mode}): line count mismatch {len(ans)} != {len(expected)}")
            for q, got_line, exp in zip(queries, ans, expected):
                got = list(map(int, got_line.split()))
                if got != exp:
                    raise AssertionError(f"{name} ({mode}) failed on {q}: expected {exp[:10]}, got {got[:10]}")
    print(f"[PASS] {name}: {len(rows)} pts, {len(queries)} queries across {len(force_modes)} modes")


def test_edge_cases():
    # 1. Empty dataset
    verify_dataset("empty", [], [(0, 0, 10, -1, "-"), (37.77, -122.42, 0, 1000, "coffee")])

    # 2. Single point
    verify_dataset(
        "single_point",
        [(999999999999, 0.0, 180.0, "solo")],
        [
            (0.0, -180.0, 1, 0, "-"),
            (0.0, -180.0, 1, 0, "solo"),
            (0.0, -180.0, 1, 0, "other"),
            (90.0, 0.0, 1, 1000, "-"),
        ],
    )

    # 3. Co-located ties, poles, date line, large 64-bit IDs
    rows = []
    base_id = (1 << 61)
    for i in range(300):
        rows.append((base_id + 300 - i, 37.77, -122.42, "tie" if i % 2 == 0 else "alt"))
    rows.extend([
        (10, 90.0, 0.0, "pole"),
        (11, 90.0, 123.45, "pole"),
        (12, 90.0, -180.0, "pole"),
        (13, -90.0, 45.0, "pole"),
        (14, -90.0, -135.0, "pole"),
        (20, 0.0, 180.0, "dl"),
        (21, 0.0, -180.0, "dl"),
        (22, 0.0, 179.9999, "dl"),
        (23, 0.0, -179.9999, "dl"),
    ])
    queries = [
        (37.77, -122.42, 5, 0, "-"),
        (37.77, -122.42, 5, 0, "tie"),
        (37.77, -122.42, 0, 0, "-"),
        (90.0, -45.0, 10, 0, "-"),
        (90.0, 180.0, 2, 10, "pole"),
        (-90.0, 0.0, 5, 0, "-"),
        (0.0, 180.0, 4, 20, "dl"),
        (0.0, -180.0, 0, 15, "-"),
        (0.0, 0.0, 0, -1, "-"),
    ]
    verify_dataset("poles_dateline_ties", rows, queries)

    # 4. Many distinct tokens (>64 to test bit 63 overflow in token_mask)
    rng = random.Random(777)
    rows = []
    for i in range(1, 3001):
        lat = math.degrees(math.asin(rng.uniform(-1, 1)))
        lon = rng.uniform(-180, 180)
        tok = f"tok{rng.randint(0, 149)}"
        rows.append((i, lat, lon, tok))
    queries = []
    for _ in range(40):
        lat = math.degrees(math.asin(rng.uniform(-1, 1)))
        lon = rng.uniform(-180, 180)
        tok = rng.choice(["-", "tok0", "tok70", "tok149", "missing"])
        k, r = rng.choice([(1, -1), (10, -1), (0, 500000), (20, 2000000)])
        queries.append((lat, lon, k, r, tok))
    verify_dataset("many_tokens_150", rows, queries)


def test_codec_stress():
    rng = random.Random(2026)
    pts = [
        (0.0, 0.0), (0.0, 180.0), (0.0, -180.0),
        (90.0, 0.0), (90.0, 179.999), (-90.0, -179.999),
        (89.99999, 45.0), (-89.99999, -120.0),
        (37.7749, -122.4194), (-33.8688, 151.2093),
    ]
    for _ in range(3000):
        lat = math.degrees(math.asin(rng.uniform(-1, 1)))
        lon = rng.uniform(-180, 180)
        pts.append((lat, lon))

    reqs = [(lat, lon, e) for (lat, lon) in pts for e in (3, 100, 10000)]
    codes = run_cmd(["encode"], data=fmt_lines(reqs))
    assert len(codes) == len(reqs)
    for c in codes:
        assert c and all(33 <= ord(ch) <= 126 for ch in c), f"Invalid code: {c!r}"
    decoded = run_cmd(["decode"], data=fmt_lines((c,) for c in codes))
    assert len(decoded) == len(reqs)

    max_err_seen = {3: 0.0, 100: 0.0, 10000: 0.0}
    lengths = {3: set(), 100: set(), 10000: set()}
    for (a, b, e), code, dec in zip(reqs, codes, decoded):
        x, y = map(float, dec.split("\t"))
        assert -90.0 <= x <= 90.0 and -180.0 <= y <= 180.0
        d = distance(a, b, x, y)
        if d > e:
            raise AssertionError(f"Codec exceeded error: ({a},{b},e={e}) -> {code} -> ({x},{y}) dist={d}")
        max_err_seen[e] = max(max_err_seen[e], d)
        lengths[e].add(len(code))

    print(
        f"[PASS] codec_stress: {len(reqs)} roundtrips | "
        f"lengths={ {k: sorted(v) for k, v in lengths.items()} } | "
        f"max_err={ {k: round(v, 3) for k, v in max_err_seen.items()} }"
    )


def gen_workload(n, dist_type, seed):
    g = random.Random(seed)
    cities = [
        (37.77, -122.42, 0.03, 0.04),
        (35.68, 139.76, 0.05, 0.05),
        (51.51, -0.13, 0.04, 0.06),
        (40.71, -74.01, 0.04, 0.04),
        (-33.87, 151.21, 0.04, 0.04),
    ]

    def pt():
        if dist_type == "city_uniform":
            if g.random() < 0.75:
                return max(-90.0, min(90.0, g.gauss(37.77, 0.03))), g.gauss(-122.42, 0.04)
            return math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)
        elif dist_type == "uniform":
            return math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)
        elif dist_type == "multi_cluster":
            if g.random() < 0.85:
                clat, clon, slat, slon = g.choice(cities)
                return max(-90.0, min(90.0, g.gauss(clat, slat))), g.gauss(clon, slon)
            return math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)
        raise ValueError(dist_type)

    rows = []
    for i in range(1, n + 1):
        x, y = pt()
        tok = g.choices(["coffee", "ramen", "rare"], [80, 19, 1])[0]
        rows.append((i, x, y, tok))

    queries = []
    for _ in range(25):
        for k, r in [(1, -1), (10, -1), (100, 50000), (0, 1000)]:
            for t in ["-", "coffee", "ramen", "rare", "missing"]:
                queries.append((*pt(), k, r, t))
    return rows, queries


def bench_persistent_queries(index_path, queries):
    """Measure persistent process round-trip latency per query (us)."""
    proc = subprocess.Popen(
        [str(RUN_BIN), "query", str(index_path)],
        cwd=ENTRY_DIR,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    # Warmup open + 10 queries
    t0 = time.perf_counter()
    for q in queries[:10]:
        proc.stdin.write("\t".join(map(str, q)) + "\n")
        proc.stdin.flush()
        proc.stdout.readline()
    open_plus_warm = time.perf_counter() - t0

    latencies_us = []
    for q in queries:
        line = "\t".join(map(str, q)) + "\n"
        ts = time.perf_counter()
        proc.stdin.write(line)
        proc.stdin.flush()
        proc.stdout.readline()
        latencies_us.append((time.perf_counter() - ts) * 1e6)

    proc.stdin.close()
    proc.wait()
    latencies_us.sort()
    p50 = latencies_us[len(latencies_us) // 2]
    p95 = latencies_us[int(len(latencies_us) * 0.95)]
    p99 = latencies_us[int(len(latencies_us) * 0.99)]
    return open_plus_warm, p50, p95, p99


def run_benchmarks():
    print("\n=== Scale & Layout Ablation Benchmarks ===")
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        for dist_type in ("city_uniform", "uniform", "multi_cluster"):
            rows, queries = gen_workload(100_000, dist_type, seed=101)
            src = tmp / f"pts_{dist_type}.tsv"
            src.write_text(fmt_lines(rows))
            print(f"\nWorkload: {dist_type} (N=100,000, Q={len(queries)})")
            for mode in ("auto", "bvh", "grid", "no_token_index"):
                idx = tmp / f"idx_{dist_type}_{mode}"
                env = os.environ.copy()
                env["GEOTRIE_FORCE_LAYOUT"] = mode
                t0 = time.perf_counter()
                run_cmd(["build", str(src), str(idx)], env=env)
                build_s = time.perf_counter() - t0
                inspect = run_cmd(["inspect", str(idx)])[0]
                _, p50, p95, p99 = bench_persistent_queries(idx, queries)
                print(
                    f"  mode={mode:14s} build={build_s:.3f}s "
                    f"p50={p50:6.1f}us p95={p95:7.1f}us p99={p99:7.1f}us | {inspect}"
                )

        # 1M scale test (auto mode)
        print("\nWorkload: city_uniform (N=1,000,000)")
        rows_1m, queries_1m = gen_workload(1_000_000, "city_uniform", seed=202)
        src_1m = tmp / "pts_1m.tsv"
        src_1m.write_text(fmt_lines(rows_1m))
        idx_1m = tmp / "idx_1m"
        t0 = time.perf_counter()
        run_cmd(["build", str(src_1m), str(idx_1m)])
        build_s = time.perf_counter() - t0
        inspect_1m = run_cmd(["inspect", str(idx_1m)])[0]
        _, p50, p95, p99 = bench_persistent_queries(idx_1m, queries_1m)
        print(
            f"  mode=auto           build={build_s:.3f}s "
            f"p50={p50:6.1f}us p95={p95:7.1f}us p99={p99:7.1f}us | {inspect_1m}"
        )


if __name__ == "__main__":
    test_edge_cases()
    test_codec_stress()
    if "--bench" in sys.argv:
        run_benchmarks()
