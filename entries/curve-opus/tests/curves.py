"""In-process kernel by curve. usage: curves.py DIR N [CURVE...]"""
import subprocess, sys, time, os
D, n, *kinds = sys.argv[1:]
run = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'run')
print('shape   curve    build_s   B/pt | mean blocks, p50/p95/p99 us: plain k<=10 | filtered k<=10 | radius')
for s in ['city', 'sphere', 'towns', 'roads']:
    for c in kinds or ['shape', 'hilbert', 'morton']:
        p = f'{D}/{s}.{n}'
        t = time.time(); subprocess.run([run, 'build', p+'.p', f'{p}.{c}', *([] if c == 'shape' else ['--curve', c])], check=True); t = time.time()-t
        out = subprocess.run([run, 'stats', f'{p}.{c}', p+'.q'], capture_output=True, text=True, check=True).stdout
        rows = [list(map(int, l.split())) for l in out.splitlines()]
        q = [l.rstrip('\n').split('\t') for l in open(p+'.q')]
        groups = [[], [], []]
        for r, x in zip(rows, q):
            groups[2 if x[3] in ('50000', '1000') else int(x[4] != '-')].append(r)
        def cell(g):
            ns = sorted(r[0]/1000 for r in g)
            return f'{sum(r[1] for r in g)/len(g):7.2f} {ns[len(ns)//2]:6.2f} {ns[len(ns)*95//100]:7.2f} {ns[len(ns)*99//100]:7.2f}'
        print(f'{s:7} {c:8} {t:6.2f} {os.path.getsize(f"{p}.{c}")/int(n):6.2f} |', ' | '.join(map(cell, groups)), flush=True)
