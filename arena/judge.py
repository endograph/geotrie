"""Public end-to-end smoke judge. Standard library only."""
import argparse
import math
from pathlib import Path
import random
import statistics
import subprocess
import tempfile
import time


def distance(a, b, x, y):
    b = -180 if b == 180 else b
    y = -180 if y == 180 else y
    if a == x and (abs(a) == 90 or (b-y) % 360 == 0):
        return 0.
    if abs(a) == 90 or abs(x) == 90:
        return 6371000 * math.radians(abs(a-x))
    d = math.radians((y-b+180) % 360-180)
    p, q = math.radians(a), math.radians(x)
    h = math.sin((p-q)/2)**2 + math.cos(p)*math.cos(q)*math.sin(d/2)**2
    return 12742000 * math.asin(math.sqrt(min(1., h)))


def oracle(rows, query):
    a, b, k, r, term = query
    hits = []
    for i, x, y, t in rows:
        if term == '-' or term == t:
            d = distance(a, b, x, y)
            if r < 0 or d <= r:
                hits.append((d, i))
    return [i for _, i in sorted(hits)[:k or None]]


def fixture(n, seed):
    g = random.Random(seed)
    places = [(0, 180), (0, -180), (90, 30), (90, -30), (-90, 178),
              (37.77, -122.42), (37.77, -122.42), (0, 179.999)]
    queries = [(0, -180, 0, 0, '-'), (90, 0, 1, 0, '-'),
               (0, 179.9999, 0, 500, '-'), (37.77, -122.42, 1, 0, '-')]
    def point():
        if g.random() < .75:
            return g.gauss(37.77, .03), g.gauss(-122.42, .04)
        return math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)
    places.extend(point() for _ in range(n-len(places)))
    rows = [(i, x, y, g.choices(['coffee', 'ramen', 'rare'], [80, 19, 1])[0])
            for i, (x, y) in enumerate(places, 1)]
    g.shuffle(rows)
    for _ in range(4):
        for k, r in [(1, -1), (10, -1), (100, 50000), (0, 1000), (10, 10000000)]:
            for t in ['-', 'coffee', 'ramen', 'rare', 'missing']:
                queries.append((*point(), k, r, t))
    return rows, queries, [(*p, e) for p in places[:20] for e in [3, 100, 10000]]


def lines(rows):
    return ''.join('\t'.join(map(str, row))+'\n' for row in rows)


def judge(entry, n, seed):
    def run(*args, data=''):
        result = subprocess.run(['./run', *args], cwd=entry, input=data,
                                text=True, stdout=subprocess.PIPE, check=True, timeout=120)
        return result.stdout.splitlines()

    rows, queries, requests = fixture(n, seed)
    with tempfile.TemporaryDirectory() as tmp:
        src, index = Path(tmp)/'points', Path(tmp)/'index'
        src.write_text(lines(rows))
        start = time.perf_counter()
        run('build', src, index)
        print('build seconds', round(time.perf_counter()-start, 4), 'bytes', index.stat().st_size)
        src.unlink()
        answers = run('query', index, data=lines(queries))
        for q, line in zip(queries, answers, strict=True):
            expected = oracle(rows, q)
            if list(map(int, line.split())) != expected:
                raise ValueError((q, 'expected', expected[:12], 'got', line[:120]))
    codes = run('encode', data=lines(requests))
    for s in codes:
        if not s or not all(33 <= ord(c) <= 126 for c in s):
            raise ValueError(s)
    decoded = run('decode', data=lines((s,) for s in codes))
    for (a, b, e), code, line in zip(requests, codes, decoded, strict=True):
        x, y = map(float, line.split('\t'))
        if not (-90 <= x <= 90 and -180 <= y <= 180 and distance(a,b,x,y) <= e):
            raise ValueError((a,b,e,code,x,y))
    print('PASS', len(queries), 'queries', len(codes), 'codes, mean chars',
          {e: round(statistics.mean(len(c) for c, r in zip(codes, requests) if r[2]==e), 2)
           for e in [3,100,10000]})


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('entry', type=Path)
    p.add_argument('--n', type=int, default=2000)
    p.add_argument('--seed', type=int, default=42)
    args = p.parse_args()
    judge(args.entry.resolve(), args.n, args.seed)
