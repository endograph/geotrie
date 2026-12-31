"""Sequential measurements. python3 tests/measure.py [N] [KIND ...]. Diagnostics, not a baseline comparison."""
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).parent))
from gen import globe, make, tsv

RUN = str(Path(__file__).resolve().parent.parent/'run')


def spawn(args, data=None):
    """Seconds and peak MB of one child."""
    t = time.perf_counter()
    p = subprocess.Popen([RUN, *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    if data:
        p.stdin.write(data)
    p.stdin.close(); p.stdout.read(); p.stdout.close()
    _, status, use = os.wait4(p.pid, 0)
    p.returncode = status
    assert status == 0
    return time.perf_counter()-t, use.ru_maxrss/(2**20 if sys.platform == 'darwin' else 2**10)


def pct(v):
    v = sorted(v)
    return ' '.join(f'{name} {v[int(len(v)*q)]:.1f}' for name, q in (('p50', .5), ('p95', .95), ('p99', .99)))


def main(n, kinds):
    for kind in kinds:
        g = random.Random(kind)
        rows, _ = make(kind, n, 1, 0)
        with tempfile.TemporaryDirectory() as tmp:
            p, i = tmp+'/p', tmp+'/i'
            Path(p).write_text(tsv(rows))
            best = min(spawn(['build', p, i]) for _ in range(3))
            size = os.path.getsize(i)
            print(f'{kind} n={n}: build {best[0]*1000:.0f} ms, build peak {best[1]:.0f} MB, index {size} bytes ({size/n:.2f}/row)')
            first = b'10\t10\t10\t-1\t-\n'
            print('  process start + open + 1 query, ms:', pct([spawn(['query', i], first)[0]*1000 for _ in range(40)]))
            q = subprocess.Popen([RUN, 'query', i], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
            reader = os.fdopen(os.dup(q.stdout.fileno()), 'rb')
            for name, k, r, t in (('k=10 any', 10, -1, '-'), ('k=10 token', 10, -1, None), ('k=100 1km', 100, 1000, '-')):
                times = []
                for _ in range(5000):
                    a, b = g.choice(rows)[1:3] if g.random() < .8 else globe(g)
                    line = tsv([(a, b, k, r, t or g.choice(rows)[3])]).encode()
                    s = time.perf_counter()
                    q.stdin.write(line); reader.readline()
                    times.append((time.perf_counter()-s)*1e6)
                print(f'  round trip {name}, us:', pct(times))
            q.stdin.close(); reader.close(); q.stdout.close()
            peak = os.wait4(q.pid, 0)[2].ru_maxrss/(2**20 if sys.platform == 'darwin' else 2**10)
            q.returncode = 0
            print(f'  query peak {peak:.1f} MB including touched index pages')
    g = random.Random(4)
    for name, draw in (('uniform sphere', lambda: globe(g)), ('0-55 N', lambda: (g.uniform(0, 55), g.uniform(-180, 180))),
                       ('10-50 S', lambda: (-g.uniform(10, 50), g.uniform(-180, 180)))):
        out = []
        for e in (3, 100, 10000):
            r = subprocess.run([RUN, 'encode'], input=tsv([(*draw(), e) for _ in range(20000)]), text=True,
                               capture_output=True, check=True)
            c = r.stdout.split('\n')[:-1]
            out.append(f'{e} m {sum(map(len, c))/len(c):.3f}')
        print('mean code characters,', name+':', ', '.join(out))


if __name__ == '__main__':
    main(int((sys.argv+[1000000])[1]) if len(sys.argv) > 1 else 1000000, sys.argv[2:] or ['city', 'zipf', 'uniform'])
