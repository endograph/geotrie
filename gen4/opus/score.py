"""Ratios of the best nanoflann leaf size, per metric, to the entry. score.py CSV..."""
import csv, sys
for path in sys.argv[1:]:
    rows = [r for r in csv.DictReader(l for l in open(path) if ',' in l)]
    mine = {r['query']: r for r in rows if r['engine'] == 'entry'}
    first = next(iter(mine.values()))
    print(f"{first['shape']} n={first['n']} seed={first['seed']} build {float(first['build_ms'])/1000:.1f} s, {float(first['extra_bytes'])/int(first['n']):.1f} B/point")
    for k, r in mine.items():
        best = {m: min(int(x[m]) for x in rows if x['query'] == k and x['engine'] != 'entry') for m in ('p50_ns', 'p99_ns')}
        print(f"  {k:8}" + ''.join(f"  {m[:3]} {int(r[m]):5} vs {best[m]:5} = {best[m]/max(1,int(r[m])):5.1f}x" for m in best))
