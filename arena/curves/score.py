"""Summarize paired logical locality and latency comparisons, lower is better."""
import csv
from collections import Counter
from itertools import product
import sys

METRICS = ('p95_pages', 'p95_runs', 'p95_search_ns')
GROUPS = set(product(('uniform','cities','roads','coast'), ('matched','shifted')))

def summarize(paths):
    totals = {k: Counter() for k in METRICS}
    for path in paths:
        with open(path) as source:
            rows = list(csv.DictReader(source))
        pairs = {(r['shape'], r['queries'], r['curve']): r for r in rows}
        expected = {(*g, c) for g in GROUPS for c in ('morton','hilbert','entry')}
        if set(pairs) != expected or len(rows) != len(expected) or len({r['n'] for r in rows}) != 1:
            raise ValueError(f'incomplete or duplicate results in {path}')
        for g in sorted(GROUPS):
            entry = pairs[g + ('entry',)]
            ref = pairs[g + ('hilbert',)]
            for metric in METRICS:
                a, b = int(entry[metric]), int(ref[metric])
                totals[metric]['win' if a < b else 'loss' if a > b else 'tie'] += 1
    return totals

if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit('Supply CSV files for a single entry')
    for metric, scores in summarize(sys.argv[1:]).items():
        print(metric, *(f'{scores[k]} {k}' for k in ('win','tie','loss')))
