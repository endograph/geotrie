"""Build, open and round-trip costs of the real process, and address lengths.

    python3 tests/service.py [rows]
"""
import os
from pathlib import Path
from random import Random
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).parent))
from data import lines, make, queries, sphere

HERE = Path(__file__).resolve().parent.parent
UNIT = 1 if sys.platform == 'darwin' else 1024
# Towns deliberately absent from src/prior.rs.
TOWNS = [(43.6, -116.2), (69.6, 18.9), (-31.9, 115.9), (47.9, 106.9), (-13.5, -72), (12.6, -8), (45.2, 5.7),
         (64.1, -21.9), (-41.3, 174.8), (27.5, 89.6), (53.5, -113.5), (-54.8, -68.3), (14.1, -87.2), (56.3, 44)]


def finish(p):
    _, status, usage = os.wait4(p.pid, 0)
    p.returncode = status
    assert status == 0
    return usage.ru_maxrss*UNIT/1e6


def service(n):
    print(f'{n} rows of judge-like data')
    with tempfile.TemporaryDirectory() as tmp:
        points, index = Path(tmp)/'points', Path(tmp)/'index'
        rows, point = make('judge', n)
        points.write_text(lines(rows))
        start = time.perf_counter()
        peak = finish(subprocess.Popen([HERE/'run', 'build', points, index]))
        print(f'  build {time.perf_counter()-start:.2f} s, peak {peak:.0f} MB, '
              f'input {points.stat().st_size/n:.1f} B/row, index {index.stat().st_size/n:.2f} B/row')
        for name, spec in {'any k10': (10, -1, 'any'), 'token k10': (10, -1, 'flat'), 'k1': (1, -1, 'any'),
                           'k100 50km': (100, 50000, 'any'), 'all in 1km': (0, 1000, 'any')}.items():
            asks = [line+'\n' for line in lines(queries(rows, point, 2000, *spec)).splitlines()]
            start = time.perf_counter()
            p = subprocess.Popen([HERE/'run', 'query', index], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
            times = []
            for i, ask in enumerate(asks):
                t = time.perf_counter()
                p.stdin.write(ask)
                p.stdin.flush()
                p.stdout.readline()
                times.append((time.perf_counter()-t)*1e6)
                if i == 0:
                    first = (time.perf_counter()-start)*1e3
            p.stdin.close()
            peak = finish(p)
            times.sort()
            print(f'  {name:11} start to first answer {first:5.1f} ms, round trip us '
                  + ' '.join(f'p{q} {times[len(times)*q//100]:.0f}' for q in (50, 95, 99)) + f', peak {peak:.0f} MB')


def addresses():
    g = Random(5)
    judge = make('judge', 5000)[0]
    sets = {'judge-like': [r[1:3] for r in judge], 'uniform sphere': [sphere(g) for _ in range(5000)],
            'towns off the list': [(a+g.gauss(0, .03), b+g.gauss(0, .03)) for a, b in TOWNS for _ in range(300)]}
    print('mean characters at 3 m / 100 m / 10 km')
    for name, places in sets.items():
        for prior in (True, False):
            env = dict(os.environ) if prior else {**os.environ, 'COMPILER_NO_PRIOR': '1'}
            out = []
            for e in (3, 100, 10000):
                r = subprocess.run([HERE/'run', 'encode'], input=lines((*p, e) for p in places), text=True,
                                   stdout=subprocess.PIPE, check=True, env=env)
                out.append(f'{sum(map(len, r.stdout.split()))/len(places):.2f}')
            print(f'  {name:19} {"with table" if prior else "no table":10}', ' / '.join(out))


if __name__ == '__main__':
    service(int(sys.argv[1]) if len(sys.argv) > 1 else 1000000)
    addresses()
