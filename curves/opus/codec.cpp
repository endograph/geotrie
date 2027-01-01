// Codec throughput on fixture points, best of 15 passes. Built by lab.sh.
#define main driver_main
#include "driver8.cpp"
#undef main
#include "entry.cpp"
int main() {
    using namespace lab;
    for (int shape = 0; shape < 4; ++shape) {
        Fixture f(50000, shape, 7 + shape);
        Model* m = curve::compile(f.points.data(), f.points.size(), f.training.data(), f.training.size());
        vector<U> k(f.points.size());
        double enc = 1e9, dec = 1e9, ref = 1e9, n = double(k.size());
        U sink = 0;
        for (int r = 0; r < 15; ++r) {
            auto t = Clock::now();
            for (size_t i = 0; i < k.size(); ++i) k[i] = encode(m, f.points[i]);
            enc = min(enc, elapsed(t) / n);
            t = Clock::now();
            for (U key : k) { XY p = decode(m, key); sink += p.x ^ p.y; }
            dec = min(dec, elapsed(t) / n);
            t = Clock::now();
            for (XY p : f.points) sink += Fixed<true>{}.key(p);
            ref = min(ref, elapsed(t) / n);
        }
        printf("shape %d encode %.1f ns decode %.1f ns reference hilbert encode %.1f ns (%d)\n", shape, enc, dec, ref, int(sink & 1));
        release(m);
    }
}
