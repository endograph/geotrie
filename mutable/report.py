"""Report medians across seeds and compare individual matched trials."""
from statistics import median
from pathlib import Path
import csv
import sys

def report(path):
    with open(path) as f:
        rows=list(csv.DictReader(f))
    assert len(rows)==27 and len({(r["n"],r["batch"]) for r in rows})==1
    print(f"\n### Changes per commit = {rows[0]['batch']}\n")
    print('| Traffic | Engine | Writes/s | Commit p50 / p99 µs¹ | Search p50 / p99 µs | DB / peak B per point | Tree B per point | Open + query ms |')
    print('|---|---|---:|---:|---:|---:|---:|---:|')
    for shape in ('local','cluster','jump'):
        for engine in ('plain','rtree','hybrid'):
            group=[r for r in rows if r['engine']==engine and r['shape']==shape]
            assert {r['seed'] for r in group}=={'42','73','81073'}
            def val(k):
                return median(min(float(r[k]),float(r['ordered_'+k[6:]])) if engine=='rtree' and k.startswith('query_') else float(r[k]) for r in group)
            def pair(k):
                return ' / '.join(f'{val(k+"_"+p+"_us"):.2f}' for p in ['p50','p99'])
            print(f"| {shape} | {engine} | {val('writes_s'):,.0f} | {pair('txn')} | {pair('query') if engine!='plain' else '—'} | {val('disk_Bpp'):.1f} / {val('peak_db_wal_Bpp'):.1f} | {val('tree_Bpp'):.1f} | {val('reopen_ms'):.2f} |")

    return rows

def compare(rows):
    pairs={}
    for r in rows:
        key=(r['shape'],r['seed'],r['batch'])
        assert r['engine'] not in pairs.setdefault(key,{})
        pairs[key][r['engine']]=r
    print("\n### Paired trials\n")
    print("Each ratio exceeds 1 when the hybrid wins. Each pair uses the same seed, traffic and batch size.\n")
    print("| Baseline | Metric | Wins | Min | Median | Max |")
    print("|---|---|---:|---:|---:|---:|")
    for engine in ('rtree','plain'):
        for metric in ('writes_s','txn_p50_us','txn_p99_us','move_p50_us','insert_p50_us','delete_p50_us','query_p50_us','query_p99_us','disk_Bpp','peak_db_wal_Bpp'):
            if engine=='plain' and metric.startswith('query_'):
                continue
            ratios=[]
            for group in pairs.values():
                a,b=group[engine],group['hybrid']
                baseline=float(a[metric])
                if metric.startswith('query_'):
                    baseline=min(baseline,float(a['ordered_'+metric[6:]]))
                ratio=baseline/float(b[metric])
                ratios.append(1/ratio if metric=='writes_s' else ratio)
            print(f"| {engine} | {metric} | {sum(x>1 for x in ratios)}/{len(ratios)} | {min(ratios):.2f} | {median(ratios):.2f} | {max(ratios):.2f} |")

if __name__=='__main__':
    print('# Mutable index measurements\n\nMedians across three seeds. ¹ Whole transaction including commit. Peak includes WAL after writes.')
    compare([row for path in sys.argv[1:] for row in report(Path(path))])
