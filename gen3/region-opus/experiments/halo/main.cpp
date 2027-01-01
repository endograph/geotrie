#include <array>
#include <charconv>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "baseline.h"
using namespace geo; using namespace std;

struct Mapped {
    const char* data = nullptr; size_t size = 0;
    explicit Mapped(const char* path) {
        int fd = open(path, O_RDONLY); struct stat s;
        if (fd < 0 || fstat(fd, &s)) throw runtime_error(string("cannot open ") + path);
        size = s.st_size;
        if (size) { void* p = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0); if (p == MAP_FAILED) throw runtime_error("mmap failed"); data = static_cast<const char*>(p); }
        close(fd);
    }
};

// Space-delimited fields of one line.
struct Fields {
    const char *p, *end;
    bool skip() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\r')) p++; return p < end; }
    char letter() { if (!skip()) throw runtime_error("missing field"); char c = *p++; if (p < end && *p > ' ') throw runtime_error("bad record type"); return c; }
    i64 number() {
        if (!skip()) throw runtime_error("missing field");
        i64 v; auto r = from_chars(p, end, v);
        if (r.ec != errc() || (r.ptr < end && *r.ptr > ' ')) throw runtime_error("bad integer");
        p = r.ptr; return v;
    }
    i32 coordinate() { i64 v = number(); if (v < -Reach || v > Reach) throw runtime_error("coordinate out of range"); return i32(v) + Bias; }
    void done() { if (skip()) throw runtime_error("trailing fields"); }
};

static Input parse(const char* path) {
    Mapped f(path); Input in; size_t line = 0;
    for (const char *p = f.data, *end = p + f.size; p < end;) {
        const char* stop = static_cast<const char*>(memchr(p, '\n', end - p)); if (!stop) stop = end;
        Fields s{p, stop}; p = stop + 1; line++;
        if (!s.skip()) continue;
        try {
            Object o; o.kind = s.letter(); i64 id = s.number();
            if (id < 1 || id > UINT32_MAX) throw runtime_error("id out of range");
            o.id = u32(id);
            if (o.kind == 'P') { for (int a = 0; a < 2; a++) o.lo[a] = o.hi[a] = s.coordinate(); o.lo[2] = o.hi[2] = Bias; }
            else if (o.kind == 'V') {
                for (i32& v : o.lo) v = s.coordinate(); for (i32& v : o.hi) v = s.coordinate();
                for (int a = 0; a < 3; a++) if (o.lo[a] > o.hi[a]) throw runtime_error("inverted box");
            } else if (o.kind == 'L' || o.kind == 'G' || o.kind == 'T') {
                i64 n = s.number(); if (n < 1 || n > INT32_MAX) throw runtime_error("bad vertex count");
                // Polygons repeat the first vertex. A lone vertex becomes a zero-length step.
                bool close = o.kind == 'G' || n == 1; o.count = n + close;
                if (o.kind == 'T') {
                    o.first = in.timed.size();
                    for (i64 i = 0; i < n; i++) { i32 x = s.coordinate(), y = s.coordinate(), t = s.coordinate();
                        if (i && t <= in.timed.back()[2]) throw runtime_error("times must increase");
                        in.timed.push_back({x, y, t}); }
                    if (close) in.timed.push_back(in.timed[o.first]);
                } else {
                    o.first = in.flat.size();
                    for (i64 i = 0; i < n; i++) { i32 x = s.coordinate(), y = s.coordinate(); in.flat.push_back({x, y}); }
                    if (close) in.flat.push_back(in.flat[o.first]);
                }
            } else throw runtime_error("unknown record type");
            s.done(); in.objects.push_back(o);
        } catch (exception& e) { throw runtime_error("line " + to_string(line) + ": " + e.what()); }
    }
    sort(in.objects.begin(), in.objects.end(), [](auto& a, auto& b) { return a.id < b.id; });
    for (size_t i = 1; i < in.objects.size(); i++) if (in.objects[i].id == in.objects[i - 1].id) throw runtime_error("duplicate id " + to_string(in.objects[i].id));
    if (in.objects.size() >= rankMask) throw runtime_error("too many objects");
    return in;
}

static void window(Fields s, i64 q[8]) {
    if (s.letter() != 'Q') throw runtime_error("expected Q");
    for (int i = 0; i < 8; i++) q[i] = s.number();
    s.done();
    for (int i = 0; i < 4; i++) if (q[i] > q[i + 4]) throw runtime_error("inverted window");
}
static void writeAll(int fd, const char* p, size_t n) {
    while (n) { ssize_t k = write(fd, p, n); if (k < 0) { if (errno == EINTR) continue; throw runtime_error("write failed"); } p += k; n -= k; }
}
static void save(const string& path, const vector<u8>& bytes) { // readers never see a partial file
    string tmp = path + ".partial";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644); if (fd < 0) throw runtime_error("cannot write " + tmp);
    try { writeAll(fd, reinterpret_cast<const char*>(bytes.data()), bytes.size()); } catch (...) { close(fd); unlink(tmp.c_str()); throw; }
    if (close(fd) || rename(tmp.c_str(), path.c_str())) { unlink(tmp.c_str()); throw runtime_error("cannot write " + path); }
}
template <class F> static void serve(const u32* ids, size_t n, F search) {
    Ranks hits(n); vector<char> in(1 << 16), out; size_t have = 0; bool eof = false;
    auto answer = [&](const char* p, const char* stop) {
        Fields s{p, stop}; if (!s.skip()) return;
        i64 q[8]; window(s, q); search(q, hits);
        out.resize(hits.size * 11 + 1); char* o = out.data();
        hits.drain([&](u32 r) { o = to_chars(o, o + 10, ids[r]).ptr; *o++ = ' '; });
        if (o > out.data()) o--;
        *o++ = '\n'; writeAll(1, out.data(), o - out.data());
    };
    while (!eof) {
        if (have == in.size()) in.resize(2 * in.size());
        ssize_t k = read(0, in.data() + have, in.size() - have);
        if (k < 0) { if (errno == EINTR) continue; throw runtime_error("read failed"); }
        eof = !k; have += k;
        const char *p = in.data(), *end = p + have;
        while (const char* stop = static_cast<const char*>(memchr(p, '\n', end - p))) { answer(p, stop); p = stop + 1; }
        if (eof && p < end) { answer(p, end); p = end; }
        have = end - p; memmove(in.data(), p, have);
    }
}

using Clock = chrono::steady_clock;
static double since(Clock::time_point t) { return chrono::duration<double>(Clock::now() - t).count(); }

// Engine-only timings. Checks the atlas against the R-tree on every query.
static void bench(const char* objects, const char* queries, Options opt, int rounds) {
    Input in = parse(objects); auto t = Clock::now();
    vector<u8> raw = Builder(in, opt).run(); double built = since(t);
    u8* file = static_cast<u8*>(aligned_alloc(16384, (raw.size() + 16383) & ~size_t(16383))); memcpy(file, raw.data(), raw.size());
    Atlas atlas(file, raw.size()); t = Clock::now(); Plain plain(in); double packed = since(t);
    vector<array<i64, 8>> qs; Mapped f(queries);
    for (const char *p = f.data, *end = p + f.size; p < end;) { const char* s = static_cast<const char*>(memchr(p, '\n', end - p)); if (!s) s = end; qs.emplace_back(); window({p, s}, qs.back().data()); p = s + 1; }
    Ranks a(in.objects.size()), b(in.objects.size()); Stats st; u64 total = 0;
    for (auto& q : qs) {
        atlas.query(q.data(), a, &st); plain.tree(q.data(), b); total += a.size;
        vector<u32> x, y; a.drain([&](u32 r) { x.push_back(r); }); b.drain([&](u32 r) { y.push_back(r); });
        if (x != y) throw runtime_error("atlas and R-tree disagree");
    }
    auto run = [&](const char* name, auto search) {
        vector<double> best(qs.size(), 1e9); u64 sink = 0;
        for (int r = 0; r < rounds; r++) for (size_t i = 0; i < qs.size(); i++) {
            auto s = Clock::now(); search(qs[i].data(), a); a.drain([&](u32 k) { sink += k; });
            best[i] = min(best[i], since(s) * 1e9);
        }
        asm volatile("" : : "r"(sink)); double sum = 0; for (double v : best) sum += v;
        sort(best.begin(), best.end());
        printf("  %-6s p50 %8.0f  p99 %9.0f  mean %9.0f ns\n", name, best[best.size() / 2], best[best.size() * 99 / 100], sum / best.size());
    };
    double n = qs.size();
    printf("cap %d credit %g halo %g: build %.3fs %.1f B/object | hits %.1f nodes %.1f blocks %.1f asked %.2f bulk blocks %.1f single %.2f | R-tree pack %.3fs %.1f B/object + geometry\n",
           opt.cap, opt.credit, opt.halo, built, raw.size() / double(in.objects.size()), total / n, st.nodes / n, st.blocks / n, st.asked / n, st.bulk / n, st.single / n, packed, plain.bytes() / double(in.objects.size()));
    run("atlas", [&](const i64* q, Ranks& r) { atlas.query(q, r); });
    run("rtree", [&](const i64* q, Ranks& r) { plain.tree(q, r); });
    if (getenv("SCAN")) run("scan", [&](const i64* q, Ranks& r) { plain.scan(q, r); });
    free(file);
}

int main(int argc, char** argv) try {
    string mode = argc > 1 ? argv[1] : "";
    auto options = [&](int i) { // experiment knobs: cap credit halo
        Options o; double v[3] = {double(o.cap), o.credit, o.halo};
        for (int k = 0; k < 3 && i + k < argc; k++) { char* e; v[k] = strtod(argv[i + k], &e); if (*e || e == argv[i + k]) throw runtime_error("bad options"); }
        o.cap = int(v[0]); o.credit = v[1]; o.halo = v[2];
        if (o.cap < 1 || !(o.credit > 0) || !(o.halo >= 0 && o.halo <= 1)) throw runtime_error("bad options");
        return o;
    };
    if (mode == "build" && argc >= 4) save(argv[3], Builder(parse(argv[2]), options(4)).run());
    else if (mode == "query" && argc == 3) {
        Mapped f(argv[2]); Atlas atlas(f.data, f.size);
        serve(atlas.ids, atlas.objects, [&](const i64* q, Ranks& r) { atlas.query(q, r); });
    } else if (mode == "scan" && argc == 3) { // exhaustive control, reads the ASCII input
        Input in = parse(argv[2]); Plain plain(in); vector<u32> ids; for (auto& o : in.objects) ids.push_back(o.id);
        serve(ids.data(), ids.size(), [&](const i64* q, Ranks& r) { plain.scan(q, r); });
    } else if (mode == "bench" && argc >= 4) bench(argv[2], argv[3], options(4), getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 5);
    else { fprintf(stderr, "usage: run build INPUT INDEX | query INDEX | scan INPUT | bench INPUT QUERIES [cap credit halo]\n"); return 2; }
} catch (exception& e) { fprintf(stderr, "region-opus: %s\n", e.what()); return 1; }
