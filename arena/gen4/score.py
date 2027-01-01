"""Compare each query class independently with the best control per metric."""
import csv
import sys
from collections import defaultdict

def score(path):
    groups = defaultdict(dict)
    with open(path) as src:
        for row in csv.DictReader(src):
            key = row['shape'], row['n'], row['seed'], row['query']
            if row['engine'] in groups[key] or int(row['count']) != 10000:
                raise ValueError('duplicate result or wrong sample count')
            groups[key][row['engine']] = row
    if len({key[:3] for key in groups}) != 1:
        raise ValueError('expected one trial per file')
    labels = {'nearest', 'radius', 'common', 'local', 'rare', 'absent'}
    if next(iter(groups))[0] == 'roads':
        labels.add('offroad')
    if {key[-1] for key in groups} != labels:
        raise ValueError('missing or unexpected workload')
    controls = {'nano8', 'nano16', 'nano32', 'nano64'}
    for key, rows in groups.items():
        if set(rows) != controls | {'entry'}:
            raise ValueError('missing entry or controls')
        ratios = []
        for metric in ('p50_ns', 'p99_ns'):
            ref = min(int(rows[c][metric]) for c in controls)
            value = int(rows['entry'][metric])
            ratios.append(ref/value if value and ref else None)
        values = ['unresolved' if r is None else f'{r:.2f}x' for r in ratios]
        print(*key, 'p50', values[0], 'p99', values[1],
              '10x' if all(r is not None and r >= 10 for r in ratios) else '')

if __name__ == '__main__':
    for path in sys.argv[1:]:
        score(path)
