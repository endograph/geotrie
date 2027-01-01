"""Normalize both sides and generate a deterministic, stratified city workload."""
from collections import Counter
from pathlib import Path
import sys
import random
import re
import unicodedata

def tokens(s):
    return re.findall(r"[^\W_]+", unicodedata.normalize("NFKC", s).casefold())

def query(s):
    words = tokens(s)
    if words[-2:] == ["near", "me"]:
        words = words[:-2]
    return " ".join(sorted(set(words)))

def main():
    rng = random.Random(512)
    city = sys.argv[1] if len(sys.argv)>1 else "Tokyo"
    data = Path("data")
    (data / "city").write_text(city.lower())
    rows = []
    counts = Counter()
    with (data / "rows").open("w") as out:
        for line in (data / f"{city.lower()}-places.tsv").read_text().split("\n"):
            if not line:
                continue
            lat, lon, labels = line.split("\t")
            values = [x.split("=", 1)[1] for x in labels.split(",")]
            name = tokens(values[-1])
            words = sorted(set(tokens(" ".join(values))))
            print(lat, lon, *words, file=out)
            rows.append((float(lat), float(lon), name))
            counts.update(words)
    rare = [row for row in rows if len(set(row[2])) >= 2 and
            any(counts[w] <= 5 and len(w) >= 4 for w in row[2])]
    print(len(rows), "places,", len(counts), "tokens,", len(rare), "rare name origins")
    cases = {
        "common": ["p", "r", "par", "rest", "c", "s", "con", "sch"],
        "coffee": ["coffee near me"],
        "multi": ["coffee sh", "スターバ cof", "cafe coff", "conven ロー", "ラーメン rest"],
        "rare": [],
        "absent": ["xyzzynotintokyo", "coffee xyzzynotintokyo"],
        "local_miss": ["スターバ coff", "coffee", "hotel", "hospital"],
        "adversarial": ["restaurant park", "school restaurant", "park convenience"],
    }
    if city == "Berlin":
        cases.update(
            common=["b", "r", "bak", "rest", "c", "s", "par", "sch"],
            multi=["coffee sh", "cafe coff", "ital rest", "berlin hotel", "pizza rest"],
            absent=["xyzzynotinberlin", "coffee xyzzynotinberlin"],
            local_miss=["cafe coff", "coffee", "hotel", "hospital"],
            adversarial=["restaurant school", "bakery pharmacy", "school supermarket"],
        )
    with (data / "queries").open("w") as out:
        for group, choices in cases.items():
            for i in range(512):
                lat, lon, _ = rng.choice(rows)
                radius = rng.choice([500, 2000, 10000])
                if group == "rare":
                    a, b, name = rng.choice(rare)
                    w = next(w for w in name if counts[w] <= 5 and len(w) >= 4)
                    text = w[:-1] + " " + next(t for t in name if t != w)[:3]
                    if i % 2:
                        lat, lon = a, b
                else:
                    text = rng.choice(choices)
                if group == "local_miss":
                    radius = 25
                if group == "adversarial":
                    radius = 80000
                print(group, lat, lon, radius, 10, query(text), file=out)

if __name__ == "__main__":
    main()
