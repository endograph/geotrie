import csv
from pathlib import Path

def read(name):
    with Path(__file__).with_name(name).open() as f:
        return list(csv.DictReader(f))

a,b=read("mixed.csv"),read("control.csv")
assert len(a)==len(b)==6
for k in ("updates","global_hash","hot_hash","evictions"):
    assert [r[k] for r in a]==[r[k] for r in b]
for k in ("global_hash","hot_hash"):
    assert a[-1][k]==a[-2][k]
assert int(a[-2]["evictions"])>0 and int(a[-2]["view_hits"])>0
s=read("interleaved.csv")
assert len(s)==4
for i in range(2):
    assert s[i]["views"]=="0" and s[i+2]["views"]=="64"
    assert s[i]["hash"]==s[i+2]["hash"] and s[i]["updates"]==s[i+2]["updates"]
print("Cached, uncached and reopened result checksums agree.")
