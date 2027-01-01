"""Medians of four interleaved trials for each layout."""
import csv
from pathlib import Path
from statistics import median

for file, key, metrics in [
    ("compact.csv", "cache_KiB", ["tree_B","resident_B","peak_B","writes_s","reads_s","txn_p50_us","txn_p99_us","query_p50_us","query_p99_us"]),
    ("updates.csv", "traffic", ["ns_per_move","tree_B"]),
]:
    with Path(__file__).with_name(file).open() as f:
        rows=list(csv.DictReader(f))
    for group in sorted({r[key] for r in rows}):
        print(key, group)
        for metric in metrics:
            def value(layout):
                trials=[r for r in rows if r[key]==group and r["variant"]==layout]
                assert sorted(r["round"] for r in trials)==list("1234")
                return median(float(r[metric]) for r in trials)
            a,b=value("original"),value("compact")
            print(f"{metric:16} {a:12.3f} {b:12.3f} {100*(b/a-1):+6.1f}%")
