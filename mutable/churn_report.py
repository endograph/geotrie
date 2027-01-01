"""Check matched query results and summarize sustained relocation trials."""
import csv
import sys
from pathlib import Path
from statistics import median

path=Path(sys.argv[1]) if len(sys.argv)>1 else Path(__file__).with_name("churn.csv")
with path.open() as f:
    rows=list(csv.DictReader(f))
seeds=sorted({r['seed'] for r in rows})
moves=[0,64000,*range(500000,10000001,500000)]
steps=sorted({r['step'] for r in rows},key=int)
assert steps in [['0','8','16'],['0','4','16'],['0','16','32']]
data={(r['step'],r['seed'],int(r['moves'])):r for r in rows}
assert len(rows)==len(data)==len(steps)*len(seeds)*len(moves)
for seed in seeds:
    for m in moves:
        assert len({data[s,seed,m]['checksum'] for s in steps})==1
for s in steps:
    def metric(key,m):
        return median(float(data[s,seed,m][key]) for seed in seeds)
    print('Step',s,'| moves, B/point, RSS MiB, peak MiB')
    for m in [0,64000,500000,1000000,5000000,10000000]:
        print(m,round(metric('tree_B',m)/2e6,3),round(metric('rss_B',m)/2**20,2),round(metric('peak_B',m)/2**20,2))
    times=[sum(float(data[s,seed,m]['ns_move'])*(m-prev) for prev,m in zip(moves,moves[1:]))/moves[-1] for seed in seeds]
    print('ns per move including RNG',list(map(lambda v:round(v,2),times)), 'median',round(median(times),2))
