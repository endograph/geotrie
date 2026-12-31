"""Synthetic datasets. Standard library only, no external data."""
import math
from random import Random


def sphere(g):
    return math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)


def wrap(lat, lon):
    return min(90., max(-90., lat)), (lon + 180) % 360 - 180


def zipf_names(n):
    return [f'w{chr(97+i%26)}{chr(97+i//26%26)}{chr(97+i//676%26)}' for i in range(n)]


def make(kind, n, seed=1):
    """Rows of (id, lat, lon, token) and a function drawing query origins."""
    g = Random(seed)
    if kind == 'judge':     # one city plus a sphere, 17-digit floats, three tokens
        def point():
            if g.random() < .75:
                return g.gauss(37.77, .03), g.gauss(-122.42, .04)
            return sphere(g)
        toks = lambda p: g.choices(['coffee', 'ramen', 'rare'], [80, 19, 1])[0]
    elif kind == 'planet':  # 300 cities of Zipf size, 6 decimals, 2000 Zipf tokens
        cities = [(*sphere(g), g.uniform(.02, .3)) for _ in range(300)]
        weights = [1/(i+1) for i in range(300)]
        names = zipf_names(2000)
        cum, total = [], 0
        for i in range(len(names)):
            total += 1/(i+1)
            cum.append(total)
        def point():
            if g.random() < .05:
                p = sphere(g)
            else:
                a, b, s = g.choices(cities, weights)[0]
                p = wrap(g.gauss(a, s), g.gauss(b, s))
            return round(p[0], 6), round(p[1], 6)
        toks = lambda p: g.choices(names, cum_weights=cum)[0]
    elif kind == 'patchwork':  # vocabulary depends on where you are
        cities = [(*sphere(g), i) for i in range(40)]
        shapes = [[1], [80, 19, 1], [1]*12, [.5**i for i in range(10)], [97]+[.03]*100]
        def point():
            a, b, _ = g.choice(cities)
            p = wrap(g.gauss(a, .05), g.gauss(b, .05))
            return round(p[0], 5), round(p[1], 5)
        def toks(p):
            i = min(cities, key=lambda c: (c[0]-p[0])**2+(c[1]-p[1])**2)[2]
            w = shapes[i % len(shapes)]
            return f't{g.choices(range(len(w)), w)[0]}'
    elif kind == 'uniform':  # two even tokens over the sphere
        point = lambda: sphere(g)
        toks = lambda p: g.choice(['a', 'b'])
    else:
        raise ValueError(kind)
    ids = list(range(1, n+1))
    g.shuffle(ids)
    rows = []
    for i in ids:
        p = point()
        rows.append((i, *p, toks(p)))
    return rows, point


def queries(rows, point, n, k, radius, mode, seed=2):
    """mode: any, common (token of a random row) or flat (random vocabulary entry)."""
    g = Random(seed)
    vocabulary = sorted({r[3] for r in rows})
    pick = {'any': lambda: '-', 'common': lambda: g.choice(rows)[3], 'flat': lambda: g.choice(vocabulary)}[mode]
    return [(*point(), k, radius, pick()) for _ in range(n)]


def lines(rows):
    return ''.join('\t'.join(map(str, r)) + '\n' for r in rows)
