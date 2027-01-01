#!/bin/sh
set -eu
assets="${1:?Pass the absolute path to opus2/assets}"
cd "$(dirname "$0")"
mkdir -p media
sips -Z 4096 "$assets/day16k.jpg" --out media/day.jpg
cp "$assets/lights8k.jpg" media/night.jpg
node split.cjs "$assets/day16k.jpg"
cp "$assets"/s2_*.jpg "$assets/lights.png" media/
ffmpeg -loglevel error -y -i ../cairo/Hilbert.mp4 -vn -c:a copy media/film.m4a
python3 cache.py
# The lesson soundtrack follows the original music edit without timed impact cues.
ffmpeg -loglevel error -y -i ../cairo/music.wav -filter_complex \
  '[0:a]atrim=start=16:end=60,asetpts=PTS-STARTPTS,afade=t=in:d=0.08,afade=t=out:st=43.97:d=0.03[a];[0:a]atrim=start=66:end=96,asetpts=PTS-STARTPTS,afade=t=in:d=0.03,afade=t=out:st=29.7:d=0.3[b];[a][b]concat=n=2:v=0:a=1[out]' \
  -map '[out]' -c:a aac -b:a 192k media/score.m4a
