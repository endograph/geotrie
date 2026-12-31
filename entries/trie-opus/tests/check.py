"""Differential tests against the judge's oracle on hostile data.

python3 tests/check.py [seeds]   (from anywhere, runs worlds in parallel)
"""
import importlib.util
import math
import os
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path
import random
import subprocess
import sys
import tempfile

ENTRY = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location('judge', ENTRY.parent.parent/'arena/judge.py')
judge = importlib.util.module_from_spec(spec)
spec.loader.exec_module(judge)


def run(*args, data='', ok=True):
    p = subprocess.run([ENTRY/'run', *map(str, args)], input=data, text=True, capture_output=True, cwd=ENTRY)
    assert (p.returncode == 0) == ok, (args, p.returncode, p.stderr)
    return p.stdout.splitlines()


def anywhere(g):
    return math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)


def near(g, lat, lon, s):
    x = lon+g.gauss(0, s)
    return max(-90, min(90, lat+g.gauss(0, s))), (x+180) % 360-180


def seam(g):
    return near(g, g.choice([0, 52, -17]), 180, 10**g.uniform(-9, 0))

def pole(g):
    lat, lon = near(g, g.choice([90, -90]), 0, 10**g.uniform(-9, 1))
    return lat, g.choice([g.uniform(-180, 180), 180, -180, 0])

def lattice(g):            # exact ties everywhere, including across the date line
    return g.randrange(-90, 91, 10), g.randrange(-180, 181, 10)

def stack(g):              # thousands of identical and nearly identical places
    lat, lon = g.choice([(35.6, 139.7), (0, 0), (-0., 180), (51.5, -0.1)])
    return (lat, lon) if g.random() < .8 else (math.nextafter(lat, 90), lon)

def tidy(g):               # decimal coordinates, as real extracts have
    lat, lon = near(g, 48.85, 2.35, .2)
    return round(lat, 6), round(lon, 6)

def cities(g):
    lat, lon, s = g.choice([(35.6, 139.7, .1), (6.5, 3.4, .05), (-23.5, -46.6, .2), (64.1, -21.9, .02), (-77.8, 166.7, .01)])
    return near(g, lat, lon, s)

def tiny(g):               # subnormals and magnitudes no block scale can share
    return g.choice([-1, 1])*10**g.uniform(-320, 1), g.choice([-1, 1])*10**g.uniform(-320, 2)

WORLDS = [anywhere, seam, pole, lattice, stack, tidy, cities, tiny]


def world(job):
    make, n, seed = job
    g = random.Random(f'{make.__name__} {n} {seed}')
    top = g.choice([n, 10**9, 2**63])
    ids = g.sample(range(1, top+1), n) if top < 2**62 else [2**64-1-i*g.randrange(1, 5)*n for i in range(n)]
    ids = list(dict.fromkeys(ids))
    # Zipfian words, one of them confined to a hemisphere.
    names = ['w'+format(i, 'x').translate(str.maketrans('0123456789', 'ghijklmnop')) for i in range(400)]
    rows = []
    for i in ids:
        lat, lon = make(g)
        word = 'east' if lon > 0 and g.random() < .5 else names[min(399, int(g.paretovariate(.6))-1)]
        rows.append((i, lat, lon, word))
    queries = []
    for _ in range(60):
        at = g.choice([anywhere(g), make(g), g.choice(rows)[1:3] if rows else (0, 0)])
        if rows and g.random() < .5:   # radius exactly at some row's distance
            r = judge.distance(*at, *g.choice(rows)[1:3])
        else:
            r = g.choice([-1, 0, 10**g.uniform(-3, 7.4), 20015086, 20015087, 1e9])
        word = g.choice(['-', '-', 'east', names[0], names[1], names[2], g.choice(names), 'nowhere'])
        queries.append((*at, g.choice([0, 1, 2, 10, 65, 1000, n]), r, word))
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp)/'src'
        src.write_text(judge.lines(rows))
        for flags in ([], ['--address-boxes'], ['--hilbert']):
            run('build', src, Path(tmp)/'ix', *flags)
            got = run('query', Path(tmp)/'ix', data=judge.lines(queries))
            for q, line in zip(queries, got, strict=True):
                want = judge.oracle(rows, q)
                assert list(map(int, line.split())) == want, (job, flags, q, want[:9], line[:99])
        run('build', src, Path(tmp)/'ix')
        spots = [(*g.choice(rows)[1:3], 10**g.uniform(-1, 6)) for _ in range(20)] if rows else []
        codes = run('encode', data=judge.lines(spots))
        for (lat, lon, e), code, back in zip(spots, codes, run('decode', data=judge.lines((c,) for c in codes)), strict=True):
            assert judge.distance(lat, lon, *map(float, back.split('\t'))) <= e, (lat, lon, e, code)
        # Prefix lookup equals comparing address strings.
        full = run('encode', data=judge.lines((r[1], r[2], .02) for r in rows)) if make is not tiny else []
        prefixes = [f[:g.randrange(1, 5)] for f in g.sample(full, min(20, len(full)))]
        for p, line in zip(prefixes, run('within', Path(tmp)/'ix', data=judge.lines((p,) for p in prefixes)), strict=True):
            want = sorted(r[0] for r, f in zip(rows, full) if f.startswith(p))
            sure = {r[0] for r, f in zip(rows, full) if len(f) >= len(p)}
            assert [i for i in map(int, line.split()) if i in sure] == want, (job, p)
    return len(queries)*3


def refusals():
    with tempfile.TemporaryDirectory() as tmp:
        src, ix = Path(tmp)/'src', Path(tmp)/'ix'
        for text in ['1\t91\t0\ta\n', '1\t0\t181\ta\n', '0\t0\t0\ta\n', '1\t0\t0\ta\n1\t1\t1\tb\n',
                     '1\t0\t0\t-\n', '1\tnan\t0\ta\n', '1\t0\t0\n']:
            src.write_text(text)
            run('build', src, ix, ok=False)
            assert not ix.exists()
        src.write_text('7\t0\t0\ta\n')
        run('build', src, ix)
        assert run('query', ix, data='0\t0\t0\t-1\t-\n') == ['7']
        run('query', ix, data='0\t0\n', ok=False)
        ix.write_bytes(ix.read_bytes()[:-1])
        run('query', ix, ok=False)
        run('decode', data='~~~~~~~~~~~~~~~~~~~\n', ok=False)


if __name__ == '__main__':
    seeds = int(sys.argv[1]) if len(sys.argv) > 1 else 3
    refusals()
    jobs = [(w, n, s) for s in range(seeds) for w in WORLDS for n in (0, 1, 64, 65, 1100, 5000)]
    with ProcessPoolExecutor(max(1, (os.cpu_count() or 2)-3)) as pool:
        print('PASS', sum(pool.map(world, jobs)), 'answers over', len(jobs), 'worlds')
