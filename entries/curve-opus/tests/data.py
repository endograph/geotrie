"""Synthetic places and queries. usage: data.py SHAPE N SEED POINTS QUERIES"""
import bisect
import itertools
import math
import random
import sys


def shape(name, g):
    """Returns a point sampler and a word sampler."""
    def sphere():
        return math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)

    def wrap(a, b):
        return max(-90., min(90., a)), (b + 180) % 360 - 180

    three = lambda: g.choices(['coffee', 'ramen', 'rare'], [80, 19, 1])[0]
    if name == 'city':  # the public fixture's mixture
        return lambda: (g.gauss(37.77, .03), g.gauss(-122.42, .04)) if g.random() < .75 else sphere(), three
    if name == 'sphere':
        return sphere, three
    size = [1 / (i + 1) for i in range(3000)]
    total = list(itertools.accumulate(size))
    pick = lambda t: bisect.bisect(t, g.random() * t[-1])
    word_total = list(itertools.accumulate(1 / (i + 1) for i in range(5000)))
    word = lambda: 'w' + ''.join(chr(97 + int(c)) for c in str(pick(word_total)))
    if name == 'towns':  # Zipf towns, Zipf words, five decimals
        towns = [(*sphere(), .1 * s ** .3) for s in size]
        def point():
            a, b, s = towns[pick(total)]
            a, b = wrap(a + g.gauss(0, s), b + g.gauss(0, s) / max(.05, math.cos(math.radians(a))))
            return round(a, 5), round(b, 5)
        return point, word
    if name == 'roads':  # places strung along diagonal lines, date line included
        roads = [(g.uniform(-60, 60), g.choice([g.uniform(-180, 180), 179.9]), g.uniform(0, 6.3), g.uniform(.05, 2)) for _ in range(2000)]
        def point():
            a, b, t, s = g.choice(roads)
            r = g.random() * s
            return wrap(a + r * math.sin(t) + g.gauss(0, 1e-4), b + r * math.cos(t) + g.gauss(0, 1e-4))
        return point, word
    raise ValueError(name)


ASK = [(1, -1), (10, -1), (100, 50000), (0, 1000), (10, 10000000)]


def make(name, n, seed, queries=4000):
    g = random.Random(seed)
    point, word = shape(name, g)
    ids = list(range(1, n + 1))
    g.shuffle(ids)
    rows = [(i, *point(), word()) for i in ids]
    asked = []
    for i in range(queries):
        term = '-' if i % 2 else (word() if i % 4 else g.choice(['coffee', 'ramen', 'rare', 'missing', 'wb', 'wbc', 'wbca']))
        asked.append((*point(), *ASK[i // 4 % 5], term))
    return rows, asked


if __name__ == '__main__':
    rows, asked = make(sys.argv[1], int(sys.argv[2]), int(sys.argv[3]))
    for path, table in zip(sys.argv[4:], (rows, asked)):
        with open(path, 'w') as f:
            f.writelines('\t'.join(map(str, r)) + '\n' for r in table)
