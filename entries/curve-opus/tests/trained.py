"""Does training pay on queries it has not seen? usage: trained.py POINTS OUTDIR
The same places under four askers. Half of each asker's queries train."""
import collections, os, random, subprocess, sys
points, out = sys.argv[1:]
run = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'run')
g = random.Random(99)
rows = [l.rstrip('\n').split('\t') for l in open(points)]
count = collections.Counter(r[3] for r in rows)
near = lambda: g.choice(rows)[1:3]
common = [w for w, _ in count.most_common(8)]
middle = [w for w, c in count.items() if 512 < c < 8000]
askers = {
    'plain k=10': lambda: (*near(), 10, -1, '-'),
    'one of 8 common words': lambda: (*near(), 10, -1, g.choice(common)),
    'mid-frequency words': lambda: (*near(), 10, -1, g.choice(middle)),
    'half plain, half mid': lambda: (*near(), 10, -1, g.choice(middle) if g.random() < .5 else '-'),
}
subprocess.run([run, 'build', points, out + '/base'], check=True)
print('asker, mean blocks and p50/p95/p99 us on held-out queries: shape | trained')
if not middle:  # three-word vocabularies have none
    askers = dict(list(askers.items())[:2])
for name, ask in askers.items():
    for part, n in (('train', 20000), ('test', 3000)):
        with open(f'{out}/{part}.q', 'w') as f:
            f.writelines('\t'.join(map(str, ask())) + '\n' for _ in range(n))
    subprocess.run([run, 'build', points, out + '/fit', '--workload', out + '/train.q'], check=True)
    cells = []
    for index in ('base', 'fit'):
        o = subprocess.run([run, 'stats', f'{out}/{index}', out + '/test.q'], capture_output=True, text=True, check=True).stdout
        r = [list(map(int, l.split())) for l in o.splitlines()]
        ns = sorted(x[0] / 1000 for x in r)
        cells.append(f'{sum(x[1] for x in r)/len(r):7.2f} {ns[len(ns)//2]:6.2f} {ns[len(ns)*95//100]:6.2f} {ns[len(ns)*99//100]:6.2f}')
    print(f'{name:22}', ' | '.join(cells), flush=True)
