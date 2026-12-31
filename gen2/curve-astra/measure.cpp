#include "entry.cpp"
#define main driver_main
#include "driver.cpp"
#undef main
int main() {
    mt19937_64 rng(42);
    U n = 100000;
    for (int mode = 0; mode < 3; ++mode) {
        vector<Point> points;
        for (U i = 0; i < n; ++i)
            points.push_back(sample(rng, mode, i * 2654435761u));
        for (U i = 0; i < 12000; ++i)
            sample(rng, mode, 0);
        Index idx(points.data(), n);
        auto bytes = [](auto &v) { return v.capacity() * sizeof(v[0]); };
        auto extra = sizeof(idx) + bytes(idx.sorted) + bytes(idx.box) + bytes(idx.ranges) +
                     bytes(idx.split) + bytes(idx.regions) + bytes(idx.packets) + bytes(idx.grid) +
                     bytes(idx.order);
        cout << idx.m << " leaves, " << double(extra) / n << " extra bytes per point" << endl;
    }
}
