"""Validate and summarize a completed rotating series on stdout."""
import csv
import sys
from pathlib import Path
from itertools import product
from contextlib import redirect_stdout
from io import StringIO

from score import score

def report(folder, sizes):
    seed = folder.name.split('-')[-1]
    engines = ('astra','neon','opus')
    shapes = ('sphere','urban','roads')
    classes = ('nearest','radius','common','local','rare','offroad')
    data = {}
    for n, shape, engine in product(sizes, shapes, engines):
        path = folder / f'{engine}-{shape}-{n}-{seed}.csv'
        with redirect_stdout(StringIO()):
            score(path)
        with path.open() as source:
            rows = list(csv.DictReader(source))
        for r in rows:
            if (int(r['n']), r['shape'], r['seed']) != (n,shape,seed):
                raise ValueError(path)
        for r in rows:
            if r['engine'] != 'entry':
                continue
            kind = r['query']
            ref = [a for a in rows if a['engine']!='entry' and a['query']==kind]
            result = []
            for metric in ('p50_ns','p99_ns'):
                t = int(r[metric])
                best = min(int(a[metric]) for a in ref)
                result.append(best/t if t and best else None)
            data[n,shape,engine,kind] = (r,*result)

    print('# Generation 4 · Rotating series\n')
    print(f'Seed {seed}. Single-run speedups use the fastest nanoflann leaf size per percentile. '
          'Each result covers 10,000 timed searches after 2,000 untimed calls. '
          'Missing terms are omitted because medians can fall below timer resolution. '
          'A dash means unavailable. Build time and extra bytes cover the whole index.\n')
    for n in sizes:
        print(f'## {n:,} points\n')
        print('Nearest-ten speedups and index cost. Both percentiles must reach 10×.\n')
        print('| Shape | Engine | Build s | Extra B/pt | p50 ns | p99 ns | p50 gain | p99 gain | Goal |')
        print('|---|---|---:|---:|---:|---:|---:|---:|---|')
        for s,e in product(shapes,engines):
            r,a,b = data[n,s,e,'nearest']
            print(f"| {s} | {e} | {float(r['build_ms'])/1000:.2f} | {int(r['extra_bytes'])/n:.1f} | "
                  f"{r['p50_ns']} | {r['p99_ns']} | {a:.2f}× | {b:.2f}× | {'yes' if min(a,b)>=10 else 'no'} |")
        print('\nAdditional p99 speedups. Term searches include a radius limit.\n')
        print('| Shape | Engine | Radius | Common | Local | Rare | Off-road |')
        print('|---|---|---:|---:|---:|---:|---:|')
        for s,e in product(shapes,engines):
            gains = [data.get((n,s,e,k),(None,))[-1] for k in classes[1:]]
            print(f'| {s} | {e} | '+' | '.join(f'{g:.2f}×' if g else '–' for g in gains)+' |')
        if n != sizes[-1]: print()

if __name__ == '__main__':
    report(Path(sys.argv[1]), list(map(int,sys.argv[2:])) or [1000000,3000000,10000000])
