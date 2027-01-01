"""Rotate CLI order on identical warm batches. Verify every ID outside timing."""
from pathlib import Path
from statistics import median
from subprocess import run, PIPE
from tempfile import TemporaryDirectory
from time import perf_counter
from judge import fixture, hits

root = Path(__file__).resolve().parents[2] / 'gen3'
names = ['region-astra', 'region-neon', 'region-opus']
rows, queries = fixture(81073, 100000)
expected = [sorted(r[1] for r in rows if hits(r, q)) for q in queries]
payload = ''.join('Q ' + ' '.join(map(str, q)) + '\n' for q in queries).encode()
print('entry,bytes,build_ms,median_batch_ms,rounds_ms')
with TemporaryDirectory() as tmp:
    src = Path(tmp) / 'input'
    src.write_text(''.join(' '.join(map(str, r)) + '\n' for r in rows))
    builds, times = {}, {name: [] for name in names}
    for name in names:
        run(['./prepare'], cwd=root/name, check=True)
        start = perf_counter()
        run(['./run','build',src,Path(tmp)/name], cwd=root/name, check=True)
        builds[name] = (perf_counter()-start)*1000
    src.unlink()
    for i in range(-1, 6):
        for name in names[i%3:] + names[:i%3]:
            start = perf_counter()
            result = run(['./run','query',Path(tmp)/name], cwd=root/name,
                         input=payload, stdout=PIPE, check=True)
            elapsed = (perf_counter()-start)*1000
            if [list(map(int, line.split())) for line in result.stdout.splitlines()] != expected:
                raise ValueError(name)
            if i >= 0:
                times[name].append(elapsed)
    for name in names:
        print(name, (Path(tmp)/name).stat().st_size, round(builds[name],2),
              round(median(times[name]),2), ' '.join(f'{v:.2f}' for v in times[name]), sep=',')
