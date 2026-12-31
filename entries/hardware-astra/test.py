"""Differential tests. Run python3 -B test.py in the entry directory."""
from pathlib import Path
import math
import random
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'arena'))
from judge import distance, lines, oracle

rng = random.Random(712)
def run(*args, data=''):
    return subprocess.run(['./run', *args], input=data, text=True,
                          capture_output=True, check=True).stdout.splitlines()

def check(rows, queries):
    with tempfile.TemporaryDirectory(dir='.') as td:
        src, idx = Path(td)/'src', Path(td)/'idx'
        src.write_text(lines(rows))
        run('build', src, idx)
        src.unlink()
        answers = run('query', idx, data=lines(queries))
        for q, line in zip(queries, answers, strict=True):
            got = list(map(int, line.split()))
            want = oracle(rows, q)
            assert got == want, (q, len(got), len(want), set(got)^set(want))

def point():
    return rng.uniform(-90,90), rng.uniform(-180,180)

edge = [(90,180), (90,-60), (-90,45), (0,180), (0,-180), (0,0),
        (0,179.999999999), (0,-179.999999999), (89.999999,175),
        (1,1), (1,-1), (-1,1), (-1,-1)]
qs = [(*p,k,r,t) for p in edge for k in [0,1,13] for r in [-1,0,0.1]
      for t in ['-', 'a', 'absent']]
check([], qs)
for n in [1,16,17,64,65,257]:
    check([(2**63+i, *edge[i%len(edge)], 'a') for i in reversed(range(n))], qs)
def word(i):
    return 'z'+chr(97+i//26)+chr(97+i%26)
coords = edge*20 + [point() for _ in range(600)] + [
    (38+rng.gauss(0,1e-6), -121+rng.gauss(0,1e-6)) for _ in range(350)]
rows = [(i+1,*p,rng.choice(['a','a','aa','abc',word(i%600)]))
        for i,p in enumerate(coords)]
rng.shuffle(rows)
for i in range(600):
    a,b = rng.choice(coords) if i%2 else point()
    x,y = rng.choice(coords)
    d = distance(a,b,x,y)
    qs.append((a,b,rng.choice([0,1,10,100]),rng.choice([-1,d,math.nextafter(d,0)]),
               rng.choice(['-', 'a','aa','abc',word(i)])))
check(rows,qs)
# Exact and just-below boundaries with no other candidates to mask rounding.
boundaries = []
for i in range(5000):
    a,b = point()
    d = distance(a,b,37.5,-123.125)
    boundaries.extend([(a,b,0,d,'-'),(a,b,0,math.nextafter(d,0),'-')])
check([(1,37.5,-123.125,'x')],boundaries)
requests = [(*p,e) for p in edge+[point() for _ in range(5000)]
            for e in (3,100,10000)]
codes = run('encode',data=lines(requests))
decoded = run('decode',data=lines((s,) for s in codes))
worst = {}
for (a,b,e),s,out in zip(requests,codes,decoded,strict=True):
    assert len(s)=={3:7,100:6,10000:4}[e] and all(33<=ord(c)<=126 for c in s)
    x,y = map(float,out.split('\t'))
    d = distance(a,b,x,y)
    assert -90<=x<=90 and -180<=y<=180 and d<=e
    worst[e] = max(worst.get(e,0),d)
assert codes[:3]==codes[3:6] and codes[9:12]==codes[12:15]
print('PASS, sampled maximum errors (m)',worst)
