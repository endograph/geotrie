"""Compare ranked-answer digests and disk access across the four configurations."""
import csv
from pathlib import Path

rows = list(csv.DictReader(Path(__file__).with_name("results.csv").open()))
assert len(rows) == 12
for traffic in ("global", "hot", "corner"):
    group = [r for r in rows if r["traffic"] == traffic]
    assert {(r["mode"],r["cache_MiB"]) for r in group} == {
        (m,s) for m in ("local","workers") for s in ("1","16")}
    for key in ("queries","checksum","shards","multi"):
        assert len({r[key] for r in group}) == 1
    for size in ("1","16"):
        assert len({(r["reads"],r["hits"]) for r in group if r["cache_MiB"]==size}) == 1
    print(traffic, group[0]["queries"], "queries agree across all configurations")
