"""Region atlas tests. python3 -B test.py [rounds] [seed] [workers]. Writes only to ./tmp.

The oracle shares no code or method with the engine: segments are clipped with
Fractions, and polygons use a winding number. Small grids make touching, collinear
and corner cases common, and tiny leaf capacities force deep splits on few objects.
"""
import os, random, subprocess, sys
from concurrent.futures import ProcessPoolExecutor
from fractions import Fraction
from functools import cmp_to_key
from pathlib import Path

ROOT = Path(__file__).resolve().parent
TMP = ROOT / 'tmp'
M = 1000000


def clipped(a, b, lo, hi):
    s, e = Fraction(0), Fraction(1)
    for p, q, l, h in zip(a, b, lo, hi):
        if p == q:
            if not l <= p <= h:
                return False
            continue
        u, v = sorted((Fraction(l - p, q - p), Fraction(h - p, q - p)))
        s, e = max(s, u), min(e, v)
    return s <= e


def winding(ring, x, y):
    n = 0
    for (ax, ay), (bx, by) in zip(ring, ring[1:]):
        side = (bx - ax) * (y - ay) - (x - ax) * (by - ay)
        if ay <= y < by and side > 0:
            n += 1
        elif by <= y < ay and side < 0:
            n -= 1
    return n


def hit(row, q):
    k, _, *d = row
    lo, hi = q[:4], q[4:]
    if k == 'V':
        return all(d[i] <= hi[i] and d[i + 3] >= lo[i] for i in range(3))
    if not lo[2] <= 0 <= hi[2]:
        return False
    if k == 'P':
        return lo[0] <= d[0] <= hi[0] and lo[1] <= d[1] <= hi[1]
    w = 3 if k == 'T' else 2
    pts = [tuple(d[i:i + w]) for i in range(1, len(d), w)]
    if k == 'G':
        pts.append(pts[0])
    if len(pts) == 1:
        pts *= 2
    l, h = (lo[0], lo[1], lo[3]), (hi[0], hi[1], hi[3])
    return any(clipped(a, b, l, h) for a, b in zip(pts, pts[1:])) or k == 'G' and winding(pts, lo[0], lo[1]) != 0


def fan(rng, x, y, r):  # star-shaped around (x, y), simple by construction
    pts = {}
    for _ in range(rng.randint(3, 14)):
        dx, dy = rng.randint(-r, r), rng.randint(-r, r)
        if dx or dy:
            from math import gcd
            g = gcd(dx, dy)
            pts[dx // g, dy // g] = (dx, dy)
    half = lambda p: p[1] < 0 or p[1] == 0 and p[0] < 0
    cross = lambda a, b: a[0] * b[1] - a[1] * b[0]
    order = sorted(pts.values(), key=cmp_to_key(lambda a, b: half(a) - half(b) or (-1 if cross(a, b) > 0 else 1)))
    if len(order) < 3:
        return [(x, y), (x + r, y), (x, y + r)]
    wide = [i for i in range(len(order)) if cross(order[i - 1], order[i]) <= 0]
    if wide:
        order.insert(wide[0], (0, 0))
    return [(x + a, y + b) for a, b in order]


def comb(rng, x, y, r):  # deep concavities with axis-parallel edges
    teeth, w = rng.randint(1, 5), max(1, r // 8)
    top = []
    for i in range(teeth):
        h = rng.randint(1, max(1, r))
        top += [(x + 2 * i * w, y + w + h), (x + (2 * i + 1) * w, y + w + h), (x + (2 * i + 1) * w, y + w), (x + (2 * i + 2) * w, y + w)]
    return [(x + 2 * teeth * w, y), (x, y)] + top


def objects(rng, n, span, sizes):
    ids = rng.sample(range(1, 2**32), n) if rng.random() < .5 else rng.sample(range(1, 2 * n + 1), n)
    c = lambda v: max(-M, min(M, v))
    rows = []
    for i in ids:
        k, r = rng.choice('PLGVT'), rng.choice(sizes)
        x, y, z = (rng.randint(-span, span) for _ in range(3))
        near = lambda v: c(v + rng.randint(-r, r))
        if k == 'P':
            rows.append([k, i, x, y])
        elif k == 'V':
            p = [sorted((c(v), near(v))) for v in (x, y, z)]
            rows.append([k, i, *(a for a, _ in p), *(b for _, b in p)])
        elif k == 'G':
            pts = rng.choice((fan, comb))(rng, x, y, r)
            if any(abs(v) > M for p in pts for v in p):
                pts = [(c(x), c(y)), (c(x) - (1 if x > 0 else -1), c(y)), (c(x), c(y) - (1 if y > 0 else -1))]
            if rng.random() < .5:
                pts.reverse()
            j = rng.randrange(len(pts))
            pts = pts[j:] + pts[:j]
            rows.append([k, i, len(pts), *(v for p in pts for v in p)])
        else:
            m = rng.choice((1, 2, 3, 5, 9, 20))
            pts = [[x, y]]
            for _ in range(m - 1):
                pts.append([near(pts[-1][0]), near(pts[-1][1])])
            if k == 'T':
                times = sorted(rng.sample(range(max(-M, z - 20 * max(r, 2)), min(M, z + 20 * max(r, 2)) + 1), m))
                pts = [[*p, t] for p, t in zip(pts, times)]
            rows.append([k, i, m, *(v for p in pts for v in p)])
    return rows


def windows(rng, n, span, sizes, rows):
    out = [(-M,) * 4 + (M,) * 4, (0,) * 8, (M,) * 8, (-M,) * 8, (-10**12,) * 4 + (10**12,) * 4]
    while len(out) < n:
        p = [rng.randint(-span, span) for _ in range(4)]
        if rows and rng.random() < .5:  # start on a vertex
            k, _, *d = rng.choice(rows)
            if k in 'LG':
                j = 1 + 2 * rng.randrange(d[0]); p[:2] = d[j:j + 2]; p[2] = 0
            elif k == 'T':
                j = 1 + 3 * rng.randrange(d[0]); p = [d[j], d[j + 1], 0, d[j + 2]]
            else:
                p[:2] = d[:2]; p[2] = 0 if k == 'P' else d[rng.choice((2, 5))]
        if rng.random() < .4:
            p[2] = 0
        q = []
        for v in p:
            a, b = rng.choice((0, 0, 1, *sizes)), rng.choice((0, 0, 1, *sizes))
            j = rng.choice((0, 1, -1, 0))
            q.append((v + j - a, v + j + b))
        out.append(tuple(a for a, _ in q) + tuple(b for _, b in q))
    return out


def engine(binary, *args, data=None):
    r = subprocess.run([str(ROOT / 'bin' / binary), *map(str, args)], input=data, capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(f'engine failed: {r.stderr[:2000]}')
    return r.stdout.splitlines()


def check(name, rows, qs, knobs, binary='checked'):
    TMP.mkdir(exist_ok=True)
    src, idx = TMP / f'in-{os.getpid()}', TMP / f'index-{os.getpid()}'
    src.write_text(''.join(' '.join(map(str, r)) + '\n' for r in rows))
    engine(binary, 'build', src, idx, *knobs)
    got = engine(binary, 'query', idx, data=''.join('Q ' + ' '.join(map(str, q)) + '\n' for q in qs))
    assert len(got) == len(qs), (name, len(got), len(qs))
    hits = 0
    for q, line in zip(qs, got):
        want = sorted(r[1] for r in rows if hit(r, q)); hits += len(want)
        if list(map(int, line.split())) != want:
            have = set(map(int, line.split()))
            raise SystemExit(f'{name} {knobs} {q}\n missing {[r for r in rows if r[1] in set(want) - have][:3]}\n extra {[r for r in rows if r[1] in have - set(want)][:3]}')
    return hits


def errors():
    idx, src = TMP / 'bad', TMP / 'bad.txt'
    cases = ['P 1 2', 'P 0 1 1', 'P 1 1 1\nP 1 2 2', 'X 1 2 3', 'V 1 1 0 0 0 0 0', 'T 1 2 0 0 5 0 0 5',
             'P 1 1000001 0', 'L 1 3 0 0 1 1', 'P 1 1 1 1', 'P 1 1.5 2', 'P 4294967296 0 0']
    for text in cases:
        src.write_text(text + '\n')
        r = subprocess.run([ROOT / 'bin/checked', 'build', src, idx], capture_output=True, text=True)
        assert r.returncode == 1 and 'region-opus' in r.stderr and not idx.exists(), (text, r)
    src.write_text('P 7 1 1\n'); engine('checked', 'build', src, idx)
    data = idx.read_bytes(); idx.write_bytes(data[:-1])
    assert subprocess.run([ROOT / 'bin/checked', 'query', idx], input='', capture_output=True, text=True).returncode == 1
    idx.write_bytes(data)
    p = subprocess.Popen([ROOT / 'run', 'query', idx], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    for q, want in (('1 1 0 0 1 1 0 0', '7\n'), ('2 1 0 0 2 1 0 0', '\n'), ('0 0 0 0 1 1 0 0', '7\n')):
        p.stdin.write('Q ' + q + '\n'); p.stdin.flush()
        assert p.stdout.readline() == want  # interactive: answered before EOF
    p.stdin.write('Q 1 1 0 0 1 1 0 0'); p.stdin.close()  # final line without newline
    assert p.stdout.read() == '7\n' and p.wait() == 0
    idx.unlink(); src.unlink()


SHAPES = [('grid', 6, (1, 2, 5)), ('small', 40, (1, 3, 20, 60)), ('mixed', 3000, (1, 30, 900, 5000)),
          ('huge', M, (1, 5000, 400000, M)), ('edge', M, (1, 2, 40)), ('wide', 70000, (1, 200, 33000, 70000))]
KNOBS = [(), (1, 64, 8), (2, 8, 8), (1, 300, 8), (1, 16, 16), (1, 64, 16), (3, 4, 16)]  # cap, credit, fan


def trial(job):
    seed, i = job
    rng = random.Random(f'{seed}/{i}'); name, span, sizes = SHAPES[i % len(SHAPES)]
    rows = objects(rng, rng.choice((1, 2, 9, 40, 150)), span, sizes)
    if name == 'edge':  # crowd the domain corner
        for r in rows:
            if r[0] == 'P': r[2:4] = [M - rng.randint(0, 3), M - rng.randint(0, 3)]
    qs = windows(rng, 160, span, sizes, rows); hits = queries = 0
    for k in (KNOBS[0], rng.choice(KNOBS[1:4]), rng.choice(KNOBS[4:])):
        try:
            hits += check(f'{name}/{i}', rows, qs, k, os.environ.get('ENGINE', 'checked')); queries += len(qs)
        except SystemExit as e:  # would silently kill a pool worker
            raise RuntimeError(str(e)) from None
    return queries, hits


def main():
    rounds, seed, workers = (int(a) if a else d for a, d in zip(sys.argv[1:4] + [''] * 3, (120, 1, 5)))
    TMP.mkdir(exist_ok=True)
    if 'ENGINE' not in os.environ:
        builds = [subprocess.Popen([ROOT / 'prepare'], env={**os.environ, 'SANITIZE': v}) for v in ('', '1')]
        assert not any([b.wait() for b in builds])
        errors()
        check('empty', [], windows(random.Random(0), 6, 5, (1,), []), ())
    with ProcessPoolExecutor(workers) as pool:
        done = list(pool.map(trial, ((seed, i) for i in range(rounds))))
    for f in [*TMP.glob('in-*'), *TMP.glob('index-*')]:
        f.unlink()
    print(f'PASS {sum(q for q, _ in done)} queries, {sum(h for _, h in done)} hits, seed {seed}')


if __name__ == '__main__':
    main()
