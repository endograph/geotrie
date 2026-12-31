#!/usr/bin/env python3
"""Standalone correctness test suite for entries/tree-neon."""
import math
import random
import subprocess
import tempfile
import unittest
from pathlib import Path

ENTRY_DIR = Path(__file__).resolve().parent.parent


def oracle_distance(a, b, x, y):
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


def oracle_query(rows, q):
    a, b, k, r, term = q
    hits = []
    for i, x, y, t in rows:
        if term == "-" or term == t:
            d = oracle_distance(a, b, x, y)
            if r < 0 or d <= r:
                hits.append((d, i))
    hits.sort()
    return [i for _, i in (hits[:k] if k > 0 else hits)]


def format_tsv(rows):
    return "".join("\t".join(map(str, r)) + "\n" for r in rows)


def run_cmd(*args, data=""):
    res = subprocess.run(
        ["./run", *map(str, args)],
        cwd=ENTRY_DIR,
        input=data,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
        timeout=60,
    )
    return res.stdout.splitlines()


class TestTreeNeon(unittest.TestCase):
    def check_dataset(self, rows, queries):
        with tempfile.TemporaryDirectory() as tmp:
            pts = Path(tmp) / "points.tsv"
            idx = Path(tmp) / "index.bin"
            pts.write_text(format_tsv(rows))
            run_cmd("build", pts, idx)
            self.assertTrue(idx.exists())
            pts.unlink()
            # Ensure only a single file was created
            self.assertEqual([p.name for p in Path(tmp).iterdir()], ["index.bin"])

            out = run_cmd("query", idx, data=format_tsv(queries))
            self.assertEqual(len(out), len(queries))
            for q, line in zip(queries, out):
                got = list(map(int, line.split())) if line else []
                exp = oracle_query(rows, q)
                self.assertEqual(got, exp, f"Mismatch for query {q}: got {got[:10]}, exp {exp[:10]}")

    def test_empty_dataset(self):
        self.check_dataset([], [(0.0, 0.0, 10, -1, "-"), (37.77, -122.42, 0, 1000, "coffee")])

    def test_tiny_single_leaf_and_single_token(self):
        rows = [
            (10, 0.0, 180.0, "only"),
            (2, 0.0, -180.0, "only"),
            (30, 90.0, 123.0, "only"),
            (4, 90.0, -45.0, "only"),
            (5, -90.0, 180.0, "only"),
            (6, -90.0, -180.0, "only"),
        ]
        queries = [
            (0.0, 180.0, 0, 0, "-"),
            (0.0, -180.0, 1, 0, "only"),
            (90.0, 0.0, 0, 0, "-"),
            (90.0, 180.0, 1, 0, "only"),
            (-90.0, 42.0, 0, 0, "only"),
            (0.0, 0.0, 0, -1, "-"),
            (0.0, 0.0, 10, -1, "missing"),
        ]
        self.check_dataset(rows, queries)

    def test_64bit_ids_and_duplicates(self):
        big = 10**12
        rows = [
            (big + 50, 37.77, -122.42, "cafe"),
            (big + 10, 37.77, -122.42, "cafe"),
            (big + 30, 37.77, -122.42, "cafe"),
            (big + 20, 37.77, -122.42, "bar"),
        ]
        # Add 150 more points to cross both LEAF_SIZE=32 and TOKEN_TREE_THRESHOLD=128
        rng = random.Random(7)
        for i in range(150):
            rows.append((big + 100 + i, 37.77 + rng.uniform(-0.1, 0.1), -122.42 + rng.uniform(-0.1, 0.1), "cafe"))
        queries = [
            (37.77, -122.42, 2, 0, "-"),
            (37.77, -122.42, 2, 0, "cafe"),
            (37.77, -122.42, 0, 0, "-"),
            (37.77, -122.42, 5, -1, "cafe"),
            (37.77, -122.42, 5, -1, "bar"),
        ]
        self.check_dataset(rows, queries)

    def test_dateline_antipodal_and_many_tokens(self):
        rng = random.Random(99)
        rows = []
        # 500 distinct tokens, including boundary counts 1, 128, 129
        idx = 1
        for _ in range(128):
            rows.append((idx, rng.uniform(-89, 89), rng.uniform(-180, 180), "tok128"))
            idx += 1
        for _ in range(129):
            rows.append((idx, rng.uniform(-89, 89), rng.uniform(-180, 180), "tok129"))
            idx += 1
        for t in range(500):
            rows.append((idx, rng.uniform(-90, 90), rng.uniform(-180, 180), f"t{t}"))
            idx += 1
        # Date-line straddlers
        for lon in [-180.0, -179.999, -179.99, 179.99, 179.999, 180.0]:
            rows.append((idx, 0.0, lon, "seam"))
            idx += 1

        queries = [
            (0.0, 180.0, 0, 2000, "seam"),
            (0.0, -180.0, 3, 2000, "seam"),
            (0.0, 179.9995, 10, 5000, "-"),
            (0.0, 0.0, 10, 20015087, "-"),  # full sphere
            (0.0, 0.0, 10, -1, "tok128"),
            (0.0, 0.0, 10, -1, "tok129"),
            (0.0, 0.0, 0, 10000000, "tok129"),
            (0.0, 0.0, 5, -1, "t250"),
            (0.0, 0.0, 5, -1, "nonexistent"),
        ]
        self.check_dataset(rows, queries)

    def test_streaming_flush(self):
        """Verify query process flushes after every single line (interactive pipe)."""
        rows = [(1, 0.0, 0.0, "a"), (2, 1.0, 1.0, "a")]
        with tempfile.TemporaryDirectory() as tmp:
            pts = Path(tmp) / "p"
            idx = Path(tmp) / "i"
            pts.write_text(format_tsv(rows))
            run_cmd("build", pts, idx)
            proc = subprocess.Popen(
                ["./run", "query", str(idx)],
                cwd=ENTRY_DIR,
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                text=True,
                bufsize=1,
            )
            try:
                proc.stdin.write("0.0\t0.0\t1\t-1\t-\n")
                proc.stdin.flush()
                line1 = proc.stdout.readline().strip()
                self.assertEqual(line1, "1")

                proc.stdin.write("1.0\t1.0\t1\t-1\ta\n")
                proc.stdin.flush()
                line2 = proc.stdout.readline().strip()
                self.assertEqual(line2, "2")
            finally:
                proc.stdin.close()
                proc.stdout.close()
                proc.wait(timeout=5)
                self.assertEqual(proc.returncode, 0)

    def test_encode_decode_stress(self):
        rng = random.Random(2026)
        reqs = [
            (90.0, 0.0, 3), (90.0, 180.0, 3), (90.0, -180.0, 3),
            (-90.0, 0.0, 3), (-90.0, 179.9, 3),
            (0.0, 180.0, 3), (0.0, -180.0, 3),
            (0.0, 179.999999, 3), (0.0, -179.999999, 3),
            (89.9999, 123.456, 3), (-89.9999, -123.456, 3),
        ]
        for _ in range(500):
            lat = math.degrees(math.asin(rng.uniform(-1, 1)))
            lon = rng.uniform(-180, 180)
            for err in (0.1, 3, 100, 10000, 100000):
                reqs.append((lat, lon, err))

        codes = run_cmd("encode", data=format_tsv(reqs))
        self.assertEqual(len(codes), len(reqs))
        for c in codes:
            self.assertTrue(len(c) > 0)
            self.assertTrue(all(33 <= ord(ch) <= 126 for ch in c), f"Bad code: {c!r}")

        decoded = run_cmd("decode", data="".join(c + "\n" for c in codes))
        self.assertEqual(len(decoded), len(reqs))
        for (lat, lon, err), c, line in zip(reqs, codes, decoded):
            dlat, dlon = map(float, line.split("\t"))
            self.assertTrue(-90.0 <= dlat <= 90.0)
            self.assertTrue(-180.0 <= dlon <= 180.0)
            dist = oracle_distance(lat, lon, dlat, dlon)
            self.assertLessEqual(
                dist, err,
                f"Exceeded error: ({lat}, {lon}, err={err}) -> {c} -> ({dlat}, {dlon}), dist={dist}"
            )


if __name__ == "__main__":
    unittest.main()
