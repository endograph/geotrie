#!/usr/bin/env python3
"""Tables from results/*.csv. Times are geometric means over the seeds, counts are plain means. Usage: report.py [DATA]"""
import csv, glob, math, os, sys
from collections import defaultdict
here = os.path.dirname(os.path.abspath(__file__)); only = sys.argv[1] if len(sys.argv) > 1 else None
find, index, change, search, loads = defaultdict(list), defaultdict(list), defaultdict(list), defaultdict(list), []
for f in sorted(glob.glob(here + '/results/*.csv')):
    for r in csv.reader(open(f)):
        if r[0] == 'change' and r[5] == ' ms)': r[4:6] = ['compact (whole index)'] # its label has a comma
        if r[0] == 'find': find[r[1], r[4], float(r[5]), r[3]].append(r); loads.append(float(r[13]))
        elif r[0] == 'index': index[r[1], r[3]].append(r)
        elif r[0] == 'change': change[r[1], r[3], r[4]].append(r); loads.append(float(r[9]))
        elif r[0] == 'search': search[r[1], r[3], r[4]].append(r)
def geo(rows, c):
    v = [max(float(r[c]), 1) for r in rows if r[c]]
    return math.exp(sum(map(math.log, v)) / len(v)) if v else None
def mean(rows, c):
    v = [float(r[c]) for r in rows if r[c]]; return sum(v) / len(v) if v else None
def ns(x): return '' if x is None else f'{x:.0f} ns' if x < 1000 else f'{x/1e3:.1f} us' if x < 1e5 else f'{x/1e3:.0f} us' if x < 1e6 else f'{x/1e6:.1f} ms'
def num(x): return '' if x is None else f'{x:.2f}' if x < 10 else f'{x:,.0f}'
for d in dict.fromkeys(k[0] for k in index):
    if only and d != only: continue
    print(f'\n## {d}, {int(next(v for k, v in index.items() if k[0] == d)[0][4]):,} places, {len(next(v for k, v in index.items() if k[0] == d))} seed(s)\n')
    print('| | Bytes per place | Build |\n|---|---:|---:|')
    for k, v in index.items():
        if k[0] == d: print(f'| {k[1]} | {mean(v, 5):.1f} | {geo(v, 6):,.0f} ms |')
    print('\n| Area | Engine | p50 | p99 | Warm mean | Places wanted | Rows read per wanted | Returned per wanted |\n|---|---|---:|---:|---:|---:|---:|---:|')
    for k, v in find.items():
        if k[0] == d: print(f'| {k[1]} {k[2]:,.0f} m | {k[3]} | {ns(geo(v, 7))} | {ns(geo(v, 8))} | {ns(geo(v, 9))} | {num(mean(v, 10))} | {num(mean(v, 11))} | {num(mean(v, 12))} |')
for d in dict.fromkeys(k[0] for k in change):
    if only and d != only: continue
    print(f'\n## {d}, changes\n\n| Engine | Change | p50 | p99 | Worst | Mean |\n|---|---|---:|---:|---:|---:|')
    for k, v in change.items():
        if k[0] == d:
            worst = max([float(r[7]) for r in v if r[7]], default=None); cost = f'{mean(v, 8):.0f} ms' if 'whole index' in k[2] else ns(geo(v, 8))
            print(f'| {k[1]} | {k[2]} | {ns(geo(v, 5))} | {ns(geo(v, 6))} | {ns(worst)} | {cost} |')
    print('\n| Engine | When | 200 m search | 2 km search | Bytes per place |\n|---|---|---:|---:|---:|')
    for k, v in search.items():
        if k[0] == d: b = [r for r in v if r[7] != 'nan']; print(f'| {k[1]} | {k[2]} | {ns(geo(v, 5))} | {ns(geo(v, 6))} | {"" if not b else f"{mean(b, 7):.1f}"} |')
if loads: print(f'\nHost load average during the trials: {min(loads):.1f} to {max(loads):.1f}, on ten cores.')
