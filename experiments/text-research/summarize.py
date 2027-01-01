"""Compact a completed run or print the two checked-in reports."""
import csv
from collections import defaultdict
from math import ceil
from pathlib import Path
from statistics import median
import sys

plans = ["spatial", "postings", "integrated", "adaptive"]


def read(path):
    with open(path) as f:
        return list(csv.DictReader(f))


def compact(city):
    groups = defaultdict(list)
    for row in read("data/times.csv"):
        groups[int(row["trial"]), row["group"]].append(row)
    assert len(groups) == 12 * 7 and all(len(g) == 512 for g in groups.values())
    builds = Path("data/build.csv").read_bytes()
    assert len(builds.splitlines()) == 37
    Path(f"{city}-build.csv").write_bytes(builds)
    with open(f"{city}-quantiles.csv", "w") as f:
        out = csv.writer(f, lineterminator="\n")
        cols = [f"{p}_p{q}_ns" for p in plans for q in (50, 99)]
        out.writerow(["trial", "group", "queries", "empty", "hits", *cols])
        for (trial, group), rows in sorted(groups.items()):
            hits = [int(r["hits"]) for r in rows]
            values = []
            for plan in plans:
                times = sorted(int(r[plan+"_ns"]) for r in rows)
                values.extend(times[ceil(len(rows)*q)-1] for q in (.50, .99))
            out.writerow([trial, group, len(rows), hits.count(0), sum(hits), *values])


def report(city):
    print(city)
    builds = read(f"{city}-build.csv")
    for plan in plans[:3]:
        b = [r for r in builds if r["plan"] == plan]
        print(plan, "bytes", b[0]["bytes"], "build ms",
              round(median(int(r["ns"]) for r in b) / 1e6, 2))
    groups = defaultdict(list)
    for row in read(f"{city}-quantiles.csv"):
        groups[row["group"]].append(row)
    for group, rows in sorted(groups.items()):
        print(group, "empty", rows[0]["empty"], "mean hits",
              round(int(rows[0]["hits"])/int(rows[0]["queries"]), 2))
        for p in plans:
            print(f"  {p:12}", end="")
            for q in (50, 99):
                vals = [int(r[f"{p}_p{q}_ns"])/1000 for r in rows]
                print(f" {median(vals):.3f} [{min(vals):.3f}, {max(vals):.3f}]", end="")
            print()
        for baseline in plans[:2]:
            wins = sum(int(r["integrated_p50_ns"]) < int(r[baseline+"_p50_ns"]) for r in rows)
            print("  trials with lower integrated p50 than", baseline, wins, "/", len(rows))


if __name__ == "__main__":
    if len(sys.argv) == 2:
        city = sys.argv[1].lower()
        compact(city)
        report(city)
    else:
        for city in ("tokyo", "berlin"):
            report(city)
