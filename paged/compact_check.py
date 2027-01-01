"""Compare pause/reopen state, ranked query results, and per-cell retirement."""
import csv
from pathlib import Path

def read(name):
    with Path(__file__).with_name(f"compact-{name}.csv").open() as f:
        return list(csv.DictReader(f))

counts = read("counts")
for workload, blocks in [("mixed",4), ("waves",2)]:
    control = read(workload+"-off")
    for policy in ("off","eager","quiet"):
        data = read(workload+"-"+policy)
        meta = [r for r in counts if r["workload"]==workload and r["policy"]==policy]
        assert len(meta)==len(data)==len(control)==blocks+2
        for m,r,c in zip(meta,data,control):
            for key in ("phase","updates"):
                assert m[key]==r[key]==c[key]
            for key in ("global_hash","hot_hash"):
                assert r[key]==c[key]
            base = next(t for t in counts if t["policy"]=="off" and t["workload"]==workload
                        and t["phase"]==r["phase"] and t["updates"]==r["updates"])
            assert int(m["delta"])+int(m["loc"])==int(base["delta"])
        for key in ("delta","loc","stale"):
            assert meta[-1][key]==meta[-2][key]
        for key in ("global_hash","hot_hash"):
            assert data[-1][key]==data[-2][key]
        seconds=sum(64000/int(r["writes_s"]) for r in data[1:-1])
        r,m=data[-2],meta[-2]
        print(workload,policy,round(blocks*64000/seconds),"moves/s",
              round(int(r["db_B"])/2**20,2),"MiB",m["loc"],"packed",m["stale"],"stale",
              r["batch_p99_us"],"final p99 us")
