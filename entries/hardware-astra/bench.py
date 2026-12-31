"""Single-process-at-a-time diagnostic, including the pipe and formatting costs."""
from pathlib import Path
from time import perf_counter_ns as clock
from collections import defaultdict
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'arena'))
from judge import fixture, lines

def finish(proc):
    _, status, usage = os.wait4(proc.pid, 0)
    proc.returncode = os.waitstatus_to_exitcode(status)
    if proc.returncode:
        raise RuntimeError(proc.returncode)
    return usage.ru_maxrss / (1048576 if sys.platform == 'darwin' else 1024)

def quantiles(values):
    a = sorted(values)
    return ' '.join(f'{a[(len(a)*q-1)//100]/1000:.2f}' for q in (50,95,99))

n = int(sys.argv[1]) if len(sys.argv)>1 else 100000
with tempfile.TemporaryDirectory(dir='.') as td:
    src, idx = Path(td)/'src', Path(td)/'idx'
    start = clock()
    subprocess.run(['./prepare'],check=True)
    print('prepare seconds', (clock()-start)/1e9)
    rows, qs, _ = fixture(n, 42)
    src.write_text(lines(rows))
    del rows
    start = clock()
    rss = finish(subprocess.Popen(['./run','build',src,idx]))
    print('build seconds', (clock()-start)/1e9, 'MiB', rss, 'bytes',idx.stat().st_size)
    src.unlink()
    requests = [(('missing' if t=='missing' else 'all' if k==0 else 'top'),
                 lines([q]).encode()) for q in qs[4:] for _,_,k,_,t in [q]]
    rt, kernel = defaultdict(list), defaultdict(list)
    with tempfile.TemporaryFile(dir='.') as log:
        start = clock()
        proc = subprocess.Popen(['./run','query',idx],stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,stderr=log,env=dict(os.environ,ASTRA_TIMING='1'))
        proc.stdin.write(b'0\t0\t1\t-1\t-\n')
        proc.stdin.flush()
        assert proc.stdout.readline()
        print('launch through first answer ms', (clock()-start)/1e6)
        for group, data in requests*100:
            start = clock()
            proc.stdin.write(data)
            proc.stdin.flush()
            assert proc.stdout.readline()
            rt[group].append(clock()-start)
        proc.stdin.close()
        print('query peak MiB', finish(proc))
        log.seek(0)
        print('map and header us', int(log.readline())/1000)
        log.readline()
        for (group,_),elapsed in zip(requests*100,log,strict=True):
            kernel[group].append(int(elapsed))
    print('microseconds p50 p95 p99')
    for group in rt:
        print(group, len(rt[group]), 'pipe',quantiles(rt[group]),'kernel',quantiles(kernel[group]))
