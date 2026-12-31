"""Differential tests against the public spherical oracle."""
import random
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / 'arena'))
from judge import distance, lines, oracle


def run(command, *args, rows):
    return subprocess.run([HERE / 'run', command, *args], input=lines(rows),
                          text=True, check=True, capture_output=True).stdout.splitlines()


def check(rows, queries):
    with tempfile.TemporaryDirectory(dir=HERE) as tmp:
        src, index = Path(tmp)/'points', Path(tmp)/'index'
        src.write_text(lines(rows))
        run('build', src, index, rows=[])
        src.unlink()
        out = run('query', index, rows=queries)
        for q, line in zip(queries, out, strict=True):
            want = oracle(rows, q)
            got = list(map(int, line.split()))
            assert want == got, (q, len(want), len(got), set(want)^set(got),
                                 next(((a,b) for a,b in zip(want,got) if a!=b), None))


g = random.Random(253)
def world():
    return g.uniform(-90, 90), g.uniform(-180, 180)


edges = [(a,b) for a in [-90,-89.999999,-54,-18,0,18,54,89.999999,90]
         for b in [-180,-179.999999,-144,-36,0,36,144,179.999999,180]]
points = edges + [world() for _ in range(700)]
points += [(1+g.uniform(-1e-8,1e-8), 2) for _ in range(150)]
points += [(0,180)]*120
rows = [(2**42+i, a,b,g.choice(['a','ab','abc','z'])) for i,(a,b) in enumerate(points)]
g.shuffle(rows)
qs = [(*p,k,r,t) for p in edges+[(1,2)] for k,r,t in [
    (0,0,'-'),(5,-1,'-'),(0,100,'abc'),(22,13000000,'a'),(2,-1,'missing')]]
qs += [(*world(),0,-1,'-') for _ in range(10)]
for _ in range(150):
    p = world()
    qs.append((*p,0,distance(*p,*g.choice(points)),'-'))
check([],qs[:2])
check(rows[:10],qs[:20])
check(rows,qs)

requests = [(*p,e) for p in points+[world() for _ in range(5000)] for e in (3,100,10000)]
codes = run('encode', rows=requests)
centers = run('decode',rows=[(s,) for s in codes])
seen = {}
for (a,b,e),s,line in zip(requests,codes,centers,strict=True):
    x,y = map(float,line.split('\t'))
    assert -90 <= x <= 90 and -180 <= y <= 180 and distance(a,b,x,y) <= e
    assert len(s)=={3:7,100:6,10000:4}[e] and all(33<=ord(c)<=126 for c in s)
    canonical = (a,0 if abs(a)==90 else -180 if b==180 else b,e)
    assert seen.setdefault(canonical,s)==s
print('PASS',len(qs)+22,'queries and',len(requests),'addresses')

# Python's pow(x, 2) can round differently from x*x. Check both sides
# of the inclusive cutoff with radii derived directly from the oracle.
import math
p = (29.081238745,-128.6712334)
boundary = []
for q in [world() for _ in range(5000)]:
    r = distance(*q,*p)
    boundary.extend([(*q,0,r,'-'), (*q,0,math.nextafter(r,0.),'-')])
check([(1,*p,'a')],boundary)
print('PASS',len(boundary),'adjacent floating-point radii')
