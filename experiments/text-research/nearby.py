"""One-off search of the most recently prepared city."""
import argparse
from pathlib import Path
import subprocess
from prepare import query

parser = argparse.ArgumentParser()
parser.add_argument("lat", type=float)
parser.add_argument("lon", type=float)
parser.add_argument("meters", type=float)
parser.add_argument("k", type=int)
parser.add_argument("text")
args = parser.parse_args()
if not (-90 <= args.lat <= 90 and -180 <= args.lon <= 180 and
        0 <= args.meters < float("inf") and 0 <= args.k < 2**32):
    parser.error("invalid coordinates, radius or k")
root = Path(__file__).resolve().parent
request = f"{args.lat} {args.lon} {args.meters} {args.k} {query(args.text)}"
out = subprocess.check_output(["data/nearby"], input=request, text=True, cwd=root)
city = (root / "data/city").read_text()
rows = (root / f"data/{city}-places.tsv").read_text().split("\n")
for hit in out.splitlines():
    row, meters = hit.split()
    print(f"{meters:>6} m  {rows[int(row)]}")
