"""Summarize trial.sh outputs: each query class against the best nanoflann leaf size,
per metric, over seeds. Usage: score.py LABEL=FILE,FILE,... [LABEL=...]"""
import csv, sys
from collections import defaultdict

def load(files):
    out = defaultdict(list)
    for f in files:
        rows = defaultdict(dict)
        for r in csv.DictReader(open(f)):
            rows[r['shape'], r['query']][r['engine']] = r
        for k, v in rows.items():
            e = v.pop('entry')
            cell = [e['seed'], float(e['extra_bytes']) / int(e['n']), float(e['build_ms']) / 1e3]
            for m in ('p50_ns', 'p99_ns'):
                ns = int(e[m])
                cell += [ns, min(int(c[m]) for c in v.values()) / ns if ns else None]
            out[k].append(cell)
    return out

for arg in sys.argv[1:]:
    label, files = arg.split('=')
    data = load(files.split(','))
    print(f'== {label}: ns and speedup, one entry per seed {[c[0] for c in next(iter(data.values()))]}')
    for (shape, query), cells in data.items():
        if query == 'absent':
            continue
        f = lambda i: ' '.join(f'{c[i]:>5} {c[i + 1]:5.2f}x' for c in cells)
        both = sum(c[4] >= 10 and c[6] >= 10 for c in cells)
        print(f'{shape:7}{query:8} p50 {f(3)} | p99 {f(5)}' + (f' | 10x both: {both}/{len(cells)}' if query == 'nearest' else ''))
    for shape in dict.fromkeys(k[0] for k in data):
        c = data[shape, 'nearest']
        print(f'{shape:7}bytes/place {[round(x[1], 1) for x in c]} build s {[round(x[2], 1) for x in c]}')
