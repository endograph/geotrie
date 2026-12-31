#!/usr/bin/env python3
"""Comprehensive correctness and edge-case test suite for entries/curve-neon."""
import math
from pathlib import Path
import random
import subprocess
import sys
import tempfile

ENTRY_DIR = Path(__file__).resolve().parent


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
        if term == '-' or term == t:
            d = distance(a, b, x, y)
            if r < 0 or d <= r:
                hits.append((d, i))
    return [i for _, i in sorted(hits)[:k or None]]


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


def to_tsv(rows):
    return ''.join('\t'.join(map(str, r)) + '\n' for r in rows)


def test_edge_cases():
    print('Testing edge cases (poles, antimeridian, duplicates, 64-bit IDs, empty)...')
    # 1. Empty index
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'empty'
        idx = Path(tmp) / 'idx'
        src.write_text('')
        run_cmd('build', str(src), str(idx))
        ans = run_cmd('query', str(idx), data='0\t0\t10\t-1\t-\n')
        assert ans == [''], f'Expected empty answer for empty index, got {ans}'

    # 2. Adversarial points: poles, date line, antipodes, duplicates, huge IDs, many rare tokens
    rows = [
        (9007199254740993, 90.0, 0.0, 'pole'),
        (9007199254740991, 90.0, 123.456, 'pole'),
        (9007199254740992, 90.0, -179.9, 'other'),
        (10, -90.0, 45.0, 'spole'),
        (5, -90.0, -180.0, 'spole'),
        (100, 0.0, 180.0, 'seam'),
        (99, 0.0, -180.0, 'seam'),
        (101, 0.0, 179.99999, 'seam'),
        (102, 0.0, -179.99999, 'seam'),
        (200, 0.0, 0.0, 'antipode'),
        (201, 37.7749, -122.4194, 'dup'),
        (202, 37.7749, -122.4194, 'dup'),
        (203, 37.7749, -122.4194, 'dup'),
        (1, 37.7749, -122.4194, 'dup'),
    ]
    # Add 150 points with identical coordinates to test degenerate SAH splitting (> LEAF_MAX coincident!)
    for i in range(150):
        rows.append((1000 + i, 12.3456, 78.9012, 'coincident'))
    # Add 80 unique singleton tokens
    for i in range(80):
        rows.append((2000 + i, -45.0 + i * 0.5, -180.0 + i * 4.0, f'uniq{i}'))

    queries = [
        (90.0, 17.0, 0, 0.0, '-'),
        (90.0, -180.0, 2, 0.0, 'pole'),
        (-90.0, 180.0, 0, 0.0, 'spole'),
        (90.0, 0.0, 0, -1, '-'),
        (0.0, 180.0, 0, 0.0, '-'),
        (0.0, -180.0, 0, 5.0, 'seam'),
        (0.0, 179.99999, 2, 5.0, '-'),
        (0.0, 0.0, 5, -1, '-'),
        (37.7749, -122.4194, 2, 0.0, 'dup'),
        (37.7749, -122.4194, 0, 0.0, 'dup'),
        (12.3456, 78.9012, 10, 0.0, 'coincident'),
        (12.3456, 78.9012, 0, 0.0, 'coincident'),
        (12.3456, 78.9012, 5, 1.0, '-'),
        (0.0, 0.0, 10, -1, 'uniq42'),
        (0.0, 0.0, 10, -1, 'nonexistent'),
    ]

    for mode in ('adaptive', 'hilbert', 'morton'):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / 'pts'
            idx = Path(tmp) / 'idx'
            src.write_text(to_tsv(rows))
            run_cmd('build', str(src), str(idx), f'--mode={mode}')
            answers = run_cmd('query', str(idx), data=to_tsv(queries))
            for q, line in zip(queries, answers, strict=True):
                exp = oracle(rows, q)
                got = list(map(int, line.split()))
                assert got == exp, f'mode={mode} query={q} exp={exp[:10]} got={got[:10]}'
    print('  PASS edge cases across all 3 curve modes')


def test_codec_stress():
    print('Testing encode/decode across poles, cube corners, edges, seams, and 10,000 random points...')
    g = random.Random(2026)
    pts = [
        (90.0, 0.0), (90.0, 180.0), (90.0, -180.0), (-90.0, 42.0),
        (0.0, 0.0), (0.0, 90.0), (0.0, -90.0), (0.0, 180.0), (0.0, -180.0),
        (0.0, 179.999999), (0.0, -179.999999),
        # Cube corners: lat = +-atan(1/sqrt(2)) = +-35.264389682754654, lon = +-45, +-135
        (35.264389682754654, 45.0),
        (35.264389682754654, -45.0),
        (35.264389682754654, 135.0),
        (35.264389682754654, -135.0),
        (-35.264389682754654, 45.0),
        (-35.264389682754654, -45.0),
        (-35.264389682754654, 135.0),
        (-35.264389682754654, -135.0),
        # Cube edges: lat = +-45, lon = 0, 90, -90, 180
        (45.0, 0.0), (45.0, 90.0), (45.0, -90.0), (45.0, 180.0),
        (-45.0, 0.0), (-45.0, 90.0), (-45.0, -90.0), (-45.0, -180.0),
    ]
    for _ in range(3000):
        lat = math.degrees(math.asin(g.uniform(-1.0, 1.0)))
        lon = g.uniform(-180.0, 180.0)
        pts.append((lat, lon))

    reqs = [(a, b, e) for (a, b) in pts for e in (3, 100, 10000)]
    codes = run_cmd('encode', data=to_tsv(reqs))
    assert len(codes) == len(reqs)
    for s in codes:
        assert s and all(33 <= ord(c) <= 126 for c in s), f'Invalid code: {s!r}'

    decoded = run_cmd('decode', data=''.join(c + '\n' for c in codes))
    assert len(decoded) == len(reqs)

    max_err_seen = {3: 0.0, 100: 0.0, 10000: 0.0}
    for (a, b, e), code, line in zip(reqs, codes, decoded, strict=True):
        x, y = map(float, line.split('\t'))
        assert -90.0 <= x <= 90.0 and -180.0 <= y <= 180.0, f'Out of bounds: {x}, {y}'
        d = distance(a, b, x, y)
        if d > max_err_seen[e]:
            max_err_seen[e] = d
        assert d <= e, f'Error exceeded: req=({a},{b},{e}) code={code} dec=({x},{y}) d={d}'

    print(f'  PASS {len(reqs)} encode/decode pairs. Worst observed errors: '
          f'3m->{max_err_seen[3]:.3f}m, 100m->{max_err_seen[100]:.3f}m, 10000m->{max_err_seen[10000]:.2f}m')


def test_shifted_distributions():
    print('Testing distribution shifts (global uniform, multi-city clusters, skewed tokens)...')
    g = random.Random(777)
    # 5 cities + oceans + 20 tokens with Zipf-like skew
    cities = [(35.68, 139.76), (51.51, -0.13), (-33.87, 151.21), (40.71, -74.01), (0.0, 179.99)]
    tokens = [f't{i}' for i in range(20)]
    weights = [1.0 / ((i + 1) ** 1.5) for i in range(20)]

    rows = []
    for i in range(1, 3001):
        if g.random() < 0.8:
            clat, clon = g.choice(cities)
            lat = max(-90.0, min(90.0, g.gauss(clat, 0.05)))
            lon = ((g.gauss(clon, 0.05) + 180.0) % 360.0) - 180.0
        else:
            lat = math.degrees(math.asin(g.uniform(-1, 1)))
            lon = g.uniform(-180, 180)
        tok = g.choices(tokens, weights=weights)[0]
        rows.append((i * 17, lat, lon, tok))

    queries = []
    for _ in range(120):
        if g.random() < 0.6:
            clat, clon = g.choice(cities)
            lat = max(-90.0, min(90.0, g.gauss(clat, 0.05)))
            lon = ((g.gauss(clon, 0.05) + 180.0) % 360.0) - 180.0
        else:
            lat = math.degrees(math.asin(g.uniform(-1, 1)))
            lon = g.uniform(-180, 180)
        k, r = g.choice([(1, -1), (10, -1), (50, 10000), (0, 2000), (10, 5000000), (5, 0)])
        tok = g.choice(['-', 't0', 't1', 't5', 't15', 't19', 'absent'])
        queries.append((lat, lon, k, r, tok))

    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'pts'
        idx = Path(tmp) / 'idx'
        src.write_text(to_tsv(rows))
        run_cmd('build', str(src), str(idx))
        answers = run_cmd('query', str(idx), data=to_tsv(queries))
        for q, line in zip(queries, answers, strict=True):
            exp = oracle(rows, q)
            got = list(map(int, line.split()))
            assert got == exp, f'Mismatch for q={q}: exp={exp[:8]} got={got[:8]}'
    print(f'  PASS {len(queries)} shifted-distribution queries')


if __name__ == '__main__':
    test_edge_cases()
    test_codec_stress()
    test_shifted_distributions()
    print('ALL TESTS PASSED!')
