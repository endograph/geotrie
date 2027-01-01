"""Run from this directory. Use --bench for the larger controlled comparison."""
from pathlib import Path
from random import Random
from statistics import median
from subprocess import check_output, run
from tempfile import TemporaryDirectory
from time import perf_counter
import sys

ROOT = Path(__file__).resolve().parent
RUN = ROOT/'run'


def compare(rows, queries, expected=None, repeats=1):
    with TemporaryDirectory(dir=ROOT) as tmp:
        source, index = Path(tmp)/'input', Path(tmp)/'index'
        source.write_text(''.join(' '.join(map(str, row))+'\n' for row in rows))
        start = perf_counter()
        run([RUN, 'build', source, index], check=True)
        print(f'{index.stat().st_size} bytes, {perf_counter()-start:.4f}s build')
        source.unlink()
        data = ''.join('Q '+' '.join(map(str,q))+'\n' for q in queries).encode()
        times = {'query': [], 'scan': []}
        for trial in range(repeats):
            for mode in list(times)[::(-1)**trial]:
                start = perf_counter()
                output = check_output([RUN,mode,index],input=data)
                times[mode].append(perf_counter()-start)
                answers = output.decode().splitlines()
                assert len(answers)==len(queries)
                if expected is None:
                    expected = answers
                for q,a,b in zip(queries,answers,expected):
                    assert a==b, (mode,q,a,b)
        for mode, values in times.items():
            print(mode, f'{median(values):.4f}s median for {len(queries)} queries')


def contacts():
    rows = [('P',4294967295,0,0), ('V',7,0,0,1,2,2,3),
            ('G',2,6,0,0,0,8,3,8,3,3,8,3,8,0),
            ('L',10,3,-10,-10,-10,-10,10,10),
            ('T',1,3,-10,0,-3,10,0,3,10,5,5)]
    points = [(0,0,0,0),(0,0,0,-1),(2,2,3,5),(3,3,0,3),(5,5,0,3),
              (1,6,0,7),(10,5,0,6),(10,5,0,5),(10,0,0,3)]
    queries = [p+p for p in points] + [(3,0,0,1,4,0,0,1),(3,0,0,1,3,0,0,1)]
    compare(rows,queries,['1 2 10 4294967295','2 10 4294967295','7','2 10','10',
                          '2','','1','1','1 2','2'])
    # Force a flagged first reference, shared edges, and repeated cover hits.
    polys = [('G',i,4,-512,-512,512,-512,512,512,-512,512) for i in range(20,0,-1)]
    pts = [(0,0,0,0),(512,512,0,0),(513,0,0,0),(0,0,1,0)]
    all_ids = ' '.join(map(str,range(1,21)))
    compare(polys,[p+p for p in pts]+[(-600,)*4+(600,)*4],[all_ids,all_ids,'','',all_ids])
    compare([('T',1,2,-1000000,1000000,-1000000,999999,-1000000,1000000)],
            [(-1,0,0,0,0,0,0,0),(0,0,0,0,0,0,0,0)],['1',''])


def mixed(n, count, extent):
    rng = Random(729)
    def xy():
        return (rng.randint(-extent,extent),rng.randint(-extent,extent))
    rows=[]
    for i in range(1,n+1):
        x,y=xy()
        d=rng.choice([1,10,100,1000,10000,100000])
        rows.append([('P',i,x,y),('L',i,3,x-d,y,x,y+d,x+d,y-d),
                     ('G',i,6,x,y,x+d,y,x+d,y+1,x+1,y+1,x+1,y+d,x,y+d)
                     if d>1 and i%2 else ('G',i,4,x,y,x+d,y,x+d,y+d,x,y+d) if d>1 else ('G',i,3,x,y,x+1,y,x,y+1),
                     ('V',i,x,y,-d,x+d,y+d,d),
                     ('T',i,3,x,y,-d,x-d,y+d,0,x+d,y,d)][i%5])
    queries=[]
    for _ in range(count):
        x,y=xy()
        t=rng.randint(-100,100)
        w=rng.choice([0,10,100,1000,10000])
        queries.append((x,y,rng.choice([0,0,1,-1]),t,x+w,y+w,1,t+w))
    return rows,queries


if __name__=='__main__':
    if '--bench' in sys.argv:
        compare(*mixed(100000,2000,900000),repeats=5)
    else:
        contacts()
        compare(*mixed(2000,1000,1000))
    print('PASS')
