"""Diagnostic timings, taken one process at a time: python3 bench.py [N] [clustered|uniform|grid]
Then 200 answers per workload are compared with a scan of the same index, in parallel."""
from concurrent.futures import ThreadPoolExecutor
import math
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
n = int(sys.argv[1]) if len(sys.argv) > 1 else 100000
shape = sys.argv[2] if len(sys.argv) > 2 else 'clustered'
g = random.Random(2027)
hubs = [(math.degrees(math.asin(g.uniform(-.8, .8))), g.uniform(-179, 179), 10**g.uniform(-2, -.5)) for _ in range(200)]


def point():
    if shape == 'grid':
        return g.randrange(-6000, 6000)/100, g.randrange(-18000, 18000)/100
    if shape == 'clustered' and g.random() < .75:
        a, b, s = g.choice(hubs)
        return max(-90, min(90, g.gauss(a, s))), (g.gauss(b, s)+180) % 360-180
    return math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)


def call(*args, data=None, **env):
    t = time.perf_counter()
    r = subprocess.run(['./run', *map(str, args)], cwd=HERE, input=data, text=True, check=True,
                       stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env={**os.environ, **env})
    return r.stdout.splitlines(), time.perf_counter()-t


with tempfile.TemporaryDirectory() as tmp:
    src, index = Path(tmp)/'p', Path(tmp)/'i'
    with src.open('w') as f:
        for i in range(1, n+1):
            f.write('%d\t%r\t%r\t%s\n' % (i, *point(), g.choices(['coffee', 'ramen', 'rare'], [80, 19, 1])[0]))
    r = subprocess.run(['/usr/bin/time', '-l', './run', 'build', src, index], cwd=HERE, capture_output=True, text=True, check=True)
    peak = next(int(x.split()[0]) for x in r.stderr.splitlines() if 'maximum resident' in x)
    print(shape, n, 'build s', r.stderr.split()[0], 'peak MB', peak//2**20, 'input MB', src.stat().st_size//2**20)
    print(call('stats', index)[0][0], call('audit', index)[0][0], sep='\n')
    print('bytes/record', round(index.stat().st_size/n, 2))
    print(f'{"workload":24}{"p50 us":>9}{"p95":>9}{"p99":>9}{"metric":>8}{"walk":>6}{"cold p50":>10}{"scan p50":>10}')
    checks = []
    for k, r, t in [(1, -1, '-'), (10, -1, '-'), (10, -1, 'coffee'), (10, -1, 'rare'), (100, 50000, '-'), (0, 1000, '-'), (0, 100000, 'ramen')]:
        ask = [(*point(), k, r, t) for _ in range(2000)]
        data = lambda q: ''.join('\t'.join(map(str, x))+'\n' for x in q)
        stat = lambda count=2000, **env: [tuple(map(float, x.split())) for x in call('bench', index, data=data(ask[:count]), **env)[0]]
        warm = stat()
        at = lambda rows, col, p: sorted(x[col] for x in rows)[min(len(rows)-1, int(len(rows)*p))]
        cold, scan = stat(200, GEOTRIE_COLD='1'), stat(25, GEOTRIE_SCAN='1')
        checks += [data(ask[i:i+50]) for i in range(0, 200, 50)]
        print(f'{f"k={k} r={r} {t}":24}{at(warm,0,.5):9.1f}{at(warm,0,.95):9.1f}{at(warm,0,.99):9.1f}{at(warm,1,.5):8.0f}{at(warm,2,.5):6.0f}'
              f'{at(cold,0,.5):10.1f}{at(scan,0,.5):10.1f}')
    data = '37.7\t-122.4\t10\t-1\t-\n'
    call('query', index, data=data)
    laps = sorted(call('query', index, data=data)[1]*1000 for _ in range(30))
    print('one-shot process ms p50', round(laps[15], 2))
    with ThreadPoolExecutor(4) as pool:
        same = list(pool.map(lambda d: call('query', index, data=d)[0] == call('query', index, data=d, GEOTRIE_SCAN='1')[0], checks))
    assert all(same)
    print('scan agrees on', 200*len(checks)//4, 'answers')
