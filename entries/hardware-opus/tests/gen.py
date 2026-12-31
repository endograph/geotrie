"""Seeded synthetic workloads. python3 tests/gen.py KIND N SEED POINTS QUERIES [NQ]"""
import math
import random
import sys


def globe(g):
    return math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)


def clamp(a, b):
    return max(-90., min(90., a)), (b+180) % 360-180


def places(kind, g):
    """Return a sampler of (lat, lon)."""
    if kind == 'uniform':
        return lambda: globe(g)
    if kind in ('city', 'zipf', 'absent'):
        towns = [(*globe(g), g.uniform(.01, .2)) for _ in range(40)]
        weight = [1/(i+1) for i in range(40)]
        def town():
            if g.random() < .15:
                return globe(g)
            a, b, s = g.choices(towns, weight)[0]
            return clamp(g.gauss(a, s), g.gauss(b, s/max(.05, math.cos(math.radians(a)))))
        return town
    if kind == 'metre':       # everything inside a few metres, below single precision
        a, b = globe(g)
        return lambda: clamp(a+g.uniform(-1e-5, 1e-5), b+g.uniform(-1e-5, 1e-5))
    if kind == 'copies':      # few distinct coordinates, huge ties
        pool = [globe(g) for _ in range(7)]
        return lambda: g.choice(pool)
    if kind == 'lattice':     # symmetric exact ties and rounding ties
        return lambda: (float(g.randrange(-90, 91, 5)), float(g.randrange(-180, 181, 5)))
    if kind == 'decimal':
        return lambda: tuple(round(x, 2) for x in clamp(g.gauss(-33.9, .3), g.gauss(151.2, .3)))
    if kind == 'seams':
        def seam():
            e = 10**g.uniform(-16, 0)*g.choice([-1, 1])
            return g.choice([(g.choice([-90., 90.]), g.uniform(-180, 180)),
                             (90-abs(e), g.uniform(-180, 180)), (-90+abs(e), g.uniform(-180, 180)),
                             (g.uniform(-1, 1), g.choice([-180., 180.])), (e, 180-abs(e)), (e, -180+abs(e)),
                             (0., 0.), (-0., -0.), (e, -e)])
        return seam
    raise ValueError(kind)


KINDS = ['uniform', 'city', 'zipf', 'absent', 'metre', 'copies', 'lattice', 'decimal', 'seams']


def make(kind, n, seed, nq=200, wide=False):
    g = random.Random(f'{kind}{n}{seed}')
    draw = places(kind, g)
    if kind == 'zipf':
        cum, words = [], []
        for i in range(max(3, n//20)):
            words.append('w'+''.join(chr(97+int(c)) for c in str(i)))
            cum.append((cum[-1] if cum else 0)+1/(i+1))
        word = lambda p: g.choices(words, cum_weights=cum)[0]
    elif kind == 'absent':    # both tokens are common, each owns a hemisphere
        words = ['east', 'west']
        word = lambda p: words[p[1] < 0]
    else:
        words = ['coffee', 'ramen', 'rare', 'x']
        word = lambda p: g.choices(words, [79, 19, 1, 1])[0]
    top = 2**64-1 if wide else 20*n+1
    ids = g.sample(range(1, min(top, 2**62)), n) if not wide else [top-i*7 for i in range(n)]
    rows = []
    for i in ids:
        p = draw()
        rows.append((i, *p, word(p)))
    queries = []
    for _ in range(nq):
        a, b = draw() if g.random() < .7 else globe(g)
        if g.random() < .1:   # antipode of a place
            a, b = clamp(-a, b+180)
        if rows and g.random() < .2:
            a, b = g.choice(rows)[1:3]
        k = g.choice([0, 1, 1, 10, 10, 100, 1000])
        r = g.choice([-1, -1, -1, 0, 1, 1000, 50000, 1e7, 6371000*math.pi, 3e7])
        if n > 50000 and k == 0 and r not in (0, 1, 1000):
            k = 10
        t = '-' if g.random() < .4 else 'missing' if g.random() < .05 else g.choice(rows)[3] if rows else 'x'
        queries.append((a, b, k, r, t))
    return rows, queries


def tsv(rows):
    return ''.join('\t'.join(map(str, r))+'\n' for r in rows)


if __name__ == '__main__':
    kind, n, seed, p, q = sys.argv[1:6]
    rows, queries = make(kind, int(n), seed, int((sys.argv+[200])[6]))
    open(p, 'w').write(tsv(rows))
    open(q, 'w').write(tsv(queries))
