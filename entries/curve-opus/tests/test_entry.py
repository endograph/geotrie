"""End-to-end through ./run, against the judge's own oracle.
All: python3 -m unittest discover tests      Parallel: sh tests/all.sh"""
import math
import random
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parents[2] / 'arena')]
from data import make
from judge import distance, oracle

RUN = str(HERE.parent / 'run')


def text(rows):
    return ''.join('\t'.join(map(str, r)) + '\n' for r in rows)


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        self.addCleanup(self.tmp.cleanup)

    def build(self, rows, *options):
        (self.dir / 'p').write_text(text(rows))
        subprocess.run([RUN, 'build', self.dir / 'p', self.dir / 'i', *options], check=True)

    def ask(self, *args, data='', ok=True):
        r = subprocess.run([RUN, *args], input=data, text=True, capture_output=True)
        self.assertEqual(r.returncode == 0, ok, r.stderr)
        return r.stdout.split('\n')[:-1]

    def check(self, rows, queries, *options):
        self.build(rows, *options)
        answers = self.ask('query', self.dir / 'i', data=text(queries))
        self.assertEqual(len(answers), len(queries))
        for q, a in zip(queries, answers):
            self.assertEqual(list(map(int, a.split())), oracle(rows, q), q)


class Shapes(Base):
    def shape(self, name):
        for seed, n in enumerate([1, 63, 64, 65, 1023, 1024, 1025, 3000]):
            rows, queries = make(name, n, seed, 60)
            self.check(rows, queries)

    def test_city(self): self.shape('city')
    def test_sphere(self): self.shape('sphere')
    def test_towns(self): self.shape('towns')
    def test_roads(self): self.shape('roads')

    def test_other_curves(self):
        rows, queries = make('towns', 3000, 5, 100)
        for c in 'hilbert', 'morton':
            self.check(rows, queries, '--curve', c)

    def test_trained(self):
        # More than 512 of one word, so filters walk the tree.
        rows, queries = make('city', 5000, 6, 120)
        (self.dir / 'w').write_text(text(queries))
        self.check(rows, queries, '--workload', str(self.dir / 'w'))


class Hard(Base):
    def test_seams_poles_and_antipodes(self):
        g = random.Random(1)
        special = [(a, b) for a in (-90, -89.9999999, -1e-9, 0, 1e-300, 45, 89.9999999, 90)
                   for b in (-180, -179.9999999, -90, -1e-13, 0, 1e-300, 90, 179.9999999, 180)]
        places = special * 3 + [(-a, (b + 360) % 360 - 180) for a, b in special]
        places += [(max(-90, min(90, a + g.gauss(0, 1e-9))), max(-180, min(180, b + g.gauss(0, 1e-9)))) for a, b in special * 3]
        ids = g.sample(range(1, 10**12), len(places))
        rows = [(i, a, b, g.choice('xyz')) for i, (a, b) in zip(ids, places)]
        queries = [(a, b, k, r, t) for a, b in special
                   for k, r, t in [(0, -1, '-'), (1, 0, '-'), (7, -1, 'x'), (0, 0, '-'), (0, 1e-3, 'y'), (5, 20015086, '-'), (0, 20015086.79, 'z')]]
        self.check(rows, queries)

    def test_last_bit_neighbours(self):
        """Clouds a few ulps wide: every order is decided by rounding."""
        g = random.Random(2)
        rows, queries = [], []
        for c, (a, b) in enumerate([(37.77, -122.42), (0.1, 179.99999999999997), (-89.99999, 12.3), (1e-7, 1e-7)]):
            def near():
                x, y = a, b
                for _ in range(g.randrange(6)): x = math.nextafter(x, g.choice([-90, 90]))
                for _ in range(g.randrange(6)): y = math.nextafter(y, g.choice([-180, 180]))
                return x, y
            rows += [(c * 1000 + i + 1, *near(), g.choice('ab')) for i in range(300)]
            queries += [(*near(), k, r, t) for k, r in [(0, -1), (10, -1), (40, 1e-8), (0, 0), (0, 3e-9)] for t in '-ab' for _ in range(6)]
            # From far away the whole cloud is one near tie.
            queries += [(*p, 25, -1, '-') for p in [(-a, b - 180 if b > 0 else b + 180), (a, b), (90, 0), (a + .1, b)]]
        g.shuffle(rows)
        self.check(rows, queries)

    def test_radius_is_inclusive_at_the_last_bit(self):
        rows, queries = make('city', 800, 3, 40)
        edge = []
        for a, b, *_ in queries:
            for _, x, y, _ in rows[:12]:
                d = distance(a, b, x, y)
                edge += [(a, b, 0, r, '-') for r in (math.nextafter(d, 0), d, math.nextafter(d, 1e9))]
        self.check(rows, edge)

    def test_identical_places(self):
        rows = [(i, 10.5, 20.25, 'ab'[i % 2]) for i in range(5000, 0, -1)] + [(9999, 10.5, 20.2500001, 'a')]
        self.check(rows, [(10.5, 20.25, k, r, t) for k in (1, 100, 0) for r in (0, -1) for t in '-ab'] + [(0, 0, 3, -1, '-')])

    def test_equidistant_rings(self):
        rows = [(i * 7 % 361 + 1, a, b, 'x') for i, (a, b) in enumerate((60 if i % 2 else -60, i - 180) for i in range(360))]
        self.check(rows, [(p, l, k, r, '-') for p in (90, -90, 0) for l in (0, 33, 180) for k in (5, 0) for r in (-1, 1e7)])

    def test_wide_ids_and_vocabulary(self):
        g = random.Random(4)
        words = [''.join(g.choices('abcdefghij', k=g.randrange(1, 9))) for _ in range(900)]
        rows = [(i, g.uniform(-5, 5), g.uniform(-5, 5), g.choice(words)) for i in g.sample(range(1, 2**63), 4000)]
        self.check(rows, [(g.uniform(-6, 6), g.uniform(-6, 6), g.choice([0, 3]), g.choice([-1, 300000]), g.choice(words)) for _ in range(150)])

    def test_empty(self):
        self.check([], [(0, 0, 0, -1, '-'), (0, 0, 1, 5, 'x')])


class Process(Base):
    def test_answers_arrive_before_the_next_question(self):
        self.build([(5, 1, 1, 'x'), (6, 1, 2, 'y')])
        for args, line, want in [(('query', self.dir / 'i'), '1\t1\t0\t-1\t-\n', '5 6\n'), (('decode',), '!!!!!!!\n', None)]:
            with subprocess.Popen([RUN, *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as p:
                for _ in range(3):
                    p.stdin.write(line); p.stdin.flush()
                    got = p.stdout.readline()
                    self.assertTrue(got.endswith('\n') and (want is None or got == want), got)
                p.stdin.close()

    def test_bad_input_is_reported_and_does_not_shift_answers(self):
        self.build([(5, 1, 1, 'x')])
        self.assertEqual(self.ask('query', self.dir / 'i', data='1\t1\t1\t-1\t-\nnope\n91\t0\t1\t-1\t-\n1\t1\t1\t-1\tx\n', ok=False), ['5', '', '', '5'])
        self.assertEqual(self.ask('decode', data='~~~~~~~\n\x20\n', ok=False), ['', ''])
        for bad in ['1\t2\t3\n', 'x\t1\t1\ta\n', '1\tnan\t1\ta\n']:
            (self.dir / 'b').write_text(bad)
            self.ask('build', self.dir / 'b', self.dir / 'j', ok=False)
            self.assertFalse((self.dir / 'j').exists())

    def test_damaged_file_is_refused(self):
        self.build(make('city', 500, 1, 1)[0])
        whole = (self.dir / 'i').read_bytes()
        for damaged in [whole[:-9], whole[:100], b'x' + whole[1:], b'']:
            (self.dir / 'i').write_bytes(damaged)
            self.assertEqual(self.ask('query', self.dir / 'i', ok=False), [])

    def test_build_is_reproducible(self):
        rows, queries = make('towns', 20000, 1, 500)
        (self.dir / 'w').write_text(text(queries))
        for options in [(), ('--workload', self.dir / 'w')]:
            images = []
            for _ in range(2):
                self.build(rows, *options)
                images.append((self.dir / 'i').read_bytes())
            self.assertEqual(*images)


class Codes(Base):
    def test_error_bound(self):
        g = random.Random(5)
        places = [(a, b) for a in range(-90, 91, 5) for b in range(-180, 181, 5)]  # patch corners
        places += [(math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)) for _ in range(40000)]
        places += [(g.gauss(35.7, .3), g.gauss(139.7, .3)) for _ in range(20000)]
        places += [(g.choice([-90, 90]) * (1 - 10 ** g.uniform(-16, -2)), g.uniform(-180, 180)) for _ in range(3000)]
        asked = [(*p, e) for p in places for e in (3, 100, 10000)]
        codes = self.ask('encode', data=text(asked))
        for (a, b, e), c, line in zip(asked, codes, self.ask('decode', data='\n'.join(codes) + '\n'), strict=True):
            self.assertTrue(c and all(33 <= ord(x) <= 126 for x in c))
            self.assertLessEqual(len(c), {3: 7, 100: 6, 10000: 4}[e])
            x, y = map(float, line.split('\t'))
            self.assertTrue(-90 <= x <= 90 and -180 <= y <= 180)
            self.assertLessEqual(distance(a, b, x, y), e, (a, b, e, c, line))

    def test_frozen_vectors(self):
        """Codes are permanent. If this fails, the atlas needs a new edition."""
        asked = [(48.8584, 2.2945, 3), (48.8584, 2.2945, 100), (48.8584, 2.2945, 10000), (0, 180, 3), (-90, 7, 100), (-33.8568, 151.2153, 3)]
        self.assertEqual(self.ask('encode', data=text(asked)), (HERE / 'vectors.txt').read_text().split('\n')[:-1])


if __name__ == '__main__':
    unittest.main()
