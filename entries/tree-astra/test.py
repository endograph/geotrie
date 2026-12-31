import math
import random
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent


def run(*args, rows=()):
    data = ''.join('\t'.join(map(str, row))+'\n' for row in rows)
    return subprocess.run([HERE/'run', *args], input=data, text=True, check=True,
                          capture_output=True, timeout=30).stdout.splitlines()


def distance(a, b, x, y):
    if abs(a) == 90 or abs(x) == 90:
        return 6371000 * math.radians(abs(a-x))
    b, y = (-180 if v == 180 else v for v in (b, y))
    d = math.radians((y-b+180) % 360-180)
    p, q = map(math.radians, (a, x))
    h = math.sin((p-q)/2)**2 + math.cos(p)*math.cos(q)*math.sin(d/2)**2
    return 12742000 * math.asin(math.sqrt(min(h, 1)))


class TreeTest(unittest.TestCase):
    def compare(self, records, queries):
        with tempfile.TemporaryDirectory(dir=HERE) as tmp:
            src, index = Path(tmp)/'src', Path(tmp)/'db'
            src.write_text(''.join('%s\t%s\t%s\t%s\n' % row for row in records))
            run('build', src, index)
            src.unlink()
            answers = run('query', index, rows=queries)
            self.assertEqual(len(answers), len(queries))
            for query, line in zip(queries, answers):
                a, b, k, r, term = query
                hits = sorted((distance(a,b,x,y), i) for i,x,y,t in records
                              if term == '-' or term == t)
                expected = [i for d,i in hits if r < 0 or d <= r][:k or None]
                self.assertEqual(list(map(int, line.split())), expected, query)

    def test_boundaries(self):
        g = random.Random(951)
        points = [(0,180),(0,-180),(90,80),(90,-40),(-90,56),
                  (0,0),(0,179.9999999),(0,-179.9999999),(39,1),(-39,-179)]
        rows = [(10**32-i, *p, 'same') for i,p in enumerate(points*12)]
        queries = [(a,b,k,r,t) for a,b in points for k in [0,1,17]
                   for r in [0,-1] for t in ['same','-', 'unknown']]
        self.compare([], queries[:4])
        g.shuffle(rows)
        self.compare(rows, queries)

    def test_random(self):
        g = random.Random(352)
        rows = [(i, g.uniform(-90,90), g.uniform(-180,180),
                 g.choice(['a','a','aa','bbb','c'])) for i in range(1,1203)]
        queries = []
        for _ in range(320):
            a,b = g.uniform(-90,90), g.uniform(-180,180)
            i,x,y,t = g.choice(rows)
            radius = distance(a,b,x,y)
            queries.append((a,b,g.choice([0,1,5,70,5000]),
                            g.choice([-1,0,1e6,radius,math.nextafter(radius,0)]),
                            g.choice([t,'-','missing'])))
        self.compare(rows, queries)

    def test_codes(self):
        g = random.Random(824)
        points = [(90,1),(90,172),(0,-180),(0,180),(-90,-40)]
        points += [(g.uniform(-90,90),g.uniform(-180,180)) for _ in range(5000)]
        for e,width in [(3,7),(100,6),(10000,4)]:
            ny = math.ceil(math.pi*6371000/(1.4142*e))
            corners = [(i*180/ny-90,j*180/ny-180)
                       for i in [0,1,ny//2,ny-1,ny] for j in [0,1,ny,2*ny]]
            inputs = points + corners
            codes = run('encode', rows=[(*p,e) for p in inputs])
            self.assertEqual(len(inputs),len(codes))
            self.assertEqual(codes[0],codes[1])
            self.assertEqual(codes[2],codes[3])
            decoded = run('decode', rows=[(c,) for c in codes])
            self.assertEqual(len(inputs),len(decoded))
            for p,c,s in zip(inputs,codes,decoded):
                self.assertTrue(3 <= len(c) <= width and all(33<=ord(ch)<=126 for ch in c))
                x,y = map(float,s.split('\t'))
                self.assertTrue(-90<=x<=90 and -180<=y<=180)
                self.assertLessEqual(distance(*p,x,y),e)


if __name__ == '__main__':
    unittest.main()
