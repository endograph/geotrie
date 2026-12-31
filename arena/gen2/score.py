"""Score complete CSV runs. Compare against the best control on each metric."""
import csv
import sys
from collections import defaultdict

def score(path):
    groups = defaultdict(dict)
    with open(path) as f:
        for row in csv.DictReader(f):
            group = groups[row['shape'], int(row['n'])]
            if row['engine'] in group:
                raise ValueError('duplicate measurement')
            group[row['engine']] = row
    if {k[0] for k in groups} != {'sphere','urban','roads'} or len(groups)!=3:
        raise ValueError('incomplete trial')
    controls = {'nano8','nano16','nano32','nano64'}
    for (shape,n), group in groups.items():
        if set(group) not in (controls, controls|{'entry'}):
            raise ValueError('incomplete controls')
        print(path,shape,n,end=' ')
        ratios=[]
        for key in ('p50_ns','p99_ns','mean_ns'):
            best=min(float(group[c][key]) for c in controls)
            if 'entry' in group:
                value=float(group['entry'][key])
                ratios.append(best/value)
                print(f'{key} {best/value:.2f}x',end=' ')
            else:
                print(f'{key} target {best/10:.2f}',end=' ')
        print(('10x' if min(ratios[:2])>=10 else 'below target') if ratios else '')

if __name__=='__main__':
    for path in sys.argv[1:]:
        score(path)
