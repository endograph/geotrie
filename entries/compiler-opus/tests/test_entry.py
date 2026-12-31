"""End-to-end tests against an exhaustive oracle.

    python3 -m unittest discover -s tests
"""
import math
import os
from pathlib import Path
from random import Random
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).parent))
from data import lines, make, sphere, wrap

HERE = Path(__file__).resolve().parent.parent
LAYOUTS = ['auto'] + [f'{g}-{n}' for g in ('mixed', 'head', 'peelrare', 'isolate') for n in (64, 256)]


def distance(a, b, x, y):
    b, y = (-180 if v == 180 else v for v in (b, y))
    if a == x and (abs(a) == 90 or (b-y) % 360 == 0):
        return 0.
    if abs(a) == 90 or abs(x) == 90:
        return 6371000*math.radians(abs(a-x))
    d = math.radians((y-b+180) % 360-180)
    p, q = math.radians(a), math.radians(x)
    h = math.sin((p-q)/2)**2 + math.cos(p)*math.cos(q)*math.sin(d/2)**2
    return 12742000*math.asin(math.sqrt(min(1., h)))


def oracle(rows, q):
    a, b, k, r, t = q
    hits = sorted((d, i) for i, x, y, w in rows if t in ('-', w)
                  for d in [distance(a, b, x, y)] if r < 0 or d <= r)
    return [i for _, i in hits[:k or None]]


def run(*args, data='', check=True, **env):
    return subprocess.run([HERE/'run', *args], input=data, text=True, capture_output=True,
                          check=check, env={**os.environ, **env})


class Search(unittest.TestCase):
    def check(self, rows, queries, layouts=LAYOUTS):
        want = [oracle(rows, q) for q in queries]
        with tempfile.TemporaryDirectory() as tmp:
            points, index = Path(tmp)/'points', Path(tmp)/'index'
            points.write_text(lines(rows))
            for layout in layouts:
                run('build', points, index, COMPILER_LAYOUT=layout)
                run('verify', index)
                out = run('query', index, data=lines(queries)).stdout.splitlines()
                self.assertEqual(len(out), len(queries))
                for q, line, w in zip(queries, out, want):
                    got = [int(i) for i in line.split()]
                    if got != w:
                        self.fail((layout, q, 'want', w[:10], 'got', got[:10]))

    def mix(self, rows, point, seed=3, n=40):
        g = Random(seed)
        words = sorted({r[3] for r in rows})[:50] + ['missing', '-', '-']
        out = []
        for _ in range(n):
            q = point() if g.random() < .6 else sphere(g)
            if g.random() < .2 and rows:
                r = g.choice(rows)       # exactly on a row, or at its antipode
                q = (r[1], r[2]) if g.random() < .5 else wrap(-r[1], r[2]+180)
            for k, r in [(1, -1), (10, -1), (100, 50000), (0, 1000), (10, 1e7), (0, -1), (3, 0)]:
                out.append((*q, k, r, g.choice(words)))
        return out

    def test_datasets(self):
        for kind in ('judge', 'planet', 'patchwork', 'uniform'):
            with self.subTest(kind):
                rows, point = make(kind, 3000)
                self.check(rows, self.mix(rows, point, n=15))

    def test_multiple_regions_and_long_lists(self):
        # Above 16384 rows there are several regions. 200 even tokens exceed both
        # the 64 mask bits and the 128 block list, so every plan is exercised.
        g = Random(9)
        rows = [(i, *(round(v, 4) for v in sphere(g)), f't{g.randrange(200)}') for i in range(1, 40001)]
        self.check(rows, self.mix(rows, lambda: sphere(g), n=4), ['auto', 'mixed-64'])

    def test_boundaries(self):
        g = Random(4)
        places = [(0, 180), (0, -180), (0, 180.0), (-0.0, 0), (90, 30), (90, -30), (-90, 178), (-90, 0),
                  (0, 179.999), (0, -179.999), (89.9999999, 10), (89.9999999, -170), (1e-300, 5), (0, 0)]
        for _ in range(500):
            places.append(wrap(g.gauss(0, .001), 180 + g.gauss(0, .001)))
            places.append((g.choice([-1, 1])*(90 - abs(g.gauss(0, 1e-4))), g.uniform(-180, 180)))
        rows = [(i, *p, g.choice(['a', 'b'])) for i, p in enumerate(places, 1)]
        queries = [(*p, k, r, t) for p in places[:40] + [(0, 179.9999), (90, -180), (90, 180)]
                   for k, r, t in [(1, -1, '-'), (7, -1, 'a'), (0, 100, '-'), (0, 0, 'b'), (0, 1e9, 'b')]]
        self.check(rows, queries)

    def test_ties_and_duplicates(self):
        g = Random(5)
        ids = g.sample(range(1, 2**63), 3000)
        rows = [(i, *g.choice([(1, 1), (1, -1), (-1, 1), (-1, -1)]), g.choice('xyz')) for i in ids]
        queries = [(*q, k, r, t) for q in [(0, 0), (1, 1), (0, 1), (50, 0)]
                   for k in (1, 5, 200, 0) for r in (-1, 0, 157253.0) for t in ('-', 'x')]
        self.check(rows, queries)

    def test_near_ties(self):
        # Points a few representable steps apart. Only the reference arithmetic,
        # last bit included, reproduces the reference order.
        g = Random(6)
        def near(v):
            for _ in range(g.randrange(6)):
                v = math.nextafter(v, g.choice([-1e9, 1e9]))
            return v
        rows = [(i, near(37.77), near(-122.42), 'a') for i in range(1, 700)]
        ring = [(10*math.cos(t), 10*math.sin(t)) for t in (g.uniform(0, 7) for _ in range(900))]
        rows += [(i, *p, 'b') for i, p in enumerate(ring, 1000)]
        queries = [(*q, k, -1, t) for q in [(37.77, -122.42), (37.8, -122.4), (-37.77, 57.58), (0, 0)]
                   for k in (1, 10, 0) for t in ('a', 'b', '-')]
        self.check(rows, queries)

    def test_tiny(self):
        queries = [(0, 0, k, r, t) for k in (0, 1) for r in (-1, 5) for t in ('-', 'a')]
        self.check([], queries, ['auto'])
        self.check([(2**64-1, 0, 0, 'a')], queries, ['auto'])

    def test_every_row_has_its_own_token(self):
        g = Random(8)
        rows = [(i, *sphere(g), f'u{i}') for i in range(1, 3001)]
        self.check(rows, [(*sphere(g), 5, -1, t) for t in ['-', 'u1', 'u77', 'u3000', 'u', 'zz']])

    def test_same_input_same_file(self):
        rows, _ = make('patchwork', 40000)
        with tempfile.TemporaryDirectory() as tmp:
            points = Path(tmp)/'points'
            points.write_text(lines(rows))
            files = []
            for i in range(2):
                run('build', points, Path(tmp)/str(i))
                files.append((Path(tmp)/str(i)).read_bytes())
            self.assertEqual(*files)

    def test_bad_input_is_an_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            points, index = Path(tmp)/'points', Path(tmp)/'index'
            for text in ['1\t2\t3\n', '1\t91\t0\ta\n', '0\t1\t1\ta\n', '1\t1\tnan\ta\n', '1\t1\t1\ta\n1\t2\t2\ta\n']:
                points.write_text(text)
                r = run('build', points, index, check=False)
                self.assertEqual((r.returncode, r.stdout), (1, ''))
                self.assertFalse(index.exists())
            points.write_text('1\t1\t1\ta\n')
            run('build', points, index)
            raw = bytearray(index.read_bytes())
            raw[-20] ^= 1
            index.write_bytes(raw)
            self.assertEqual(run('verify', index, check=False).returncode, 1)
            index.write_bytes(raw[:-1])
            self.assertEqual(run('query', index, check=False).returncode, 1)

    def test_answers_arrive_one_at_a_time(self):
        with tempfile.TemporaryDirectory() as tmp:
            points, index = Path(tmp)/'points', Path(tmp)/'index'
            points.write_text('7\t1\t1\ta\n')
            run('build', points, index)
            p = subprocess.Popen([HERE/'run', 'query', index], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
            for token, want in [('a', '7\n'), ('b', '\n'), ('-', '7\n')]:
                p.stdin.write(f'0\t0\t1\t-1\t{token}\n')
                p.stdin.flush()
                self.assertEqual(p.stdout.readline(), want)
            p.stdin.close()
            p.stdout.close()
            self.assertEqual(p.wait(), 0)


class Codes(unittest.TestCase):
    def test_bounds(self):
        g = Random(7)
        places = [sphere(g) for _ in range(3000)]
        places += [(a, b) for a in (-90, -89.99999, 0, 89.99999, 90) for b in (-180, -179.99999, 0, 179.99999, 180)]
        places += [wrap(g.gauss(35.7, 1), g.gauss(139.7, 1)) for _ in range(1000)]
        requests = [(*p, e) for p in places for e in (3, 100, 10000)]
        for env in ({}, {'COMPILER_NO_PRIOR': '1'}):
            codes = run('encode', data=lines(requests), **env).stdout.splitlines()
            decoded = run('decode', data='\n'.join(codes)+'\n', **env).stdout.splitlines()
            self.assertEqual(len(decoded), len(requests))
            for (a, b, e), c, line in zip(requests, codes, decoded):
                self.assertTrue(c and all(33 <= ord(x) <= 126 for x in c))
                x, y = map(float, line.split('\t'))
                self.assertTrue(abs(x) <= 90 and abs(y) <= 180 and distance(a, b, x, y) <= e, (a, b, e, c, x, y))

    def test_frozen_vectors(self):
        """Codes are permanent. A change here means a new edition of the atlas."""
        want = (HERE/'tests'/'codes.tsv').read_text()
        rows = [l.split('\t') for l in want.splitlines()]
        got = run('encode', data=lines(r[:3] for r in rows)).stdout.splitlines()
        self.assertEqual(got, [r[3] for r in rows])


if __name__ == '__main__':
    unittest.main()
