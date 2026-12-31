"""Compare two frozen dictionaries on synthetic, already ordered cell IDs."""
from bisect import bisect_left
from collections import Counter
from itertools import accumulate
from random import Random
from statistics import mean

PREFIX = 16
SUFFIX = 28
EPOCH = '00001'


def alphabetic(counts):
    """Split ordered spans near half their mass. One pseudocount per cell."""
    mass = list(accumulate((1 + counts[i] for i in range(1 << PREFIX)), initial=0))
    def visit(lo, hi, path):
        if hi - lo == 1:
            yield path
            return
        target = (mass[lo] + mass[hi]) / 2
        mid = bisect_left(mass, target, lo + 1, hi)
        split = min((i for i in (mid-1, mid) if lo < i < hi),
                    key=lambda i: abs(mass[i] - target))
        yield from visit(lo, split, path + '0')
        yield from visit(split, hi, path + '1')
    return list(visit(0, 1 << PREFIX, ''))


def shortcuts(counts):
    hot = {cell: f'1{rank:05b}' for rank, (cell, _) in enumerate(counts.most_common(32))}
    return [hot.get(i, f'0{i:016b}') for i in range(1 << PREFIX)]


def check(book, ordered=False):
    codes = sorted(book)
    assert len(codes) == 1 << PREFIX
    assert all(not b.startswith(a) for a, b in zip(codes, codes[1:]))
    if ordered:
        assert codes == book


if __name__ == '__main__':
    rng = Random(42)
    def sample(hot):
        return [rng.randrange(hot, hot+32) if rng.random() < .8 else rng.randrange(65536)
                for _ in range(100000)]
    training = Counter(sample(1000))
    cases = {'same': sample(1000), 'shifted': sample(40000), 'uniform': range(65536)}
    for build in (shortcuts, alphabetic):
        book = build(training)
        check(book, build == alphabetic)
        for name, cells in cases.items():
            bits = [len(EPOCH) + len(book[i]) + SUFFIX for i in cells]
            print(build.__name__, name, f'{mean(bits):.2f} bits',
                  f'{mean((n+4)//5 for n in bits):.2f} base32 symbols', 'max bits', max(bits))
