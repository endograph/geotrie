"""Diagnostics, not a benchmark against anyone. python3 -B tests/bench.py [n] [queries]

Reports build time, peak memory, bytes, in-process kernel percentiles, work per
query and persistent pipe round trips. ORACLE=m also checks m queries per line of the
table, DATA=word picks data sets. Run it alone: other load distorts the timings.
"""
import os
from pathlib import Path
import random
import resource
import subprocess
import sys
import tempfile
import time
from test_entry import ENTRY, judge, sphere, clamp, VOCABULARIES

N = int(sys.argv[1]) if len(sys.argv) > 1 else 100000
Q = int(sys.argv[2]) if len(sys.argv) > 2 else 1000
CHECK = int(os.environ.get('ORACLE', 0))


def city(g):
    return clamp(g.gauss(37.77, .03), g.gauss(-122.42, .04))


def metro(g):
    r = random.Random(g.randrange(300))
    a, b = r.uniform(-50, 60), r.uniform(-180, 180)
    s = 10**r.uniform(-2, 0)
    return tuple(round(x, 6) for x in clamp(g.gauss(a, s), g.gauss(b, s)))


DATA = {
    'judge': (lambda g: city(g) if g.random() < .75 else sphere(g), 'few'),
    'sphere': (sphere, 'few'),
    'metros, 6 decimals, 5k words': (metro, 'many'),
    'remote city': (city, 'few'),
    'polar cap': (lambda g: (90-abs(g.gauss(0, .1)), g.uniform(-180, 180)), 'few'),
}
KINDS = {
    'k=1': (1, -1, '-'), 'k=10': (10, -1, '-'), 'k=10 common': (10, -1, 0), 'k=10 rare': (10, -1, 1),
    'k=100 50km': (100, 50000, '-'), 'all in 1km': (0, 1000, '-'), 'missing': (10, -1, 'zzz'),
    'k=10 within 10Mm': (10, 1e7, '-'), 'k=1000': (1000, -1, '-'),
}


def percentiles(xs):
    xs = sorted(xs)
    return [xs[min(len(xs)-1, int(len(xs)*p))] for p in (.5, .95, .99)]


def main():
    for name, (shape, words) in DATA.items():
        if os.environ.get('DATA', '') not in name:
            continue
        g = random.Random(11)
        rows = [(i, *shape(g), VOCABULARIES[words](g)) for i in range(1, N+1)]
        counts = {}
        for r in rows:
            counts[r[3]] = counts.get(r[3], 0)+1
        by_count = sorted(counts, key=counts.get)
        tokens = [by_count[-1], next(t for t in by_count if counts[t] >= N/2000)]
        with tempfile.TemporaryDirectory() as tmp:
            points, index = Path(tmp)/'p', Path(tmp)/'i'
            points.write_text(judge.lines(rows))
            start = time.perf_counter()
            r = subprocess.run(['/usr/bin/time', '-l' if sys.platform == 'darwin' else '-v',
                                ENTRY/'run', 'build', points, index], capture_output=True, text=True, check=True)
            took = time.perf_counter()-start
            peak = next(l.strip() for l in r.stderr.splitlines() if 'maximum resident' in l.lower())
            size = index.stat().st_size
            print(f'\n## {name}: {N} rows, build {took:.2f} s, {size/N:.2f} bytes/row, {peak}', flush=True)
            print('| query | kernel p50 µs | p95 | p99 | nodes | leaves | rows | pipe p50 µs | p95 | p99 |')
            print('|---|--:|--:|--:|--:|--:|--:|--:|--:|--:|')
            for kind, (k, radius, token) in KINDS.items():
                token = tokens[token] if isinstance(token, int) else token
                at = sphere if name == 'remote city' else shape
                queries = [(*at(g), k, radius, token) for _ in range(Q)]
                text = judge.lines(queries)
                out = subprocess.run([ENTRY/'run', 'bench', index], input=text, text=True,
                                     capture_output=True, check=True).stdout
                cols = list(zip(*(map(int, l.split('\t')) for l in out.splitlines())))
                kernel = [t/1000 for t in percentiles(cols[0])]
                work = [percentiles(c)[0] for c in cols[1:4]]
                pipe = []
                with subprocess.Popen([ENTRY/'run', 'query', index], stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE) as p:
                    for i, line in enumerate(text.encode().splitlines(True)):
                        t = time.perf_counter()
                        p.stdin.write(line)
                        p.stdin.flush()
                        answer = p.stdout.readline()
                        pipe.append((time.perf_counter()-t)*1e6)
                        if i < CHECK and list(map(int, answer.split())) != judge.oracle(rows, queries[i]):
                            raise AssertionError(queries[i])
                    p.stdin.close()
                print(f'| {kind} | ' + ' | '.join(f'{x:.1f}' for x in kernel) + ' | '
                      + ' | '.join(map(str, work)) + ' | ' + ' | '.join(f'{x:.0f}' for x in percentiles(pipe)) + ' |')


if __name__ == '__main__':
    main()
