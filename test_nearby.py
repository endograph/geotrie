import unittest
from nearby import Index, scan, workload, xyz


class NearbyTests(unittest.TestCase):
    def check_plans(self, rows, queries):
        index = Index(rows, size=2)
        for q in queries:
            for term in (0, 1, 2, 4):
                for k in (1, 10):
                    expected = scan(rows, q, k, term)
                    for plan in ('space', 'masked', 'text', 'map', 'auto'):
                        self.assertEqual(index.near(q, k, term, plan)[0], expected)

    def test_empty(self):
        self.check_plans([], [xyz(0, 0)])

    def test_boundaries_and_ties(self):
        points = [xyz(0, x) for x in (180, -180, 179.99, -179.99, 0)]
        points += [xyz(y, x) for y in (-90, 90) for x in (90, -90)]
        self.assertEqual(points[0], points[1])
        self.assertEqual(points[-1], points[-2])
        rows = [(p, i, 3) for i, p in enumerate(points)]
        self.check_plans(rows[::-1], points)
        self.check_plans([(points[0], i, 1) for i in reversed(range(20))], points)

    def test_synthetic(self):
        rows, queries = workload(501)
        self.check_plans(rows, queries[:10])
