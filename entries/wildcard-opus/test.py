"""Adversarial tests. Standard library only: python3 test.py [-v]"""
from fractions import Fraction
import math
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent.parent/'arena'))
sys.dont_write_bytecode = True
from judge import distance, lines, oracle


def run(*args, data='', env=None, check=True):
    r = subprocess.run(['./run', *map(str, args)], cwd=HERE, input=data, text=True,
                       capture_output=True, env={**os.environ, **(env or {})})
    if check and r.returncode:
        raise AssertionError(r.stderr)
    return r.stdout.splitlines() if check else r


def sphere(g):
    return math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)


class Search(unittest.TestCase):
    def verify(self, points, extra=(), tokens=('coffee', 'ramen', 'rare'), seed=1, queries=60, ids=None):
        g = random.Random(seed)
        ids = ids or g.sample(range(1, 10*len(points)+10), len(points))
        rows = [(i, *p, g.choices(tokens, [100/4**j+1 for j in range(len(tokens))])[0])
                for i, p in zip(ids, points)]
        origins = [*extra]
        while len(origins) < queries:
            pick = g.random()
            if points and pick < .3:
                origins.append(g.choice(points))
            elif points and pick < .6:
                a, b = g.choice(points)
                e = 10**g.uniform(-12, 0)
                origins.append((max(-90, min(90, a+g.gauss(0, e))), max(-180, min(180, b+g.gauss(0, e)))))
            elif points and pick < .7:
                a, b = g.choice(points)
                origins.append((-a, b-180 if b > 0 else b+180))
            else:
                origins.append(sphere(g))
        asks = []
        for o in origins:
            for _ in range(4):
                r = g.choice([-1, 0, 10**g.uniform(-3, 7.4), 2.1e7])
                if points and g.random() < .3:
                    r = distance(*o, *g.choice(points))  # exactly inclusive
                asks.append((*o, g.choice([0, 1, 2, 10, 100, 10**6]), r, g.choice(['-', *tokens[:3], 'missing'])))
        with tempfile.TemporaryDirectory() as tmp:
            src, index = Path(tmp)/'p', Path(tmp)/'i'
            src.write_text(lines(rows))
            run('build', src, index)
            run('audit', index)
            got = run('query', index, data=lines(asks))
            self.assertEqual(len(got), len(asks))
            for q, line in zip(asks, got):
                self.assertEqual(list(map(int, line.split())), oracle(rows, q), q)
            self.assertEqual(got, run('query', index, data=lines(asks), env={'GEOTRIE_COLD': '1'}))

    def test_tiny(self):
        for n in range(6):
            self.verify([sphere(random.Random(n*9+i)) for i in range(n)], seed=n, queries=20)

    def test_uniform_and_clusters(self):
        g = random.Random(2)
        self.verify([sphere(g) for _ in range(1500)])
        self.verify([(g.gauss(-33.9, .001), g.gauss(151.2, .001)) for _ in range(1500)])
        self.verify([(g.gauss(51, 10**g.uniform(-9, 1)), g.gauss(0, 10**g.uniform(-9, 1))) for _ in range(1200)])

    def test_date_line_and_poles(self):
        g = random.Random(3)
        wrap = lambda x: (x+180) % 360-180
        self.verify([(g.gauss(-17, .2), wrap(g.gauss(180, .2))) for _ in range(900)] + [(0, 180), (0, -180)]*20,
                    extra=[(0, 180), (0, -180), (-17, 180)])
        for s in (1, -1):
            self.verify([(s*(90-abs(g.gauss(0, 10**g.uniform(-14, 0)))), g.uniform(-180, 180)) for _ in range(700)]
                        + [(s*90, g.uniform(-180, 180)) for _ in range(60)],
                        extra=[(s*90, 12), (s*90, -180), (-s*90, 3)])

    def test_degenerate_circles(self):
        # Great circles, parallels and grids: every cell is cocircular or collinear.
        self.verify([(x/10, 30) for x in range(-900, 900, 2)], extra=[(0, 30), (90, 0), (0, -150)])
        self.verify([(0, x/2) for x in range(-360, 361)], extra=[(90, 0), (-90, 0), (0, 0)])
        self.verify([(89, x/2) for x in range(-360, 361)], extra=[(90, 0), (-90, 0)])
        self.verify([(-89.9, x/2) for x in range(-360, 360)] + [(-90, 7)], extra=[(90, 0), (-90, 0)])
        self.verify([(a/100, b/100) for a in range(4000, 4035) for b in range(-35, 0)], extra=[(40.17, -.175)])
        self.verify([(a, b) for a in range(-90, 91, 6) for b in range(-180, 181, 9)], extra=[(0, 0), (90, 5), (-90, 5)])

    def test_duplicates(self):
        g = random.Random(4)
        spots = [(37.77, -122.42), (90, 5), (-90, 5), (10, 180), *(sphere(g) for _ in range(30))]
        self.verify([g.choice(spots) for _ in range(1500)])
        self.verify([(12.5, 7.25)]*400)
        self.verify([(90, x) for x in range(-180, 180, 3)])
        self.verify([(-90, x) for x in range(-180, 180, 3)])

    def test_nearly_equal(self):
        # Neighbouring doubles: distances collapse and the search must flood.
        g = random.Random(5)
        self.verify([(37+g.randrange(40)*2**-47, -122+g.randrange(40)*2**-46) for _ in range(1000)], extra=[(37, -122)])
        self.verify([(g.randrange(-9, 9)*5e-324, g.randrange(-9, 9)*10.**-g.randrange(1, 320)) for _ in range(300)],
                    extra=[(0, 0)])

    def test_tokens_and_wide_ids(self):
        g = random.Random(6)
        points = [sphere(g) for _ in range(1500)]
        self.verify(points, tokens=tuple(f'w{chr(97+i//26)}{chr(97+i%26)}' for i in range(400)))
        self.verify(points, tokens=('only',))
        self.verify(points, ids=g.sample(range(2**40, 2**63), len(points)))

    def test_decimal_layout(self):
        g = random.Random(8)
        self.verify([(round(a, 7), round(b, 7)) for a, b in (sphere(g) for _ in range(1500))])

    def test_flush_and_errors(self):
        with tempfile.TemporaryDirectory() as tmp:
            src, index = Path(tmp)/'p', Path(tmp)/'i'
            src.write_text('7\t1\t2\ttea\n')
            run('build', src, index)
            p = subprocess.Popen(['./run', 'query', str(index)], cwd=HERE, text=True,
                                 stdin=subprocess.PIPE, stdout=subprocess.PIPE)
            for word, want in (('tea', '7\n'), ('tee', '\n'), ('-', '7\n')):
                p.stdin.write(f'0\t0\t1\t-1\t{word}\n')
                p.stdin.flush()
                self.assertEqual(p.stdout.readline(), want)
            p.stdin.close()
            self.assertEqual(p.wait(), 0)
            p.stdout.close()
            index.write_bytes(index.read_bytes()[:-8])
            self.assertEqual(run('query', index, check=False).returncode, 1)
            src.write_text('7\t91\t2\ttea\n')
            self.assertEqual(run('build', src, index, check=False).returncode, 1)
            self.assertEqual(len(list(Path(tmp).iterdir())), 2)


class Predicates(unittest.TestCase):
    def test_against_rationals(self):
        g = random.Random(7)
        cases = []
        for _ in range(4000):
            kind = g.randrange(4)
            if kind == 0:
                v = [g.gauss(0, 1) for _ in range(8)]
            elif kind == 1:  # nearly collinear and cocircular around one point
                v = [.5+g.randrange(16)*2**-53 for _ in range(8)]
            elif kind == 2:
                v = [math.cos(t) if i == 0 else math.sin(t) for t in (g.uniform(0, 7) for _ in range(4)) for i in (0, 1)]
            else:
                v = [g.choice([-1, 1])*10**g.uniform(-30, 17) for _ in range(8)]
            cases.append(v)
        sign = lambda x: (x > 0)-(x < 0)
        for v, line in zip(cases, run('predicate', data=lines(cases)), strict=True):
            ax, ay, bx, by, cx, cy, dx, dy = map(Fraction, v)
            o = sign((ax-cx)*(by-cy)-(ay-cy)*(bx-cx))
            m = [(x-dx, y-dy) for x, y in ((ax, ay), (bx, by), (cx, cy))]
            det = sum((m[i][0]**2+m[i][1]**2)*(m[(i+1) % 3][0]*m[(i+2) % 3][1]-m[(i+2) % 3][0]*m[(i+1) % 3][1])
                      for i in range(3))
            self.assertEqual(list(map(int, line.split())), [o, sign(det)]*2, v)


class Codes(unittest.TestCase):
    def check(self, points):
        for e, most in ((3, 7), (100, 6), (10000, 4)):
            codes = run('encode', data=lines((*p, e) for p in points))
            back = run('decode', data=lines((c,) for c in codes))
            worst = 0
            for p, c, line in zip(points, codes, back, strict=True):
                a, b = map(float, line.split('\t'))
                d = distance(*p, a, b)
                worst = max(worst, d/e)
                self.assertTrue(d <= e and -90 <= a <= 90 and -180 <= b <= 180, (p, e, c, line, d))
                self.assertTrue(1 <= len(c) <= most and all(33 <= ord(x) <= 126 for x in c), (p, c))
            self.assertGreater(worst, .9)  # the bound is used, not wasted

    def test_uniform_and_edges(self):
        g = random.Random(9)
        points = [sphere(g) for _ in range(60000)]
        edge = lambda v: v+g.choice([0, 1, -1])*10**g.uniform(-14, -1)
        for _ in range(60000):  # integer degrees bound every region in the prior
            points.append((max(-90, min(90, edge(g.randint(-90, 90)))), max(-180, min(180, edge(g.randint(-180, 180))))))
        for _ in range(5000):
            points.append((g.choice([1, -1])*(90-10**g.uniform(-14, 0)), g.uniform(-180, 180)))
        self.check(points + [(s*90, x) for s in (1, -1) for x in (-180, -30, 0, 180)] + [(0, 180), (0, -180), (-0., -0.)])

    def test_metros(self):
        g = random.Random(10)
        cities = [(35.68, 139.76), (-33.88, 151.2), (6.5, 3.37), (59.93, 30.33), (19.05, 72.86), (1.3, 103.84), (52.23, 21.01)]
        self.check([(a+g.uniform(-.5, .5), b+g.uniform(-.6, .6)) for a, b in cities for _ in range(6000)])

    def test_golden(self):
        # Published meanings must never move.
        places = [(48.8584, 2.2945), (0, 0), (-90, 0), (-77.85, 166.67), (27.9881, 86.925), (-17.7134, 178.065)]
        got = run('encode', data=lines((*p, e) for p in places for e in (3, 100, 10000)))
        self.assertEqual(got, (HERE/'golden.txt').read_text().splitlines())

    def test_rejects(self):
        for bad in ('', '~~~~~~~', 'a b', '12345678'):
            self.assertEqual(run('decode', data=bad+'\n', check=False).returncode, 1, bad)


if __name__ == '__main__':
    unittest.main()
