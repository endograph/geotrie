"""Verify equivalent ranked results, WAL recovery probes and compaction accounting."""
from pathlib import Path
import csv
from statistics import median
import sys

answers={}
for name in sys.argv[1:] or ["sustained-first.csv","sustained.csv","continuous.csv","bounded.csv","bounded-checkpoints.csv","split.csv","split-continuous.csv"]:
    with Path(__file__).with_name(name).open() as f:
        rows=list(csv.DictReader(f))
    gens=[48] if name in ("continuous.csv","bounded.csv","split-continuous.csv") else [8,16,24,31,32,40,47,48]
    assert len(rows)==6*len(gens)
    print(name)
    for g in gens:
        stage=[r for r in rows if int(r["generation"])==g]
        for r in stage:
            hashes=r["hot_hash"],r["uniform_hash"]
            assert answers.setdefault(g,hashes)==hashes
            tier=r["mode"]=="tiered"
            assert int(r["moves"])==65536*g
            files=int(r["files"])
            if r["mode"]=="split" and g<48:
                assert 1<=files<=32
                data=int(r["stored_B"])-528-24*files
                assert min(g,32)*65536*16<=data<=g*65536*16 and data%16==0
                continue
            assert files==(g.bit_count() if tier else 1)
            assert int(r["stored_B"])==(g if tier else min(g,32))*65536*16+(
                528+24*g.bit_count() if tier else 552 if r["mode"] in ("bounded","split") else 24)
        modes=["bounded" if name.startswith("bounded") else "full","tiered"]
        if name.startswith("split"):modes=["bounded","split"]
        for mode in modes:
            group=[r for r in stage if r["mode"]==mode]
            assert sorted(r["round"] for r in group)==["1","2","3"]
            def val(key):
                return median(float(r[key]) for r in group)
            print(g,mode,*(round(val(k),2) for k in [
                "moves_s","p50_us","p99_us","max_ms","drain_ms","hot_us","uniform_us","uniform_p99_us"]),
                round(val("peak_B")/2**20,2))

    if name=="split.csv":
        for mode in ("bounded","split"):
            interim=[r for r in rows if r["mode"]==mode and int(r["generation"])<48]
            final=[r for r in rows if r["mode"]==mode and int(r["generation"])==48]
            print(mode,"intermediate medians",{
                k:median(float(r[k]) for r in interim)
                for k in ("drain_ms","files","hot_us","uniform_us","uniform_p99_us")})
            print("max published MiB",max(int(r["stored_B"]) for r in interim)/2**20,
                  "median output MiB",median(int(r["segment_output_B"]) for r in final)/2**20)
