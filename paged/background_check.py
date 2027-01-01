"""Check ranking and retirement and summarize medians across rotated runs."""
import csv
from pathlib import Path
from statistics import median
import sys

path=Path(sys.argv[1]) if len(sys.argv)>1 else Path(__file__).with_name("background.csv")
with path.open() as f:
    rows=list(csv.DictReader(f))
modes=["off","worker","light"] if any(r["mode"]=="light" for r in rows) else ["off","inline","worker","idle"]
keys=["foreground_s","complete_s","drain_ms","early_merges","eligible","p50_us","p99_us","hot_us","uniform_us","db_B"]
for workload in sorted({r["workload"] for r in rows}):
    series=[r for r in rows if r["workload"]==workload]
    for key in ("hot_hash","uniform_hash"):
        assert len({r[key] for r in series})==1
    print(workload,*keys)
    for mode in modes:
        group=[r for r in series if r["mode"]==mode]
        assert sorted(r["round"] for r in group)==["1","2","3"]
        for r in group:
            expected=112000 if workload=="waves" and mode!="off" else 0
            assert int(r["loc"])==expected and int(r["stale"])==0
            assert int(r["delta"])+expected==(128000 if workload=="waves" else 136103)
            if mode in ("worker","idle","light"):
                assert int(r["early_merges"])+int(r["eligible"])==(112 if expected else 0)
        values=[median(float(r[k]) for r in group) for k in keys]
        if mode=="off":
            base=values
        print(mode,*values,"change",*(f"{v/b-1:+.1%}" for v,b in zip(values[:2],base[:2])))
