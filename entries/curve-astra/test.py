"""Differential tests. Run with python3 -B test.py from this directory."""
from pathlib import Path
import math
import random
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'arena'))
from judge import lines, distance, oracle

rng = random.Random(713)


def run(*args, rows=()):
    return subprocess.run(['./run', *args], input=lines(rows), text=True,
                          stdout=subprocess.PIPE, check=True).stdout.splitlines()


def check(rows, queries):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        src = path / 'data'
        src.write_text(lines(rows))
        run('build', src, path / 'idx')
        src.unlink()
        answers = run('query', path / 'idx', rows=queries)
        for q, line in zip(queries, answers, strict=True):
            got = list(map(int, line.split()))
            want = oracle(rows, q)
            assert got == want, (q, got[:10], want[:10], set(got)^set(want))


def point():
    return rng.uniform(-90, 90), rng.uniform(-180, 180)


special = [(lat, lon) for lat in (-90, -89.999999999, -45, 0, 45, 89.999999999, 90)
           for lon in (-180, -179.99999999, -90, 0, 90, 179.99999999, 180)]
places = special * 3 + [(23, 17)] * 222 + [point() for _ in range(900)]
rows = [(2**46-i, *p, rng.choice(['x', 'x', 'xy', 'xyz', 'a'*100]))
        for i, p in enumerate(places)]
rows += [(i+1, *point(), 't'+chr(97+i)) for i in range(26)]
rng.shuffle(rows)
queries = [(a, b, rng.choice([0, 1, 3, 50, 5000]),
            rng.choice([-1, 0, .001, 500, 1e7, 2.1e7]),
            rng.choice(['-', 'xy', 'x', 'ta', 'unknown', 'a'*100]))
           for a, b in special*3 + [point() for _ in range(300)]]
for p in special + [point() for _ in range(100)]:
    _, a, b, tag = rng.choice(rows)
    d = distance(*p, a, b)
    queries.extend([(*p, 0, r, tag) for r in (d, math.nextafter(d, math.inf),
                   math.nextafter(d, 0))])
check([], queries[:5])
check(rows, queries)
check([(i, 5, 17, 'x') for i in range(700, 0, -1)],
      [(5, 17, k, 0, t) for k in (1, 100, 0) for t in ('-', 'x')])
print('search passed')

requests = [(*p, e) for p in special + [point() for _ in range(10000)]
            for e in (3, 100, 10000)]
for e in (3, 100, 10000):
    n = math.ceil(math.pi * 6371000 / (math.sqrt(2)*e*.9999))
    for i in [0, 1, n//2, n-1, n] + [rng.randrange(n) for _ in range(2000)]:
        requests.append((i*180/n-90, -180, e))
codes = run('encode', rows=requests)
decoded = run('decode', rows=[(c,) for c in codes])
worst = {}
canonical = {}
for (a, b, e), c, s in zip(requests, codes, decoded, strict=True):
    assert all(33 <= ord(v) <= 126 for v in c)
    x, y = map(float, s.split('\t'))
    d = distance(a, b, x, y)
    assert d <= e and abs(x) <= 90 and abs(y) <= 180, (c, a, b, x, y, e, d)
    key = (a, 0 if abs(a)==90 else (-180 if b==180 else b), e)
    assert canonical.setdefault(key, c) == c
    worst[e] = max(worst.get(e, 0), d)
print('codes passed', len(codes), 'maximum observed meters', worst)
