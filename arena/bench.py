"""Sequential persistent CLI trial. Run from repo root with entries/* as args."""
import argparse
import json
import random
import select
import subprocess
import tempfile
from collections import defaultdict
from pathlib import Path
from time import perf_counter_ns as clock
from judge import fixture, lines, oracle, distance


def trial(entry, src, index, cases, addresses, rounds, prepare=True):
    def run(*args, data=''):
        return subprocess.run(args, cwd=entry, input=data, text=True, check=True,
                              stdout=subprocess.PIPE, timeout=180).stdout.splitlines()

    if prepare and (entry/'prepare').exists():
        run('./prepare')
    codes = run('./run', 'encode', data=lines(addresses))
    decoded = run('./run', 'decode', data=lines((s,) for s in codes))
    lengths = defaultdict(list)
    for (a,b,e), code, line in zip(addresses,codes,decoded,strict=True):
        x,y = map(float,line.split('\t'))
        if not (code and all(33<=ord(c)<=126 for c in code) and
                -90<=x<=90 and -180<=y<=180 and distance(a,b,x,y)<=e):
            raise ValueError(('codec',a,b,e,code,x,y))
        lengths[e].append(len(code))
    start = clock()
    run('./run','build',str(src),str(index))
    result = dict(bytes=index.stat().st_size, build_ms=round((clock()-start)/1e6,2),
                  chars={e:sum(v)/len(v) for e,v in lengths.items()})
    samples = defaultdict(list)
    start = clock()
    with subprocess.Popen(['./run','query',str(index)],cwd=entry,
                          stdin=subprocess.PIPE,stdout=subprocess.PIPE) as child:
        try:
            for rep in range(rounds+1):
                for group, query, truth in cases:
                    t = clock()
                    child.stdin.write(query)
                    child.stdin.flush()
                    if not select.select([child.stdout],[],[],10)[0]:
                        raise TimeoutError(query)
                    reply = child.stdout.readline()
                    elapsed = (clock()-t)/1000
                    if 'first_ms' not in result:
                        result['first_ms'] = round((clock()-start)/1e6,2)
                    if not reply or list(map(int,reply.split())) != truth:
                        raise ValueError((query,truth[:10],reply[:100]))
                    if rep:
                        samples[group].append(elapsed)
            child.stdin.close()
            if child.wait(timeout=5) or child.stdout.read():
                raise ValueError('unexpected output or exit')
        finally:
            if child.poll() is None:
                child.kill()
    # Measure batches over a live pipe to amortize scheduler/flush overhead.
    # Keep reads concurrent with writes via communicate to avoid pipe deadlock.
    for group in samples:
        selected = [(q, truth) for g,q,truth in cases if g == group]
        payload = b''.join(q for q, _ in selected) * rounds
        before = clock()
        replies = subprocess.run(['./run','query',str(index)], cwd=entry,
                                 input=payload, stdout=subprocess.PIPE,
                                 check=True, timeout=120).stdout
        ms = (clock()-before)/1e6
        for (_, truth), reply in zip(selected*rounds, replies.splitlines(), strict=True):
            if list(map(int, reply.split())) != truth:
                raise ValueError(('batch', group))
        result.setdefault('batch_ms_including_open', {})[group] = round(ms,3)
    result['us'] = {g:[round(sorted(v)[int((len(v)-1)*p)],2) for p in (.5,.95,.99)]
                    for g,v in samples.items()}
    return result


def workload(n, seed):
    rng=random.Random(seed)
    rows,_,_=fixture(n,seed)
    # Shift the dominant cluster across the date line and broaden the vocabulary.
    shifted=[]
    for i,a,b,t in rows:
        if abs(a-37.77)<.25 and abs(b+122.42)<.25:
            a,b=a+24,(b+122.42+359.99)%360-180
        if rng.random()<.4:
            t='shop'+chr(97+rng.randrange(26))+chr(97+rng.randrange(26))
        shifted.append((i,a,b,t))
    addresses=[(a,b,e) for _,a,b,_ in shifted[:200] for e in (3,100,10000)]
    cases=[]
    for j in range(32):
        _,a,b,t=shifted[j]
        for group,k,r,term in [('nearest',10,-1,'-'),('common',10,-1,'coffee'),
                               ('rare',10,-1,'shopab'),('radius',0,500,'-'),
                               ('bounded',10,5000,t)]:
            q=(a+.000013,b,k,r,term)
            cases.append((group,lines([q]).encode(),oracle(shifted,q)))
    rng.shuffle(cases)
    return shifted, addresses, cases, rng


def main():
    p=argparse.ArgumentParser()
    p.add_argument('entries',nargs='+',type=Path)
    p.add_argument('--n',type=int,default=100000)
    p.add_argument('--seed',type=int,required=True)
    p.add_argument('--rounds',type=int,default=10)
    p.add_argument('--prepared',action='store_true',help='reuse already compiled executables')
    args=p.parse_args()
    shifted, addresses, cases, rng = workload(args.n, args.seed)
    rng.shuffle(args.entries)
    with tempfile.TemporaryDirectory() as tmp:
        src=Path(tmp)/'points'
        src.write_text(lines(shifted))
        for entry in args.entries:
            record=dict(entry=entry.name,n=args.n,seed=args.seed,rounds=args.rounds)
            try:
                record.update(trial(entry,src,Path(tmp)/entry.name,cases,addresses,args.rounds,not args.prepared))
            except Exception as exc:
                record['error']=str(exc)[:300]
            print(json.dumps(record),flush=True)


if __name__=='__main__':
    main()
