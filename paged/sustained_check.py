"""Verify equivalent ranked results, WAL recovery probes and compaction accounting."""
from pathlib import Path
import csv
from statistics import median
import sys

answers={}
for name in sys.argv[1:] or ["sustained-first.csv","sustained.csv","continuous.csv","bounded.csv","bounded-checkpoints.csv"]:
    with Path(__file__).with_name(name).open() as f:
        rows=list(csv.DictReader(f))
    gens=[48] if name in ("continuous.csv","bounded.csv") else [8,16,24,31,32,40,47,48]
    assert len(rows)==6*len(gens)
    print(name)
    for g in gens:
        stage=[r for r in rows if int(r["generation"])==g]
        for r in stage:
            hashes=r["hot_hash"],r["uniform_hash"]
            assert answers.setdefault(g,hashes)==hashes
            tier=r["mode"]=="tiered"
            assert int(r["files"])==(g.bit_count() if tier else 1)
            assert int(r["moves"])==65536*g
            assert int(r["stored_B"])==(g if tier else min(g,32))*65536*16+(
                528+24*g.bit_count() if tier else 552 if r["mode"]=="bounded" else 24)
        for mode in ["bounded" if name.startswith("bounded") else "full","tiered"]:
            group=[r for r in stage if r["mode"]==mode]
            assert sorted(r["round"] for r in group)==["1","2","3"]
            def val(key):
                return median(float(r[key]) for r in group)
            print(g,mode,*(round(val(k),2) for k in [
                "moves_s","p50_us","p99_us","max_ms","drain_ms","hot_us","uniform_us","uniform_p99_us"]),
                round(val("peak_B")/2**20,2))
