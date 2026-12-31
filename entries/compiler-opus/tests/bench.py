"""Compare the automatic layout with every fixed layout on the same data.

    python3 tests/bench.py [rows] [--work] [--data DIR]

Times are in-process searches in microseconds. Fixed layouts are the control:
same reader, same codecs, only the compiler's choice is removed.
auto-tokens tells the compiler that every search names a token.
--work adds the counters the cost model is fitted to. --data keeps the inputs.
"""
from concurrent.futures import ProcessPoolExecutor
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).parent))
from data import lines, make, queries

HERE = Path(__file__).resolve().parent.parent
LAYOUTS = ['auto', 'auto-tokens', 'mixed-64', 'mixed-256', 'head-64', 'peelrare-64', 'isolate-64']
LOADS = {'any k10': (10, -1, 'any'), 'common k10': (10, -1, 'common'), 'flat k10': (10, -1, 'flat'),
         'any 1km': (0, 1000, 'any')}

KINDS = ('judge', 'planet', 'patchwork', 'uniform')


def generate(job):
    kind, n, tmp = job
    rows, point = make(kind, n)
    (tmp/kind).write_text(lines(rows))
    for name, spec in LOADS.items():
        (tmp/f'{kind} {name}').write_text(lines(queries(rows, point, 1000, *spec)))


if __name__ == '__main__':
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 1000000
    detail = '--work' in sys.argv
    keep = Path(sys.argv[sys.argv.index('--data')+1]) if '--data' in sys.argv else None
    with tempfile.TemporaryDirectory() as tmp:
        tmp = keep or Path(tmp)
        tmp.mkdir(exist_ok=True)
        # Generating data dominates, so do it in parallel. Timing stays sequential.
        with ProcessPoolExecutor(4) as pool:
            list(pool.map(generate, [(k, n, tmp) for k in KINDS if not (tmp/f'{k} {list(LOADS)[-1]}').exists()]))
        for kind in KINDS:
            print(f'\n{kind}, {n} rows. p50/p99 us per search')
            print(f'{"layout":12} {"build s":>7} {"B/row":>6} ', *(f'{x:>14}' for x in LOADS))
            for layout in LAYOUTS:
                env = {**os.environ, 'COMPILER_LAYOUT': layout.split('-')[0] if 'auto' in layout else layout,
                       'COMPILER_ANY': '0' if layout == 'auto-tokens' else '.5', 'COMPILER_REPORT': '1'}
                start = time.perf_counter()
                r = subprocess.run([HERE/'run', 'build', tmp/kind, tmp/'index'], env=env, check=True,
                                   text=True, stderr=subprocess.PIPE)
                took = time.perf_counter()-start
                cells, work = [], []
                for name in LOADS:
                    text = subprocess.run([HERE/'run', 'bench', tmp/'index', tmp/f'{kind} {name}'], check=True,
                                          text=True, stdout=subprocess.PIPE).stdout.strip()
                    out = text.split()
                    cells.append(f'{out[2]:>7}/{out[6]:<6}')
                    work.append(f'    {name:10} {text}')
                print(f'{layout:12} {took:7.2f} {(tmp/"index").stat().st_size/n:6.2f} ', *cells, flush=True)
                if 'auto' in layout:
                    print('   ', r.stderr.split('layout ')[-1].strip())
                if detail:
                    print('\n'.join(work))
