// Development bench with the public driver's data, query mix and shuffling, but
// fresh queries on every pass and only the engines asked for.
// Usage: bench N SEED SHAPE PASSES [nano]   env TUNE="bytes:termAtlas:masks:atlas"
#define main driver_main
#include "../../arena/gen4/driver.cpp"
#undef main
#include "engine.h"
int main(int argc, char** argv) {
    size_t n = stoull(argv[1]); string shape = argv[3]; int mode = shape == "sphere" ? 0 : shape == "urban" ? 1 : 2, passes = atoi(argv[4]);
    bool nano = argc > 5; mt19937_64 rng(stoull(argv[2]));
    if (const char* t = getenv("TUNE")) { auto& u = near4::tuning; int a = u.bytesPerPoint, b = 1, c = 1, d = 1; sscanf(t, "%d:%d:%d:%d", &a, &b, &c, &d); u.bytesPerPoint = a; u.termAtlas = b; u.masks = c; u.atlas = d; }
    vector<string> dict(4352); for (size_t i = 0; i < dict.size(); i++) dict[i] = "place" + to_string(i);
    auto local = [&](Point x) { return clamp(int((atan2(x.y, x.x) + M_PI) * 256 / (2 * M_PI)), 0, 255); };
    Data d; for (size_t i = 0; i < n; i++) { auto p = origin4(rng, mode, uint32_t(i * 2654435761u)); d.add(p, {{rng() % 4 ? "shop" : "cafe", dict[local(p)], dict[256 + rng() % 4096]}}); }
    Reference ref(d, 16); Entry4 entry(d); static_cast<near4::Engine*>(entry.s)->report(stderr);
    int kinds = mode == 2 ? 8 : 6, count = 12000; const char* names[] = {"nearest", "radius", "common", "local", "rare", "absent", "offroad", "near"};
    string heavy = getenv("HEAVY") ? getenv("HEAVY") : "cafe"; // or shop, in three points of four
    vector<double> quick[8], p50[2][8], p99[2][8], mean[2][8];
    for (int pass = 0; pass < passes; pass++) {
        vector<Request> requests;
        for (int i = 0; i < count; i++) for (int k = 0; k < kinds; k++) {
            Point p = origin4(rng, mode, 0);
            if (k >= 6) { double off = k == 6 ? .00025 : pow(10., -6 + 5 * generate_canonical<double, 53>(rng)), lat = asin(p.z) + off, lon = atan2(p.y, p.x); p = {cos(lat) * cos(lon), cos(lat) * sin(lon), sin(lat), 0}; }
            double r = pow(10., -6. + double(rng() % 601) * .01); Query q{p, k == 0 || k >= 6 ? double(INFINITY) : r * r, {}};
            if (k == 2) q.term = heavy; if (k == 3) q.term = dict[local(p)]; if (k == 4) q.term = dict[256 + rng() % 4096]; if (k == 5) q.term = "unknown";
            requests.push_back({q, k, {}});
        }
        shuffle(requests.begin(), requests.end(), rng);
        for (auto& r : requests) { uint32_t ids[10]; size_t c = ref.get(r.q, ids); r.expected.assign(ids, ids + c); }
        for (int j = 0; j < (nano ? 2 : 1); j++) {
            int e = nano ? (j + pass) % 2 : 0; vector<long long> times[8]; int seen[8] = {};
            for (auto& r : requests) {
#ifdef TREE_TRACE
                static size_t sum[8][3], last[3]; for (int z = 0; z < 3; z++) last[z] = near4::traced[z];
                uint32_t tmp[10]; entry.get(r.q, tmp); for (int z = 0; z < 3; z++) sum[r.kind][z] += near4::traced[z] - last[z];
                if (&r == &requests.back()) for (int z = 0; z < kinds; z++) printf("%s: tree %zu, full exact walk %zu, settled from list %zu\n", names[z], sum[z][0], sum[z][1], sum[z][2]);
#endif
                uint32_t ids[10]; auto before = Clock4::now(); size_t c = e ? ref.get(r.q, ids) : entry.get(r.q, ids);
                auto ns = chrono::duration_cast<chrono::nanoseconds>(Clock4::now() - before).count();
                if ((c != r.expected.size() || !equal(ids, ids + c, r.expected.begin())) && Answer4(ids, ids + c) != d.scan(r.q)) { printf("WRONG %s\n", names[r.kind]); return 1; }
                if (++seen[r.kind] > 2000) times[r.kind].push_back(ns);
            }
            for (int k = 0; k < kinds; k++) { auto& v = times[k]; sort(v.begin(), v.end()); if (!e) quick[k].push_back(100. * double(upper_bound(v.begin(), v.end(), 125) - v.begin()) / double(v.size())); double s = 0; for (auto x : v) s += double(x); p50[e][k].push_back(double(v[v.size() / 2 - 1])); p99[e][k].push_back(double(v[v.size() * 99 / 100 - 1])); mean[e][k].push_back(s / double(v.size())); }
        }
    }
    auto mid = [](vector<double> v) { sort(v.begin(), v.end()); return v[v.size() / 2]; };
    for (int k = 0; k < kinds; k++) {
        printf("%-7s %8zu %-8s p50 %5.0f p99 %5.0f mean %6.1f  <=125ns %4.1f%%", shape.c_str(), n, names[k], mid(p50[0][k]), mid(p99[0][k]), mid(mean[0][k]), mid(quick[k]));
        if (nano) printf("   nano16 %5.0f %5.0f %6.1f  ratio %5.1f %5.1f %5.1f", mid(p50[1][k]), mid(p99[1][k]), mid(mean[1][k]), mid(p50[1][k]) / mid(p50[0][k]), mid(p99[1][k]) / mid(p99[0][k]), mid(mean[1][k]) / mid(mean[0][k]));
        puts("");
    }
}
