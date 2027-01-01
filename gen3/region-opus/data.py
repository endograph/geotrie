"""Write a benchmark fixture: data.py N KIND SEED OBJECTS QUERIES

mixed    five kinds equally, sizes log-uniform from 10 to 100,000, windows likewise
city     small objects in dense clusters, small windows, short intervals
tangle   everything 100,000 to 1,000,000 wide, all overlapping
coast    1% polygons and lines with 2,000 vertices among small objects
"""
import math, random, sys

n, kind, seed, out, qout = int(sys.argv[1]), sys.argv[2], int(sys.argv[3]), sys.argv[4], sys.argv[5]
rng = random.Random(f'{kind}/{seed}'); M = 1000000
clip = lambda v: max(-M, min(M, int(v)))
size = lambda lo, hi: math.exp(rng.uniform(math.log(lo), math.log(hi)))
towns = [(rng.uniform(-9e5, 9e5), rng.uniform(-9e5, 9e5), size(3000, 60000)) for _ in range(40)]


def place():
    if kind == 'city' or kind == 'coast' and rng.random() < .5:
        x, y, s = rng.choice(towns); return clip(rng.gauss(x, s)), clip(rng.gauss(y, s))
    return rng.randint(-M, M), rng.randint(-M, M)


def loop(x, y, r, m):  # rough star outline
    f = [(rng.uniform(.5, 1), rng.randint(2, 40), rng.uniform(0, 6.28)) for _ in range(4)]
    pts = []
    for i in range(m):
        a = 2 * math.pi * i / m
        s = r * (.6 + .1 * sum(w * math.sin(k * a + p) for w, k, p in f))
        pts.append((clip(x + s * math.cos(a)), clip(y + s * math.sin(a))))
    return [p for i, p in enumerate(pts) if p != pts[i - 1]] or [(x, y)]


flat = lambda pts: ' '.join(str(v) for p in pts for v in p)
with open(out, 'w') as f:
    for i in range(1, n + 1):
        x, y = place(); r = size(10, 100000) if kind == 'mixed' else size(1e5, 1e6) if kind == 'tangle' else size(5, 300)
        k = 'PLGVT'[i % 5]; big = kind == 'coast' and i % 100 in (1, 2)
        if big: r = size(20000, 200000)
        if k == 'P': f.write(f'P {i} {x} {y}\n')
        elif k == 'V':
            z = rng.randint(-200, 100); f.write(f'V {i} {x} {y} {z} {clip(x + r)} {clip(y + r * rng.uniform(.3, 3))} {z + rng.randint(1, 300)}\n')
        elif k == 'G':
            p = loop(x, y, r, 2000 if big else rng.randint(5, 24))
            f.write(f'G {i} {len(p)} {flat(p)}\n')
        else:
            m = 2000 if big else rng.randint(2, 24); a = rng.uniform(0, 6.28); p = []; t = rng.randint(-M, M - 200 * m)
            px, py = x, y
            for _ in range(m):
                p.append((clip(px), clip(py), t)); a += rng.gauss(0, .5); t += rng.randint(1, 200)
                px += r / m * 2 * math.cos(a); py += r / m * 2 * math.sin(a)
            f.write(f'{k} {i} {m} {flat(q if k == "T" else q[:2] for q in p)}\n')
with open(qout, 'w') as f:
    for i in range(4000):
        x, y = place(); w = (0 if i % 4 == 0 else size(10, 100000)) if kind == 'mixed' else (0 if i % 4 == 0 else size(10, 3000))
        z = rng.randint(-100, 0); t = rng.randint(-M, M); d = int(size(100, 300000))
        f.write(f'Q {x} {y} {z} {t} {int(x + w)} {int(y + w)} {z + 100} {t + d}\n')
