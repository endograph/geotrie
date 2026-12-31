"""Warm CLI top-10 trial on Redis-compatible rows, with oracle verification."""
import json, sys
import subprocess as sp
import time
from pathlib import Path
from judge import distance, lines, oracle
from bench import workload

seed=int(sys.argv[1]) if len(sys.argv)>1 else 752031
source,_,_,rng=workload(100000,seed)
rows=[r for r in source if abs(r[1])<=85.05112878]
points={i:(a,b) for i,a,b,t in rows}
Path('points').write_text(lines(rows))
cases=[]
for _,a,b,_ in rows[:64]:
    for name,t in [('nearest','-'),('common','coffee'),('rare','shopab')]:
        query=(a+.000013,b,10,-1,t)
        cases.append((name,query,lines([query]).encode(),oracle(rows,query)))
rng.shuffle(cases)
sp.run(['hardware/engine','build','points','index'],check=True)
report=dict(seed=seed,n=len(rows),origins=64,passes=10,engines={})
for name,cmd in {
    'hardware-opus':['hardware/engine','query','index'],
    'nanoflann':['./nearest','kd'],
    's2':['./nearest','s2'],
    'lucene':['java','--add-modules','jdk.incubator.vector','-cp','.:/lucene.jar','Reference'],
    'redis':['python3','redis_geo.py']
}.items():
    candidate_times={}; timings={}; raw=set(); wrong=set()
    with sp.Popen(cmd,stdin=sp.PIPE,stdout=sp.PIPE) as proc:
        for rep in range(-3,10):
            for j,(g,q,line,expected) in enumerate(cases):
                t=time.perf_counter_ns()
                proc.stdin.write(line)
                proc.stdin.flush()
                response=proc.stdout.readline()
                if not response:
                    raise RuntimeError((name,q))
                ids=list(map(int,response.split()))
                candidate_us=(time.perf_counter_ns()-t)/1000
                original=ids[:10]
                if name in ('lucene','redis'):
                    ids=sorted(ids,key=lambda i:(distance(q[0],q[1],*points[i]),i))[:10]
                us=(time.perf_counter_ns()-t)/1000
                if original!=expected:
                    raw.add(j)
                if ids!=expected:
                    wrong.add(j)
                if rep>=0:
                    candidate_times.setdefault(g,[]).append(candidate_us)
                    timings.setdefault(g,[]).append(us)
        proc.stdin.close()
        if proc.wait(timeout=10):
            raise RuntimeError(name)
    report['engines'][name]=dict(raw_mismatches=len(raw),mismatches=len(wrong),
        candidate_p50_us={g:round(sorted(v)[(len(v)-1)//2],2) for g,v in candidate_times.items()},
        us={g:[round(sorted(v)[int((len(v)-1)*p)],2) for p in (.5,.95,.99)]
            for g,v in timings.items()})
    print(name, report['engines'][name],file=sys.stderr)
print(json.dumps(report,indent=2))
