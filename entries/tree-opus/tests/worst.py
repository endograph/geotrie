"""Known bad cases and codec costs. python3 -B tests/worst.py [n]"""
from collections import Counter
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import time
from test_entry import ENTRY, judge, run, sphere, CITIES

N = int(sys.argv[1]) if len(sys.argv) > 1 else 1000000


def timed(*args, data=''):
    start = time.perf_counter()
    out = run(*args, data=data)
    return time.perf_counter()-start, out


def main():
    g = random.Random(3)
    cases = {
        'one doorway holds everything': [(i, 1.5, 2.5, 'a') for i in range(1, N+1)],
        'every token is unique': [(i, *sphere(g), 'w'+''.join(chr(97+int(c)) for c in str(i)))
                                  for i in range(1, N+1)],
    }
    asks = {'nearest 1': (1.5, 2.5, 1, -1, '-'), 'everything, sorted': (1.5, 2.5, 0, -1, '-')}
    for name, rows in cases.items():
        with tempfile.TemporaryDirectory() as tmp:
            points, index = Path(tmp)/'p', Path(tmp)/'i'
            points.write_text(judge.lines(rows))
            took, _ = timed('build', points, index)
            print(f'{name}: {N} rows, build {took:.2f} s, {index.stat().st_size/N:.2f} bytes/row')
            for ask, q in asks.items():
                out = run('bench', index, data=judge.lines([q]*5))
                print(f'  {ask}: {min(int(l.split()[0]) for l in out)/1e6:.3f} ms, leaves {out[0].split()[2]}')
    print('codec start plus one line, ms:',
          *(round(1000*min(timed(c, data=d)[0] for _ in range(9)), 1)
            for c, d in [('encode', '1\t2\t3\n'), ('decode', '!!\n')]))
    spots = {'sphere': [sphere(g) for _ in range(100000)],
             'near listed cities': [(a+g.gauss(0, .1), b+g.gauss(0, .1)) for a, b in g.choices(CITIES, k=100000)]}
    for name, at in spots.items():
        for alphabet in [(), ('spoken',)]:
            for e in (3, 100, 10000):
                took, codes = timed('encode', *alphabet, data=judge.lines((*p, e) for p in at))
                lengths = Counter(map(len, codes))
                print(f'{name} {" ".join(alphabet) or "dense"} {e} m: mean {sum(map(len, codes))/len(codes):.2f},',
                      f'lengths {dict(sorted(lengths.items()))}, {took*1e6/len(codes):.2f} µs each')


if __name__ == '__main__':
    main()
