"""Exact closed-window intersection oracle and persistent-file smoke judge."""
import argparse
from fractions import Fraction
from pathlib import Path
import random
import subprocess
import tempfile
import time


def crosses(a, b, bounds):
    # Intersect the valid segment parameter intervals on all axes.
    first, last = 0, 1
    for start, end, (lo, hi) in zip(a, b, bounds, strict=True):
        if min(start, end) > hi or max(start, end) < lo:
            return False
        if start != end:
            u = Fraction(lo-start, end-start)
            v = Fraction(hi-start, end-start)
            first, last = max(first, min(u,v)), min(last, max(u,v))
            if first > last:
                return False
    return True


def hits(row, q):
    kind, _, *data = row
    x, y, z, t, X, Y, Z, T = q
    if kind == 'V':
        return all(a <= hi and b >= lo for a,b,lo,hi in
                   zip(data[:3], data[3:], q[:3], q[4:7], strict=True))
    if z > 0 or Z < 0:
        return False
    if kind == 'P':
        return x <= data[0] <= X and y <= data[1] <= Y
    bounds = [(x,X), (y,Y)]
    if kind == 'T':
        bounds.append((t,T))
    width = len(bounds)
    vertices = [data[i:i+width] for i in range(1,len(data),width)]
    if kind == 'G':
        vertices.append(vertices[0])
    inside = False
    for a,b in zip(vertices,vertices[1:]):
        if crosses(a,b,bounds):
            return True
        # If no edge meets the window, one corner decides containment.
        if kind == 'G' and (a[1] > y) != (b[1] > y):
            if a[0] + Fraction((y-a[1])*(b[0]-a[0]), b[1]-a[1]) > x:
                inside = not inside
    return inside


def fixture(seed, n):
    rng = random.Random(seed)
    rows = [('P',1,0,0), ('L',2,2,-10,10,10,-10),
            ('G',3,6,0,0,8,0,8,3,3,3,3,8,0,8),
            ('V',4,-2,-2,1,2,2,4), ('T',5,2,-10,0,0,10,0,20)]
    queries = [(x,y,z,t,x,y,z,t) for x,y,z,t in
               [(0,0,0,10),(0,0,0,9),(2,2,4,0),(6,6,0,0),(3,3,0,0),(1,1,0,2)]]
    queries += [(-1000000,)*4+(1000000,)*4, (-10,0,0,-1,10,0,0,-1)]
    while len(rows)<n:
        i=len(rows)+1
        x,y=[rng.randint(-900,900) for _ in range(2)]
        s=rng.choice([2,10,100,300])
        rows.append([('P',i,x,y), ('L',i,3,x,y,x+s,y-s,x+s,y+s),
                     ('G',i,3,x,y,x,y+s,x+s,y),
                     ('V',i,x,y,-s,x+s,y+s,s),
                     ('T',i,3,x,y,-100,x+s,y+s,0,x-s,y+s,100)][i%5])
    rng.shuffle(rows)
    for _ in range(96):
        x,y=[rng.randint(-1000,1000) for _ in range(2)]
        t=rng.randint(-120,120)
        s=rng.choice([0,10,100,500])
        queries.append((x,y,rng.choice([0,1,-100]),t,x+s,y+s,100,t+s))
    return rows,queries


def run(name,seed,n):
    root=Path(__file__).resolve().parents[2]/'gen3'/name
    rows,queries=fixture(seed,n)
    expected=[sorted(row[1] for row in rows if hits(row,q)) for q in queries]
    def invoke(*args,data=''):
        return subprocess.run(args,cwd=root,input=data,text=True,stdout=subprocess.PIPE,
                              check=True,timeout=120).stdout.splitlines()
    if (root/'prepare').is_file():
        invoke('./prepare')
    with tempfile.TemporaryDirectory() as tmp:
        src,index=Path(tmp)/'input',Path(tmp)/'index'
        src.write_text(''.join(' '.join(map(str,r))+'\n' for r in rows))
        start=time.perf_counter()
        invoke('./run','build',src,index)
        elapsed=time.perf_counter()-start
        src.unlink()
        payload=''.join('Q '+' '.join(map(str,q))+'\n' for q in queries)
        answers=invoke('./run','query',index,data=payload)
        for q,truth,line in zip(queries,expected,answers,strict=True):
            if list(map(int,line.split()))!=truth:
                raise ValueError((q,truth[:12],line[:100]))
        print('PASS',name,n,'objects',len(answers),'queries',index.stat().st_size,
              'bytes',round(elapsed,4),'s build')


if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('name')
    p.add_argument('--seed',type=int,default=42)
    p.add_argument('--n',type=int,default=1000)
    args=p.parse_args()
    if args.n<5:
        p.error('--n must be at least 5 for the mixed fixture')
    run(args.name,args.seed,args.n)
