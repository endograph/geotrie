"""Search experiment. Count work, don't infer native latency from Python."""
import heapq
import math
import random
from statistics import median


def xyz(lat, lon):
    if not (-90 <= lat <= 90 and -180 <= lon <= 180):
        raise ValueError((lat, lon))
    if abs(lat) == 90:
        return (0., 0., lat / 90)
    a, b = math.radians(lat), math.radians(-180 if lon == 180 else lon)
    return math.cos(a)*math.cos(b), math.cos(a)*math.sin(b), math.sin(a)


def distance2(a, b):
    return sum((x-y)**2 for x, y in zip(a, b))


class Node:
    def __init__(self, rows, size):
        axes = list(zip(*(p for p, _, _ in rows)))
        self.box = [(min(a), max(a)) for a in axes]
        self.mask = 0
        for _, _, tags in rows:
            self.mask |= tags
        self.children = ()
        self.rows = ()
        if len(rows) <= size:
            self.rows = rows
            return
        axis = max(range(3), key=lambda i: self.box[i][1] - self.box[i][0])
        ordered = sorted(rows, key=lambda r: r[0][axis])
        mid = len(rows) // 2
        self.children = Node(ordered[:mid], size), Node(ordered[mid:], size)

    def bound(self, q):
        return distance2(q, [min(max(x, lo), hi) for x, (lo, hi) in zip(q, self.box)])


class Index:
    def __init__(self, rows, size=64):
        if size < 1:
            raise ValueError(size)
        self.root = Node(rows, size) if rows else None
        self.postings = {}
        for row in rows:
            mask = row[2]
            while mask:
                bit = mask & -mask
                self.postings.setdefault(bit, []).append(row)
                mask ^= bit

        # Eager for the experiment so we can measure the price of duplicating rows.
        self.maps = {bit: Node(group, size) for bit, group in self.postings.items()}

    def near(self, q, k, term=0, strategy='auto'):
        """Rows have a unique integer ID. Term is zero or one vocabulary bit."""
        if term < 0 or term & (term-1) or k < 1:
            raise ValueError((term, k))
        matches = self.postings.get(term, ())
        if term and (strategy == 'text' or (strategy == 'auto' and len(matches) <= 128)):
            return heapq.nsmallest(k, ((distance2(q, p), i) for p, i, _ in matches)), len(matches), 0
        best, queue = [], []
        nodes = scanned = 0

        def push(node):
            nonlocal nodes
            nodes += 1
            if strategy != 'space' and term and not node.mask & term:
                return
            heapq.heappush(queue, (node.bound(q), nodes, node))

        root = self.maps.get(term) if term and strategy == 'map' else self.root
        if root:
            push(root)
        while queue:
            lower, _, node = heapq.heappop(queue)
            # Equal distances may still improve the ID tie-break.
            if len(best) == k and lower > -best[0][0]:
                break
            for child in node.children:
                push(child)
            scanned += len(node.rows)
            for p, i, tags in node.rows:
                if term and not tags & term:
                    continue
                heapq.heappush(best, (-distance2(q, p), -i))
                if len(best) > k:
                    heapq.heappop(best)
        return sorted((-d, -i) for d, i in best), scanned, nodes


def scan(rows, q, k, term):
    return sorted((distance2(q, p), i) for p, i, tags in rows
                  if not term or term & tags)[:k]


def workload(n=20000):
    rng = random.Random(42)
    def point():
        if rng.random() < .8:
            return xyz(rng.gauss(37.77, .06), rng.gauss(-122.42, .08))
        return xyz(math.degrees(math.asin(rng.uniform(-1, 1))), rng.uniform(-180, 180))
    rows = [(point(), i, int(rng.random() < .25) | (2 if i % 500 == 0 else 0))
            for i in range(n)]
    return rows, [point() for _ in range(50)]


if __name__ == '__main__':
    rows, queries = workload()
    index = Index(rows)
    print('extra per-term row references:', sum(map(len, index.postings.values())))
    print('filter  plan    median rows inspected   median nodes considered')
    for term, label in enumerate(('all', 'common', 'rare')):
        expected = [scan(rows, q, 10, term) for q in queries]
        for plan in ('space', 'masked', 'map', 'auto'):
            counts = []
            for q, truth in zip(queries, expected):
                result, inspected, nodes = index.near(q, 10, term, plan)
                if result != truth:
                    raise AssertionError((q, term, plan, result, truth))
                counts.append((inspected, nodes))
            print(f'{label:7} {plan:7}', *(median(col) for col in zip(*counts)))
