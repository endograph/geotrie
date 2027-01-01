# The explainer video

[`geotrie.mp4`](../docs/geotrie.mp4), 76 seconds, made with [bloodshot](https://github.com/anomalyco/bloodshot) (built at `ac83b8d`).

The search on screen is recorded from the real engine: `trace.cpp` walks a real query and writes `data.blood`.
To fit the screen it shows one place in three, blocks of 32 places instead of 256, and a jump on the
3rd miss in a row instead of the 17th. The timings at the end are from the full benchmark, not this small map.

From the repository root, with `BS` set to a bloodshot checkout and `TOKYO` to the directory with the Tokyo files:

```sh
clang++ -std=c++20 -O2 -mcpu=native explainer/trace.cpp -o /tmp/trace
/tmp/trace $TOKYO/tokyo-places.tsv > explainer/data.blood
mkdir -p $BS/src/examples/flagship/geotrie && cp explainer/*.blood $BS/src/examples/flagship/geotrie/
cd $BS && ./scripts/bloodshot build geotrie && ./target/geotrie -o geotrie.mp4
```

The copy here was then compressed from 21 MB to 5.

Map data © OpenStreetMap contributors.
