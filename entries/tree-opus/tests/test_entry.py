"""Differential tests through the public commands. python3 -B -m unittest discover tests

The oracle is the arena's own exhaustive search. FUZZ=n multiplies the rounds.
"""
import importlib.util
import math
import os
from pathlib import Path
import random
import re
import subprocess
import tempfile
import unittest

ENTRY = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location('judge', ENTRY.parent.parent/'arena/judge.py')
judge = importlib.util.module_from_spec(spec)
spec.loader.exec_module(judge)


# The prior's own list, for tests which need to know where codes are short.
CITIES = [(int(a)/10, int(b)/10) for a, b in
          re.findall(r'\((-?\d+),(-?\d+)\)', (ENTRY/'src/prior.rs').read_text().split('const LAND')[0])]


def run(*args, data='', code=0):
    r = subprocess.run([ENTRY/'run', *map(str, args)], input=data.encode(), capture_output=True)
    if r.returncode != code:
        raise AssertionError((args, r.returncode, r.stderr))
    return r.stdout.decode().splitlines()


def sphere(g):
    return math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)


def clamp(lat, lon):
    return max(-90., min(90., lat)), (lon+180) % 360-180


SHAPES = {
    'sphere': sphere,
    'city': lambda g: clamp(g.gauss(-33.9, .05), g.gauss(151.2, .05)),
    'decimal': lambda g: (round(g.gauss(51.5, .05), 5), round(g.gauss(-.1, .08), 5)),
    'pole': lambda g: (g.choice([-90, 90])*(1-10**g.uniform(-12, -2)), g.uniform(-180, 180)),
    'seam': lambda g: (g.gauss(0, .01), g.choice([-1, 1])*(180-10**g.uniform(-13, 0))),
    # Whole-degree grids manufacture exact ties, opposite points and corners.
    'grid': lambda g: (g.randrange(-90, 91, 15), g.randrange(-180, 181, 15)),
    'stack': lambda g: g.choice([(1.5, 2.5), (1.5, 2.5000000000000004), (-1.5, 2.5)]),
    'line': lambda g: (0, g.uniform(-180, 180)),
    'micro': lambda g: (10+g.random()*1e-9, 20+g.random()*1e-9),
}
VOCABULARIES = {
    'few': lambda g: g.choices(['coffee', 'ramen', 'rare'], [80, 19, 1])[0],
    'many': lambda g: 'w'+''.join(chr(97+int(c)) for c in str(int(g.paretovariate(.6)) % 5000)),
}


class Search(unittest.TestCase):
    def compare(self, rows, queries):
        with tempfile.TemporaryDirectory() as tmp:
            points, index = Path(tmp)/'p', Path(tmp)/'i'
            points.write_text(judge.lines(rows))
            run('build', points, index)
            points.unlink()
            got = run('query', index, data=judge.lines(queries))
        self.assertEqual(len(got), len(queries))
        for q, line in zip(queries, got):
            self.assertEqual(list(map(int, line.split())), judge.oracle(rows, q), q)

    def test_shapes(self):
        g = random.Random(int(os.environ.get('SEED', 7)))
        for _ in range(int(os.environ.get('FUZZ', 1))):
            for name, shape in SHAPES.items():
                for words, word in VOCABULARIES.items():
                    n = g.choice([1, 63, 64, 65, 1023, 1025, 3000])
                    top = g.choice([n, 2**40, 2**64-1])
                    ids = g.sample(range(1, top+1), n) if top < 2**62 else [top-i for i in range(n)]
                    mixed = g.random() < .3
                    rows = [(i, *(sphere(g) if mixed and g.random() < .3 else shape(g)), word(g))
                            for i in ids]
                    queries = []
                    for _ in range(40):
                        at = g.choice([shape(g), sphere(g), g.choice(rows)[1:3], (90, 5), (0, 180)])
                        if g.random() < .2:  # antipode
                            at = -at[0], (at[1] if at[1] else 180)-math.copysign(180, at[1])
                        r = g.choice([-1, 0, 1, 1000, 1e6, 1e7, 2.1e7])
                        if g.random() < .3:  # a radius which exactly touches a point
                            r = judge.distance(*at, *g.choice(rows)[1:3])
                        t = g.choice(['-', g.choice(rows)[3], 'coffee', 'absent'])
                        queries.append((*at, g.choice([0, 1, 2, 10, 100, 5000]), r, t))
                    with self.subTest(shape=name, words=words, n=n):
                        self.compare(rows, queries)

    def test_box_around_the_world(self):
        """Regression: a full turn is 2^32 units and once wrapped to zero."""
        self.compare([(1, 0, -180, 'a'), (2, 0, 179.9999999999, 'a')],
                     [(0, x, 0, r, 'a') for x in (-180, -90, 0, 90, 180) for r in (-1, 1, 1.1e7)])

    def test_piles_of_ties(self):
        """Regression: ties kept every candidate and made selection quadratic."""
        g = random.Random(4)
        rows = [(i, *g.choice([(1.5, 2.5), (1.5, 2.5000000001)]), g.choice('ab')) for i in range(1, 20001)]
        g.shuffle(rows)
        self.compare(rows, [(a, b, k, r, t) for a, b in [(1.5, 2.5), (-1.5, -177.5), (40, 3)]
                            for k in (1, 10, 3000, 15000) for r in (-1, 0, 1e-4) for t in '-a'])

    def test_empty(self):
        self.compare([], [(0, 0, 0, -1, '-'), (0, 0, 5, 10, 'coffee')])

    def test_deterministic(self):
        rows, _, _ = judge.fixture(5000, 3)
        with tempfile.TemporaryDirectory() as tmp:
            for i in range(2):
                (Path(tmp)/'p').write_text(judge.lines(rows))
                run('build', Path(tmp)/'p', Path(tmp)/f'i{i}')
                rows.reverse()
            self.assertEqual((Path(tmp)/'i0').read_bytes(), (Path(tmp)/'i1').read_bytes())

    def test_interactive(self):
        """Each answer arrives before the next question is sent."""
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp)/'p').write_text('7\t1\t2\ta\n')
            run('build', Path(tmp)/'p', Path(tmp)/'i')
            with subprocess.Popen([ENTRY/'run', 'query', Path(tmp)/'i'], text=True, bufsize=1,
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE) as p:
                for token, answer in [('a', '7\n'), ('b', '\n'), ('-', '7\n')]:
                    p.stdin.write(f'0\t0\t1\t-1\t{token}\n')
                    self.assertEqual(p.stdout.readline(), answer)
                p.stdin.close()

    def test_rejects(self):
        with tempfile.TemporaryDirectory() as tmp:
            p, i = Path(tmp)/'p', Path(tmp)/'i'
            for text in ['1\t2\t3\n', '0\t0\t0\ta\n', '1\t91\t0\ta\n', '1\tnan\t0\ta\n',
                         '1\t0\t0\ta\n1\t1\t1\tb\n']:
                p.write_text(text)
                run('build', p, i, code=1)
                self.assertEqual(os.listdir(tmp), ['p'])
            p.write_text(judge.lines((k, k % 90, k % 180, 'a') for k in range(1, 999)))
            run('build', p, i)
            whole = i.read_bytes()
            for cut in [0, 7, 100, len(whole)//2, len(whole)-1]:
                i.write_bytes(whole[:cut])
                run('query', i, data='0\t0\t1\t-1\t-\n', code=1)


class Codes(unittest.TestCase):
    def test_contract(self):
        g = random.Random(5)
        asks = [(*shape(g), e) for shape in SHAPES.values() for _ in range(500) for e in (3, 100, 10000)]
        for alphabet, longest in [((), {3: 7, 100: 6, 10000: 4}), (('spoken',), {3: 9, 100: 7, 10000: 5})]:
            codes = run('encode', *alphabet, data=judge.lines(asks))
            places = run('decode', *alphabet, data=judge.lines((c,) for c in codes))
            for (a, b, e), code, place in zip(asks, codes, places, strict=True):
                self.assertTrue(all(33 <= ord(c) <= 126 for c in code) and code)
                self.assertLessEqual(len(code), longest[e])
                self.assertLessEqual(judge.distance(a, b, *map(float, place.split('\t'))), e)

    def test_spoken_is_forgiving(self):
        code, = run('encode', 'spoken', data='48.8584\t2.2945\t3\n')
        sloppy = code.upper().replace('0', 'O').replace('1', 'I')
        self.assertEqual(*[run('decode', 'spoken', data=c+'\n') for c in (code, sloppy)])

    def test_rejects(self):
        for bad in ['~~~~~~~', 'aaaaaaaaaaaaaaaaaaaaaaaaaa', '', 'é']:
            run('decode', data=bad+'\n', code=1)
        run('encode', data='0\t0\t2\n', code=1)


if __name__ == '__main__':
    unittest.main()
