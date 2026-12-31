"""What did each choice buy? python3 -B tests/ablate.py [n]

Same reader and format, one choice changed at compile time. Work and bytes are
deterministic. Kernel time is the best p50 of five interleaved rounds.
"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import random
import subprocess
import sys
import tempfile
from bench import DATA, percentiles
from test_entry import ENTRY, VOCABULARIES, judge

VARIANTS = ['tree', 'hilbert', 'one_axis', 'leaf32', 'leaf128', 'blind']
KINDS = {'k=10': (10, -1, '-'), 'k=100': (100, -1, '-'), 'k=10 rare': (10, -1, None)}


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 1000000
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        def compile(v):
            subprocess.run(['rustc', '--edition', '2021', '-C', 'opt-level=3', '-C', 'codegen-units=1',
                            '--crate-name', v, '--cfg', v, '-o', tmp/v, ENTRY/'src/main.rs'], check=True)
        with ThreadPoolExecutor(3) as pool:
            list(pool.map(compile, VARIANTS))
        for name in ['judge', 'sphere', 'metros, 6 decimals, 5k words']:
            shape, words = DATA[name]
            g = random.Random(5)
            rows = [(i, *shape(g), VOCABULARIES[words](g)) for i in range(1, n+1)]
            counts = {}
            for r in rows:
                counts[r[3]] = counts.get(r[3], 0)+1
            rare = min((t for t in counts if counts[t] >= n/2000), key=counts.get)
            (tmp/'p').write_text(judge.lines(rows))
            texts = {kind: judge.lines((*shape(g), k, r, rare if t is None else t) for _ in range(1000))
                     for kind, (k, r, t) in KINDS.items()}
            for v in VARIANTS:
                subprocess.run([tmp/v, 'build', tmp/'p', tmp/f'{v}.index'], check=True)
            answers, best, work = {}, {}, {}
            for _ in range(5):
                for kind, text in texts.items():
                    for v in VARIANTS:
                        out = subprocess.run([tmp/v, 'bench', tmp/f'{v}.index'], input=text, text=True,
                                             capture_output=True, check=True).stdout
                        cols = list(zip(*(map(int, l.split('\t')) for l in out.splitlines())))
                        best[v, kind] = min(best.get((v, kind), 1e18), percentiles(cols[0])[0])
                        work[v, kind] = [sum(c)/len(c) for c in cols[1:4]]
            for kind, text in texts.items():
                got = {v: subprocess.run([tmp/v, 'query', tmp/f'{v}.index'], input=text, text=True,
                                         capture_output=True, check=True).stdout for v in VARIANTS}
                assert len(set(got.values())) == 1, 'variants disagree'
            print(f'\n## {name}, {n} rows. Per query: mean nodes / leaves / rows, best p50 µs')
            print('| variant | bytes/row |', ' | '.join(KINDS), '|\n|---|--:|'+'---|'*len(KINDS))
            for v in VARIANTS:
                print(f'| {v} | {(tmp/f"{v}.index").stat().st_size/n:.2f} | ' + ' | '.join(
                    '{:.1f} / {:.1f} / {:.0f}, {:.2f}'.format(*work[v, k], best[v, k]/1000) for k in KINDS), '|', flush=True)


if __name__ == '__main__':
    main()
