"""Differential and address tests. Run with python3 test.py."""
import math
import random
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent.parent / "arena"))
from judge import distance, lines, oracle

rng = random.Random(81)

def run(*args, rows=()):
    return subprocess.run(["./run", *args], cwd=here, input=lines(rows),
                          text=True, capture_output=True, check=True).stdout.splitlines()

def check(rows, queries):
    with tempfile.TemporaryDirectory(dir=here) as folder:
        src, dst = Path(folder)/"points", Path(folder)/"db"
        src.write_text(lines(rows))
        run("build", src, dst)
        src.unlink()
        for q, result in zip(queries, run("query", dst, rows=queries), strict=True):
            got = list(map(int, result.split()))
            want = oracle(rows, q)
            assert got == want, (q, want[:20], got[:20])

def point():
    return rng.uniform(-90,90), rng.uniform(-180,180)

def searches():
    special = [(90,75),(-90,0),(0,180),(0,-180),(0,0),(0,1),(0,-1),
               (45,45),(-45,-135),(0,179.9999999),(89.999999,-179)]
    qs = [(*p,k,r,"-") for p in special for k in (0,1,7)
          for r in (-1,0,1,math.pi*6371000)]
    check([], qs[:2])
    check([(i,0,180,"a") for i in (2**64-1,2**64,10**80,1,2**64-10)], qs)
    rows = []
    for i,n in enumerate([1,15,16,17,128,129,1024,1025]):
        term = chr(97+i)
        for j in range(n):
            p = rng.choice(special) if j%5==0 else point()
            rows.append((len(rows)+1,*p,term))
        qs.extend([(*point(),k,-1,term) for k in (0,1,16,99)])
    rng.shuffle(rows)
    for _ in range(240):
        p = point()
        radius = distance(*p,*rng.choice(rows)[1:3])
        qs.append((*p,rng.choice([0,1,3,40]),rng.choice([radius,math.nextafter(radius,0),-1]),
                   rng.choice(["-","-","none","g","a","h"])))
    check(rows, qs)
    print("PASS", len(qs)*2+2, "queries")

def addresses():
    seam = math.degrees(math.atan(1/math.sqrt(2)))
    pts = [(a,b) for a in [-90,-seam,-45,0,45,seam,90]
           for b in range(-180,181,45)]
    pts += [point() for _ in range(10000)]
    req = [(*p,e) for p in pts for e in (3,100,10000)]
    codes = run("encode",rows=req)
    assert all(c and all(33 <= ord(x) <= 126 for x in c) for c in codes)
    decoded = run("decode",rows=[(c,) for c in codes])
    worst = {3:0,100:0,10000:0}
    for (a,b,e),line in zip(req,decoded,strict=True):
        x,y = map(float,line.split("\t"))
        assert -90<=x<=90 and -180<=y<=180
        d = distance(a,b,x,y)
        assert d<=e, (a,b,e,x,y)
        worst[e]=max(worst[e],d)
    for a in (-90,0,90):
        pair = run("encode",rows=[(a,b,3) for b in (-180,180)])
        assert pair[0]==pair[1]
    print("PASS",len(req),"codes, maximum observed errors",worst)

searches()
addresses()
