"""Latency, work and size. Diagnostics, not a comparison with anything external.

python3 tests/bench.py [rows] [--ablate]
"""
import math
from pathlib import Path
import random
import statistics
import subprocess
import sys
import tempfile
import time

ENTRY = Path(__file__).resolve().parent.parent
BIN = ENTRY/'target/trie-opus'


def world(n, g):
    """80% in 300 cities of Zipfian size, 20% uniform. Six decimals."""
    centres = [(math.degrees(math.asin(g.uniform(-.85, .9))), g.uniform(-180, 180), 10**g.uniform(-2.2, -.7)) for _ in range(300)]
    weights = [1/(i+1) for i in range(300)]
    def point():
        if g.random() < .8:
            lat, lon, s = g.choices(centres, weights)[0]
            x = lon+g.gauss(0, s)/math.cos(math.radians(lat))
            return round(lat+g.gauss(0, s), 6), round((x+180) % 360-180, 6)
        return round(math.degrees(math.asin(g.uniform(-1, 1))), 6), round(g.uniform(-180, 180), 6)
    return point


def pct(xs, p):
    return sorted(xs)[min(len(xs)-1, int(len(xs)*p))]


def main():
    n = next((int(a) for a in sys.argv[1:] if a.isdigit()), 1000000)
    g = random.Random(5)
    point = world(n, g)
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp)/'points'
        with open(src, 'w') as f:
            for i in range(1, n+1):
                lat, lon = point()
                r = g.random()
                word = 'common' if r < .3 else 'medium' if r < .31 else 'rare' if r < .3101 else \
                    'eastern' if lon > 30 and r < .6 else 'tail'+chr(97+int(r*1e4) % 26)+chr(97+int(r*1e6) % 26)
                f.write(f'{i}\t{lat}\t{lon}\t{word}\n')
        variants = {'address': []}
        if '--ablate' in sys.argv:
            variants |= {'address, boxes from addresses': ['--address-boxes'], 'hilbert, measured boxes': ['--hilbert']}
        loads = {}
        for name, k, r, word in [('k1', 1, -1, '-'), ('k10', 10, -1, '-'), ('k100 50km', 100, 50000, '-'), ('all in 1km', 0, 1000, '-'),
                                 ('k10 common', 10, -1, 'common'), ('k10 medium', 10, -1, 'medium'), ('k10 rare', 10, -1, 'rare'),
                                 ('k10 eastern, from west', 10, -1, 'eastern'), ('k10 missing', 10, -1, 'missing')]:
            qs = []
            while len(qs) < 1000:
                lat, lon = point()
                if 'west' not in name or -150 < lon < -30:
                    qs.append(f'{lat}\t{lon}\t{k}\t{r}\t{word}\n')
            loads[name] = qs
        for variant, flags in variants.items():
            ix = Path(tmp)/'ix'
            t = time.perf_counter()
            subprocess.run([BIN, 'build', src, ix, *flags], check=True)
            took = time.perf_counter()-t
            print(f'\n## {variant}: build {took:.2f} s, {ix.stat().st_size/n:.2f} bytes/row')
            print(', '.join(l.replace('\t', ' ') for l in subprocess.check_output([BIN, 'stat', ix], text=True).splitlines()))
            print(f'{"workload":24}{"kernel us p50":>14}{"p95":>8}{"p99":>8}{"blocks p50":>12}{"p99":>6}{"finalists":>11}{"pipe us p50":>13}{"p99":>8}')
            p = subprocess.Popen([BIN, 'query', ix], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
            for name, qs in loads.items():
                f = Path(tmp)/'q'
                f.write_text(''.join(qs))
                out = [list(map(int, l.split('\t'))) for l in subprocess.check_output([BIN, 'bench', ix, f, '5'], text=True).splitlines()[1:]]
                ns, blocks, finalists = [o[0]/1000 for o in out], [o[2] for o in out], [o[4] for o in out]
                trip = []
                for q in qs:
                    q = q.encode()
                    t = time.perf_counter()
                    p.stdin.write(q)
                    p.stdin.flush()
                    p.stdout.readline()
                    trip.append((time.perf_counter()-t)*1e6)
                print(f'{name:24}{pct(ns,.5):14.2f}{pct(ns,.95):8.2f}{pct(ns,.99):8.2f}{pct(blocks,.5):12}{pct(blocks,.99):6}'
                      f'{statistics.mean(finalists):11.1f}{pct(trip,.5):13.1f}{pct(trip,.99):8.1f}')
            p.stdin.close()
            p.wait()
            t = time.perf_counter()
            for _ in range(20):
                subprocess.run([BIN, 'query', ix], input=b'0\t0\t1\t-1\t-\n', capture_output=True)
            print(f'process start, open, one query: {(time.perf_counter()-t)*50:.1f} ms')


if __name__ == '__main__':
    main()
