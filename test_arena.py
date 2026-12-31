import unittest
from arena.judge import distance, fixture, oracle


class JudgeTests(unittest.TestCase):
    def test_canonical_locations(self):
        self.assertEqual(distance(13, 7, 90, 30), distance(13, 7, 90, -89))
        self.assertEqual(distance(0, 179.9999, 0, -180), distance(0, 179.9999, 0, 180))
        self.assertEqual(distance(90, 18, 90, 160), 0)

    def test_order_and_limit(self):
        rows, queries, _ = fixture(2000, 42)
        self.assertEqual([oracle(rows, q) for q in queries[:4]], [[1,2], [3], [1,2,8], [6]])

    def test_radius_inclusive_and_filter_first(self):
        rows = [(2, 0, 0, 'a'), (1, 0, 1, 'b'), (3, 0, 2, 'b')]
        r = distance(0, 0, 0, 1)
        self.assertEqual(oracle(rows, (0,0,1,r,'b')), [1])
        self.assertEqual(oracle(rows, (0,0,0,r-0.01,'b')), [])
