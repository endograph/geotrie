"""Timings and code lengths, one thing at a time. usage: perf.py DIR N
DIR holds SHAPE.N.p and SHAPE.N.q from data.py. A smoke run, not a benchmark."""
import math, os, random, re, subprocess, sys, time
from pathlib import Path
HERE = Path(__file__).resolve().parent
run = str(HERE.parent / 'run')
D, n = sys.argv[1:]


def pct(v):
    v = sorted(v)
    return '/'.join(f'{v[min(len(v)-1, int(len(v)*p))]*1e6:.1f}' for p in (.5, .95, .99))


def talk(args, lines):
    """Seconds to first answer, then one round trip per line."""
    t = time.perf_counter()
    p = subprocess.Popen([run, *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    trips = []
    for i, l in enumerate(lines):
        if i: t = time.perf_counter()
        p.stdin.write(l); p.stdin.flush(); p.stdout.readline()
        trips.append(time.perf_counter() - t)
    p.stdin.close(); p.wait()
    return trips[0], trips[1:]


def memory(args, stdin):
    e = subprocess.run(['/usr/bin/time', '-l', run, *args], stdin=stdin, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True).stderr
    return int(re.search(r'(\d+)\s+maximum resident', e)[1]) / 1e6


print('shape    build_s build_MB bytes/pt first_ms query_MB | round trip us p50/p95/p99: plain k<=10, filtered k<=10, radius')
for s in 'city', 'sphere', 'towns', 'roads':
    p, i = f'{D}/{s}.{n}', f'{D}/{s}.{n}.i'
    t = min((lambda a: (subprocess.run([run, 'build', p+'.p', i], check=True), time.perf_counter()-a)[1])(time.perf_counter()) for _ in range(3))
    qs = open(p+'.q', 'rb').readlines()
    first = sorted(talk(('query', i), qs[:1])[0] for _ in range(9))[4]
    _, trips = talk(('query', i), qs)
    groups = [[], [], []]
    for q, x in zip(qs[1:], trips):
        f = q.rstrip().split(b'\t')
        groups[2 if f[3] in (b'50000', b'1000') else int(f[4] != b'-')].append(x)
    print(f'{s:8} {t:6.2f} {memory(("build", p+".p", i), None):8.0f} {os.path.getsize(i)/int(n):8.2f} {first*1e3:8.2f} {memory(("query", i), open(p+".q")):8.1f} |', ' '.join(map(pct, groups)), flush=True)

# Towns typed from memory that are not in the atlas.
TOWNS = '''43.77 -79.23;41.88 12.49;47.56 7.59;43.30 5.37;50.37 -4.14;54.05 -2.80;52.20 0.12;51.75 -1.26;55.95 -3.19;57.15 -2.09;53.27 -9.05;48.39 -4.49;45.90 6.13;43.32 -1.98
42.88 -8.54;37.18 -3.60;40.21 -8.43;46.95 7.45;47.27 11.39;47.80 13.04;43.77 11.26;40.63 14.60;37.50 15.09;39.22 9.12;54.32 10.14;50.78 6.08;49.41 8.69;55.40 10.39;63.43 10.40;60.39 5.32
63.83 20.26;65.01 25.47;61.50 23.79;58.38 26.72;54.90 23.90;53.13 23.16;49.55 25.59;46.77 23.59;43.21 27.92;39.36 22.94;35.34 25.13;36.20 36.16;38.42 27.14;64.15 -21.94;66.50 25.73
35.68 -105.94;44.05 -121.32;46.87 -113.99;43.07 -89.40;42.28 -83.74;40.80 -77.86;44.48 -73.21;43.66 -70.26;35.60 -82.55;32.08 -81.09;30.44 -84.28;46.79 -92.10;47.66 -117.43;45.78 -108.50;64.84 -147.72;19.70 -155.09;50.67 -120.33;52.13 -106.67;48.43 -123.36;47.56 -52.71
17.06 -96.72;21.02 -101.26;14.56 -90.73;12.43 -86.88;18.23 -66.04;12.12 -68.93;-13.53 -71.97;-16.50 -68.13;-2.90 -79.00;-51.62 -69.22;-41.13 -71.31;-31.42 -64.19;-27.37 -55.90;-22.97 -43.18;-3.12 -60.02;-12.97 -38.50
33.89 35.50;30.33 35.44;31.63 -8.00;27.15 -13.20;13.45 -16.58;5.10 -1.25;-3.37 36.68;-20.16 57.50;-34.05 23.05;-22.56 17.08;-19.92 23.42;-4.62 55.45;0.52 35.27;15.34 38.93;11.59 43.15
27.72 85.32;27.47 89.64;34.15 77.58;32.24 77.19;15.49 73.83;11.93 79.83;7.29 80.63;4.18 73.51;22.35 91.78;19.89 102.13;18.79 98.98;13.36 103.86;10.03 105.78;16.46 107.59;5.98 116.07;1.55 110.34;-8.65 115.22;-8.58 116.12;-2.53 140.72
43.06 141.35;36.56 136.66;32.75 129.88;26.21 127.68;33.50 126.53;45.75 126.63;26.87 100.23;29.65 91.14;47.92 106.92;52.03 113.50;62.03 129.73;53.02 158.65
-42.88 147.33;-16.92 145.77;-12.46 130.84;-23.70 133.88;-45.87 170.50;-36.85 174.76;-17.73 168.32;-22.28 166.46;-17.54 -149.57;-13.83 -171.77'''
towns = [tuple(map(float, x.split())) for l in TOWNS.split('\n') for x in l.split(';')]
g = random.Random(8)
near = lambda a, b, s: (a + g.gauss(0, s) / 111, b + g.gauss(0, s) / 111 / math.cos(math.radians(a)))
atlas = [(int(a) / 100, int(b) / 100) for a, b in re.findall(r'\((-?\d+),(-?\d+),\d+\)', (HERE.parent / 'src/atlas.rs').read_text())]
sets = {
    'near atlas cities, 5 km': [near(*g.choice(atlas), 5) for _ in range(5000)],
    'near 130 typed towns, 3 km': [near(*g.choice(towns), 3) for _ in range(5000)],
    'uniform sphere': [(math.degrees(math.asin(g.uniform(-1, 1))), g.uniform(-180, 180)) for _ in range(5000)],
}
print('\nmean characters, 94-symbol alphabet          3 m   100 m   10 km   (one length for all of Earth: 7, 6, 4)')
for name, places in sets.items():
    row = []
    for e in 3, 100, 10000:
        text = ''.join(f'{a}\t{b}\t{e}\n' for a, b in places)
        row.append(sum(map(len, subprocess.run([run, 'encode'], input=text, capture_output=True, text=True, check=True).stdout.split('\n'))) / len(places))
    print(f'{name:40}', '  '.join(f'{x:6.2f}' for x in row))
lines = [f'{a}\t{b}\t3\n'.encode() for a, b in sets['uniform sphere'][:3000]]
first, trips = talk(('encode',), lines)
codes = subprocess.run([run, 'encode'], input=b''.join(lines), capture_output=True).stdout.splitlines(True)
f2, t2 = talk(('decode',), codes)
print(f'encode first {first*1e3:.2f} ms, then {pct(trips)} us; decode first {f2*1e3:.2f} ms, then {pct(t2)} us; {memory(("decode",), subprocess.DEVNULL):.1f} MB')
