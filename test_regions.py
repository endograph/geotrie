import unittest
from arena.gen3.judge import fixture, hits, crosses


class RegionTests(unittest.TestCase):
    def test_closed_windows(self):
        rows,qs=fixture(42,5)
        self.assertEqual([sorted(r[1] for r in rows if hits(r,q)) for q in qs[:8]],
                         [[1,2,3,5],[1,2,3],[4],[],[3],[3],[1,2,3,4,5],[1,2,3]])

    def test_rational_crossing(self):
        self.assertTrue(crosses((0,0,0),(3,6,9),[(1,1),(2,2),(3,3)]))
        self.assertFalse(crosses((0,0,0),(3,6,9),[(1,1),(2,2),(4,5)]))

    def test_concave_both_windings(self):
        vertices=[(0,0),(8,0),(8,3),(3,3),(3,8),(0,8)]
        for path in [vertices,vertices[::-1]]:
            row=('G',7,6,*sum(path,()))
            self.assertTrue(hits(row,(1,1,0,0,2,2,0,0)))
            self.assertFalse(hits(row,(4,4,0,0,5,5,0,0)))
            self.assertTrue(hits(row,(3,4,0,0,5,5,0,0)))
