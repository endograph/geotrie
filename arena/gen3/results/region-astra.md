# Region Astra · parent verification

The independent rational oracle passed 104 windows on 10,000 objects
(seed 81073). File size was 1,998,292 bytes.

The entry's own scan and index agreed on every result. The selective
100k test used a 13,513,128-byte file built in 221 ms and 2,000 queries.
Median batch times over five runs were 53.8 ms indexed vs 641.2 ms scan.
The dense test ran once on 2,000 objects with 1,000 queries, 72.9 ms
indexed vs 69.1 ms scan. Both measurements include startup and output.
These fixtures differ in size and shape. They do not isolate density
or establish performance against other engines.

```sh
python3 arena/gen3/judge.py region-astra --seed 81073 --n 10000
cd gen3/region-astra
python3 -B test.py
python3 -B test.py --bench
```
