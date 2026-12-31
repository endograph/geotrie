#!/usr/bin/env python3
"""Comprehensive test suite for entries/hardware-neon."""
import math
import random
import subprocess
import tempfile
import unittest
from pathlib import Path

ENTRY = Path(__file__).resolve().parent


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


def oracle_query(rows, query):
    a, b, k, r, term = query
    hits = []
    for i, x, y, t in rows:
        if term == '-' or term == t:
            d = oracle_distance(a, b, x, y)
            if r < 0 or d <= r:
                hits.append((d, i))
    return [i for _, i in sorted(hits)[: k or None]]


def run_cmd(*args, data=''):
    res = subprocess.run(
        ['./run', *args],
        cwd=ENTRY,
        input=data,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
        timeout=120,
    )
    return res.stdout.splitlines()


def fmt_lines(rows):
    return ''.join('\t'.join(map(str, r)) + '\n' for r in rows)


class HardwareNeonTests(unittest.TestCase):
    def test_poles_dateline_duplicates_and_ties(self):
        rows = [
            (100, 0.0, 180.0, 'a'),
            (50, 0.0, -180.0, 'a'),
            (200, 90.0, 45.0, 'pole'),
            (10, 90.0, -120.0, 'pole'),
            (300, -90.0, 0.0, 'pole'),
            (20, -90.0, 179.5, 'pole'),
            (999999999999, 37.77, -122.42, 'big'),  # 64-bit ID!
            (888888888888, 37.77, -122.42, 'big'),
            (7, 0.0, 179.9999, 'edge'),
            (8, 0.0, -179.9999, 'edge'),
        ]
        queries = [
            (0.0, 180.0, 0, 0.0, '-'),
            (0.0, -180.0, 1, 0.0, '-'),
            (0.0, 180.0, 0, 50.0, '-'),
            (90.0, 0.0, 0, 0.0, '-'),
            (90.0, 180.0, 1, 0.0, 'pole'),
            (-90.0, -45.0, 0, 0.0, 'pole'),
            (90.0, 0.0, 0, 20015087.0, '-'),  # antipode
            (37.77, -122.42, 0, 0.0, 'big'),
            (37.77, -122.42, 1, 0.0, 'big'),
            (37.77, -122.42, 999999999, -1, '-'),  # huge k
            (0.0, 0.0, 5, 10.0, '-'),  # no hits
            (0.0, 0.0, 5, -1, 'nonexistent'),
        ]
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / 'pts'
            idx = Path(tmp) / 'idx'
            src.write_text(fmt_lines(rows))
            run_cmd('build', str(src), str(idx))
            out = run_cmd('query', str(idx), data=fmt_lines(queries))
            self.assertEqual(len(out), len(queries))
            for q, line in zip(queries, out):
                got = list(map(int, line.split()))
                exp = oracle_query(rows, q)
                self.assertEqual(got, exp, f"Mismatch on query {q}: got {got}, expected {exp}")

    def test_single_token_alias_and_empty(self):
        with tempfile.TemporaryDirectory() as tmp:
            # Empty dataset
            src = Path(tmp) / 'empty'
            idx = Path(tmp) / 'empty.idx'
            src.write_text('')
            run_cmd('build', str(src), str(idx))
            out = run_cmd('query', str(idx), data='0\t0\t10\t-1\t-\n0\t0\t10\t-1\ta\n')
            self.assertEqual(out, ['', ''])

            # Single token covering 100% of 1500 points (triggers TOKEN_ALIAS_GLOBAL + QBVH)
            g = random.Random(7)
            rows = [(i, g.uniform(-90, 90), g.uniform(-180, 180), 'only') for i in range(1, 1501)]
            src.write_text(fmt_lines(rows))
            run_cmd('build', str(src), str(idx))
            queries = [
                (10.0, 20.0, 10, -1, '-'),
                (10.0, 20.0, 10, -1, 'only'),
                (10.0, 20.0, 10, -1, 'other'),
                (10.0, 20.0, 0, 500000, 'only'),
            ]
            out = run_cmd('query', str(idx), data=fmt_lines(queries))
            for q, line in zip(queries, out):
                self.assertEqual(list(map(int, line.split())), oracle_query(rows, q))

    def test_many_duplicates_and_token_regimes(self):
        # Test 2000 identical coordinates + rare/medium/common tokens + locally absent token
        g = random.Random(99)
        rows = []
        # 2000 identical points at SF
        for i in range(1, 2001):
            rows.append((i, 37.77, -122.42, 'dup'))
        # 3000 points in Tokyo with 'tokyo' token (globally common, absent in SF!)
        for i in range(2001, 5001):
            rows.append((i, g.gauss(35.68, 0.05), g.gauss(139.76, 0.05), 'tokyo'))
        # 500 points uniformly with 'rare'
        for i in range(5001, 5501):
            rows.append((i, math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180), 'rare'))
        g.shuffle(rows)

        queries = [
            (37.77, -122.42, 5, 0.0, 'dup'),
            (37.77, -122.42, 10, 1000.0, 'tokyo'),  # locally absent!
            (37.77, -122.42, 10, -1, 'tokyo'),      # globally common, far away
            (37.77, -122.42, 10, -1, 'rare'),       # flat scan token
            (35.68, 139.76, 20, 5000.0, '-'),
            (35.68, 139.76, 0, 2000.0, 'tokyo'),
        ]
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / 'pts'
            idx = Path(tmp) / 'idx'
            src.write_text(fmt_lines(rows))
            run_cmd('build', str(src), str(idx))
            out = run_cmd('query', str(idx), data=fmt_lines(queries))
            for q, line in zip(queries, out):
                self.assertEqual(list(map(int, line.split())), oracle_query(rows, q))

    def test_encode_decode_stress(self):
        g = random.Random(1234)
        pts = [
            (0.0, 0.0), (0.0, 90.0), (0.0, -90.0), (0.0, 180.0), (0.0, -180.0),
            (90.0, 0.0), (90.0, 137.0), (-90.0, -42.0),
            (45.0, 45.0), (-45.0, -135.0), (35.26438968, 45.0), (-35.26438968, 135.0),  # cube corners!
            (0.0, 45.0), (0.0, -45.0), (45.0, 0.0), (45.0, 180.0),  # cube edges!
        ]
        for _ in range(2000):
            pts.append((math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)))

        reqs = [(lat, lon, e) for lat, lon in pts for e in (3, 100, 10000)]
        codes = run_cmd('encode', data=fmt_lines(reqs))
        self.assertEqual(len(codes), len(reqs))
        for (lat, lon, e), c in zip(reqs, codes):
            self.assertTrue(len(c) > 0 and all(33 <= ord(ch) <= 126 for ch in c))
            if e == 3:
                self.assertEqual(len(c), 7)
            elif e == 100:
                self.assertEqual(len(c), 6)
            elif e == 10000:
                self.assertEqual(len(c), 4)

        decoded = run_cmd('decode', data='\n'.join(codes) + '\n')
        self.assertEqual(len(decoded), len(reqs))
        max_seen = {3: 0.0, 100: 0.0, 10000: 0.0}
        for (lat, lon, e), c, line in zip(reqs, codes, decoded):
            dlat, dlon = map(float, line.split('\t'))
            self.assertTrue(-90.0 <= dlat <= 90.0)
            self.assertTrue(-180.0 <= dlon <= 180.0)
            err = oracle_distance(lat, lon, dlat, dlon)
            if err > max_seen[e]:
                max_seen[e] = err
            self.assertLessEqual(err, e, f"Error {err} > {e} for ({lat}, {lon}) -> {c} -> ({dlat}, {dlon})")
        print(f"encode/decode stress PASS ({len(reqs)} codes): max observed error = {max_seen}")

    def test_streaming_flush(self):
        # Verify interactive line-by-line flushing over pipes (no deadlock)
        rows = [(1, 37.77, -122.42, 'coffee'), (2, 37.78, -122.41, 'ramen')]
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / 'pts'
            idx = Path(tmp) / 'idx'
            src.write_text(fmt_lines(rows))
            run_cmd('build', str(src), str(idx))
            proc = subprocess.Popen(
                ['./run', 'query', str(idx)],
                cwd=ENTRY,
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                text=True,
            )
            try:
                proc.stdin.write('37.77\t-122.42\t1\t-1\t-\n')
                proc.stdin.flush()
                line1 = proc.stdout.readline().strip()
                self.assertEqual(line1, '1')

                proc.stdin.write('37.77\t-122.42\t1\t-1\tramen\n')
                proc.stdin.flush()
                line2 = proc.stdout.readline().strip()
                self.assertEqual(line2, '2')

                proc.stdin.close()
                proc.stdout.close()
                proc.wait(timeout=5)
                self.assertEqual(proc.returncode, 0)
            finally:
                if proc.poll() is None:
                    proc.kill()


if __name__ == '__main__':
    unittest.main()
