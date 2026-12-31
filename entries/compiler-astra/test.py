"""Standalone protocol tests. Run with python3 test.py from this directory."""
import math
import os
from pathlib import Path
import random
import subprocess
import tempfile


rng = random.Random(7701)
run = os.getenv('ASTRA_RUN', './run')


def distance(a, b, x, y):
    # Reproduce the mission oracle's arithmetic for boundary checks.
    b = -180 if b == 180 else b
    y = -180 if y == 180 else y
    if a == x and (abs(a) == 90 or (b-y) % 360 == 0):
        return 0.
    if abs(a) == 90 or abs(x) == 90:
        return 6371000 * math.radians(abs(a-x))
    d = math.radians((y-b+180) % 360-180)
    p, q = math.radians(a), math.radians(x)
    h = math.sin((p-q)/2)**2 + math.cos(p)*math.cos(q)*math.sin(d/2)**2
    return 12742000 * math.asin(math.sqrt(min(1., h)))


def lines(rows):
    return ''.join('\t'.join(map(str, row))+'\n' for row in rows)


def call(mode, rows, *files):
    result = subprocess.run([run, mode, *files], input=lines(rows), text=True,
                            stdout=subprocess.PIPE, check=True)
    return result.stdout.splitlines()


def check(rows, queries):
    with tempfile.TemporaryDirectory(dir='.') as tmp:
        src, dest = Path(tmp)/'points', Path(tmp)/'index'
        src.write_text(lines(rows))
        assert not call('build', [], src, dest)
        src.unlink()
        answers = call('query', queries, dest)
        for query, answer in zip(queries, answers, strict=True):
            a,b,k,r,t = query
            expected = sorted((d,i) for i,x,y,w in rows if t in ('-',w)
                              and ((d:=distance(a,b,x,y)) <= r or r < 0))
            got = list(map(int, answer.split()))
            want = [i for _,i in expected[:k or None]]
            assert got == want, (query, got[:10], want[:10])
        print('pass', len(rows), 'points', len(queries), 'queries', dest.stat().st_size, 'bytes')


def point():
    return rng.uniform(-90,90), rng.uniform(-180,180)


def search():
    places = [(0,180),(0,-180),(90,35),(90,-150),(-90,10),(0,0),
              (0,1),(0,-1),(1,0),(-1,0),(89.999999,0),(0,179.999999)]
    queries = [(a,b,k,r,t) for a,b in places for k in (0,1,4)
               for r in (-1,0,1) for t in ('-', 'a', 'missing')]
    check([], queries)
    check([(2**64-1-i,x,y,'a') for i,(x,y) in enumerate(places)], queries)
    check([(i,0,180,'a') for i in range(2048,0,-1)], queries)
    vocab = [chr(97+i//26)+chr(97+i%26) for i in range(237)]
    rows = [(2**64-1-i,x,y,'a') for i,(x,y) in enumerate(places)]
    for i in range(5000):
        x,y = [point(),(45+rng.random()*1e-7,-70),(0,180),
               (0,rng.uniform(-180,180)),(89.99,rng.uniform(-180,180))][i%5]
        rows.append((i+1,x,y,rng.choice(vocab)))
    rng.shuffle(rows)
    for i in range(350):
        _,x,y,t = rng.choice(rows)
        a,b = rng.choice([point(),(x,y),rng.choice(places)])
        r = distance(a,b,x,y)
        queries.append((a,b,rng.choice([0,1,7,100]),rng.choice(
            [-1,r,math.nextafter(r,0),1000]),rng.choice([t,'-',rng.choice(vocab)])))
    check(rows, queries)


def codes():
    requests = [(a,b,e) for e in (3,100,10000) for a,b in
                ([(i,j) for i in (-90,0,90) for j in (-180,0,180)]
                 + [point() for _ in range(5000)])]
    codes = call('encode',requests)
    decoded = call('decode',[(s,) for s in codes])
    maxima = {}
    for (a,b,e),s,line in zip(requests,codes,decoded,strict=True):
        assert all(33<=ord(c)<=126 for c in s)
        x,y = map(float,line.split('\t'))
        d = distance(a,b,x,y)
        assert -90<=x<=90 and -180<=y<=180 and d<=e, (a,b,e,s,x,y,d)
        maxima[e] = max(maxima.get(e,0),d)
    print('pass',len(codes),'addresses, maximum observed errors',maxima)


if __name__ == '__main__':
    search()
    codes()
