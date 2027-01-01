"""Compare the exact traces with the earlier uncompacted SQLite runs."""
import csv
from pathlib import Path
from statistics import median

def read(name):
    with Path(__file__).with_name(name).open() as f:
        return list(csv.DictReader(f))

rows=read("backend.csv")
assert len(rows)==12
for mode in ("waves","mixed"):
    first=read("compact-"+mode+"-off.csv")[-1]
    group=[r for r in rows if r["trace"]==mode]
    assert {r["hot_hash"] for r in group}=={first["hot_hash"]}
    assert {r["uniform_hash"] for r in group}=={first["global_hash"]}
    print(mode)
    for engine in ("sqlite","native"):
        trials=[r for r in group if r["backend"]==engine]
        assert sorted(r["round"] for r in trials)==["1","2","3"]
        print(engine,{k:median(float(r[k]) for r in trials)
                      for k in list(trials[0])[3:] if not k.endswith("_hash")})
