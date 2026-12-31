"""Render side-by-side trial summaries. Usage: python3 arena/report.py FILE..."""
import json
import sys
from pathlib import Path

for path in map(Path, sys.argv[1:]):
    rows = [json.loads(line) for line in path.read_text().splitlines()]
    if len(set(r['entry'] for r in rows)) != 18 or len(rows) != 18:
        raise ValueError('Expected one result per entry')
    (n, seed, rounds), = {(r['n'],r['seed'],r['rounds']) for r in rows}
    print(f'## [{n:,} points](results/{path.name}) · seed {seed} · {rounds} timed passes\n')
    print('Entry | B/point | Build ms | Nearest | Common | Rare | Radius | Bounded | 3 m chars')
    print('---|---:|---:|---:|---:|---:|---:|---:|---:')
    for r in sorted(rows,key=lambda r:r['entry']):
        name = r['entry']
        if 'error' in r:
            print(name, '| FAILED')
            continue
        pairs = [f"{r['us'][key][0]:.2f} / {r['us'][key][2]:.2f}"
                 for key in ('nearest','common','rare','radius','bounded')]
        print(f'[{name}](../entries/{name}/README.md)',f"{r['bytes']/n:.2f}",
              r['build_ms'],*pairs,f"{r['chars']['3']:.2f}",sep=' | ')
    print()
