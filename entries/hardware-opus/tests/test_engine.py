"""python3 tests/test_engine.py [Class ...]. Classes are independent; run them side by side."""
import math
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
ENTRY = HERE.parent
sys.dont_write_bytecode = True
sys.path[:0] = [str(HERE), str(ENTRY.parent.parent/'arena')]
from gen import KINDS, globe, make, tsv
from judge import distance, oracle

ENGINE = ENTRY/'engine'


def run(*args, data='', engine=ENGINE, ok=True):
    r = subprocess.run([str(engine), *map(str, args)], input=data, text=True, capture_output=True, timeout=100)
    if ok and r.returncode:
        raise AssertionError((args, r.returncode, r.stderr[-400:]))
    return r if not ok else r.stdout


class Case(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)

    def index(self, rows, name='i', engine=ENGINE):
        p, i = self.dir/'points', self.dir/name
        p.write_text(tsv(rows))
        run('build', p, i, engine=engine)
        return p, i

    def same(self, queries, got, want):
        got, want = got.split('\n'), want.split('\n')
        self.assertEqual(len(got), len(queries)+1)
        self.assertEqual(len(want), len(queries)+1)
        for q, a, b in zip(queries, got, want):
            if a != b:
                self.fail((q, 'got', a[:200], 'want', b[:200]))


class Metric(Case):
    def test_bitwise_against_python(self):
        g = random.Random(1)
        pairs = []
        for i in range(150000):
            a, b = globe(g)
            m = i % 6
            e = 10**g.uniform(-17, -3)
            x, y = [globe(g), (a+e, b-e), (-a+e, b+180 if b < 0 else b-180), (a, -b), (g.choice([90., -90.]), 3.),
                    (round(a, 3), round(b, 3))][m]
            x, y = max(-90, min(90, x)), max(-180, min(180, y))
            pairs.append((a, b, x, y))
        out = run('metric', data=tsv(pairs)).splitlines()
        for (a, b, x, y), line in zip(pairs, out, strict=True):
            la, lo, d = map(float.fromhex, line.split())
            self.assertEqual((la, lo), (a, b))
            self.assertEqual(d, distance(a, b, x, y), (a, b, x, y))

    def test_number_forms(self):
        g = random.Random(2)
        text = ['0', '-0', '-0.0', '90', '-90.000', '1e-5', '5e-324', '4.35', '.5', '5.', '+7', '1E1',
                '0.1000000000000000055511151231257827021181583404541015625', '8.5'+'0'*30]
        for _ in range(100000):
            v = g.uniform(-90, 90)*10**g.choice([0, 0, 0, -3, -9])
            text.append(g.choice([repr(v), f'{v:.{g.randrange(18)}f}']))
        for s, line in zip(text, run('metric', data=''.join(f'{s}\t0\t0\t0\n' for s in text)).splitlines(), strict=True):
            self.assertEqual(float.fromhex(line.split()[0]), float(s), s)


class Small(Case):
    """Directly against the judge's oracle, all distributions and boundary sizes."""
    def check(self, kinds, sizes, nq):
        for kind in kinds:
            for n in sizes:
                with self.subTest(kind=kind, n=n):
                    rows, queries = make(kind, n, 3, nq, wide=n == 65)
                    # Radii exactly at, and one ulp under, a reference distance.
                    for a, b, k, r, t in queries[:nq//3]:
                        if rows:
                            d = distance(a, b, *random.Random(n).choice(rows)[1:3])
                            queries += [(a, b, 0, d, '-'), (a, b, 5, math.nextafter(d, 0), t)]
                    p, i = self.index(rows)
                    self.assertEqual(run('verify', i), 'ok\n')
                    want = ''.join(' '.join(map(str, oracle(rows, q)))+'\n' for q in queries)
                    self.same(queries, run('query', i, data=tsv(queries)), want)
                    self.same(queries, run('scan', p, data=tsv(queries)), want)

    def test_boundary_sizes(self):
        self.check(['city', 'copies', 'seams'], [0, 1, 2, 8, 63, 64, 65, 128, 129, 1024, 1025], 30)

    def test_distributions(self):
        self.check(KINDS, [3000], 60)


class Medium(Case):
    """Against the exhaustive native control that Small ties to the oracle."""
    def test_distributions(self):
        for kind in KINDS:
            with self.subTest(kind=kind):
                rows, queries = make(kind, 40000, 5, 400)
                p, i = self.index(rows)
                self.same(queries, run('query', i, data=tsv(queries)), run('scan', p, data=tsv(queries)))


class Scalar(Case):
    """The portable path must write the same file and give the same answers."""
    def test_equal(self):
        other = self.dir/'scalar'
        subprocess.run([str(ENTRY/'prepare')], check=True, timeout=100,
                       env={'PATH': '/usr/bin:/bin', 'OUT': str(other), 'CXXFLAGS': '-DGT_SCALAR'})
        for kind in KINDS:
            with self.subTest(kind=kind):
                rows, queries = make(kind, 9000, 6, 300)
                _, a = self.index(rows, 'a')
                _, b = self.index(rows, 'b', other)
                self.assertEqual(a.read_bytes(), b.read_bytes())
                self.same(queries, run('query', a, data=tsv(queries)), run('query', a, data=tsv(queries), engine=other))


class Codec(Case):
    def check(self, requests):
        codes = run('encode', data=tsv(requests)).split('\n')[:-1]
        back = run('decode', data=''.join(c+'\n' for c in codes)).split('\n')[:-1]
        self.assertEqual((len(codes), len(back)), (len(requests),)*2)
        for (a, b, e), c, line in zip(requests, codes, back):
            x, y = map(float, line.split('\t'))
            self.assertTrue(c and all(33 <= ord(ch) <= 126 for ch in c), c)
            self.assertLessEqual(len(c), {3: 7, 100: 6, 10000: 4}[e], (a, b, e, c))
            self.assertTrue(-90 <= x <= 90 and -180 <= y <= 180)
            self.assertLessEqual(distance(a, b, x, y), e, (a, b, e, c, x, y))

    def test_random_and_seams(self):
        g = random.Random(8)
        seam = make('seams', 12000, 1, 0)[0]
        self.check([(*p, e) for p in [globe(g) for _ in range(30000)]+[r[1:3] for r in seam] for e in (3, 100, 10000)])

    def test_worst_places_in_the_cover(self):
        self.check([(float(a), float(b), int(e)) for a, b, e in
                    (s.split('\t') for s in run('grid').splitlines()) if float(b) <= 180])

    def test_golden(self):
        self.assertEqual(run('encode', data='37.77\t-122.42\t3\n37.77\t-122.42\t100\n37.77\t-122.42\t10000\n'),
                         (HERE/'golden.txt').read_text())


class Protocol(Case):
    def test_persistent_round_trips(self):
        rows, queries = make('city', 2000, 1, 50)
        _, i = self.index(rows)
        p = subprocess.Popen([str(ENTRY/'run'), 'query', str(i)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             text=True, bufsize=1)
        for q in queries:
            p.stdin.write(tsv([q])); p.stdin.flush()
            self.assertEqual(p.stdout.readline(), ' '.join(map(str, oracle(rows, q)))+'\n')
        p.stdin.close()
        self.assertEqual(p.wait(5), 0)
        p.stdout.close()

    def test_rejects_damage(self):
        rows, _ = make('city', 500, 1, 0)
        _, i = self.index(rows)
        good = i.read_bytes()
        for bad in (b'', good[:100], good[:-1], b'x'+good[1:], good[:40]+b'\xff'+good[41:]):
            i.write_bytes(bad)
            self.assertNotEqual(run('query', i, data='0\t0\t1\t-1\t-\n', ok=False).returncode, 0)
        i.write_bytes(good[:-9]+bytes([good[-9] ^ 1])+good[-8:])
        self.assertNotEqual(run('verify', i, ok=False).returncode, 0)

    def test_rejects_bad_input(self):
        _, i = self.index([(1, 0., 0., 'a')])
        for q in ('91\t0\t1\t1\t-', '0\tnan\t1\t1\t-', '0\t0\t-1\t1\t-', '0\t0\t1\t1', '0\t0\t1\t1\t-\t-', ''):
            self.assertEqual(run('query', i, data=q+'\n', ok=False).returncode, 2, q)
        for c in ('a b', '~'*7, '~'*9, ''):
            self.assertEqual(run('decode', data=c+'\n', ok=False).returncode, 2, c)
        for r in ('0\t0\t0\ta', 'x\t0\t0\ta', '1\t0\t181\ta', '1\t0\t0', '1\t0\t0\t'):
            (self.dir/'p').write_text(r+'\n')
            self.assertEqual(run('build', self.dir/'p', self.dir/'q', ok=False).returncode, 2, r)
            self.assertFalse((self.dir/'q').exists())

    def test_build_is_deterministic(self):
        rows, _ = make('zipf', 60000, 1, 0)
        a = self.index(rows, 'a')[1].read_bytes()
        self.assertEqual(a, self.index(rows, 'b')[1].read_bytes())


if __name__ == '__main__':
    unittest.main()
