// GeoTrie2 wildcard-opus. No cells, no tree, no curve bounds: the places
// themselves form an exact spherical Delaunay graph and searches walk it.
#include "codec.hpp"
#include "delaunay.hpp"
#include <atomic>
#include <chrono>
#include <charconv>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fcntl.h>
#include <mutex>
#include <queue>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

using std::string;
using std::string_view;
using std::vector;
static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__);

[[noreturn]] void fail(const string &s) { throw std::runtime_error(s); }

// ---------------------------------------------------------------- geometry

constexpr double RAD = M_PI / 180;
constexpr u32 SCAN = 32;       // at most this many matches: just look at them
constexpr u32 GROUP = 8;       // nodes per adjacency offset
constexpr u32 SIGNPOST = 32;   // nodes per starting hint

P project(double lat, double lon) {
    double r = std::tan((90 + lat) * RAD / 2), x = r * std::cos(lon * RAD), y = r * std::sin(lon * RAD);
    auto tidy = [](double v) { return std::fabs(v) < 1e-30 ? 0. : v; };  // also folds -0
    return {tidy(x), tidy(y)};
}

// Locality only: it lays out memory and suggests where to start walking.
// No bound or answer ever depends on it.
u64 layout_key(P p) {
    double q = p.x * p.x + p.y * p.y, z = (q - 1) / (q + 1);
    auto grid = [](double v) { return u32(std::clamp(v, 0., 1.) * 4294967295.); };
    u32 x = grid(std::atan2(p.y, p.x) / (2 * M_PI) + .5), y = grid((z + 1) / 2);
    u64 d = 0;
    for (int i = 31; i >= 0; i--) {  // Hilbert
        u32 a = x >> i & 1, b = y >> i & 1;
        d = d << 2 | ((3 * a) ^ b);
        if (!b) {
            if (a) x = ~x, y = ~y;
            std::swap(x, y);
        }
    }
    return d;
}

// The judge's metric, operation for operation, so near-ties agree with it.
double judged(double a, double b, double x, double y) {
    auto mod = [](double v) { v = std::fmod(v, 360.); return v < 0 ? v + 360 : v; };
    if (a == x && (std::fabs(a) == 90 || mod(b - y) == 0)) return 0;
    if (std::fabs(a) == 90 || std::fabs(x) == 90) return 6371000 * (std::fabs(a - x) * RAD);
    double d = (mod(y - b + 180) - 180) * RAD, p = a * RAD, q = x * RAD;
    double h = std::pow(std::sin((p - q) / 2), 2.) + std::cos(p) * std::cos(q) * std::pow(std::sin(d / 2), 2.);
    return 12742000 * std::asin(std::sqrt(std::min(1., h)));
}

struct Origin {
    double lat, lon, cosine;
    // Haversine sin^2(d/2). Absolute error stays below slack().
    double to(double x, double y) const {
        double s = std::sin((x - lat) * (RAD / 2)), t = std::sin((y - lon) * (RAD / 2));
        return s * s + cosine * std::cos(x * RAD) * t * t;
    }
};
// Covers site snapping, both metrics' rounding, and the radius conversion.
double widen(double h) { return h + 2e-14 * std::sqrt(h) + 4e-28; }

// ---------------------------------------------------------------- file

struct Header {
    char magic[8];
    u64 bytes, count, plain;  // plain = records away from the north pole
    u32 id_bytes, coord_bytes, tokens, pad;
    u64 coords, ids, tokens_at, names, names_bytes, everything;
};
struct TokenEntry { u64 name, length, count, blob; };
// Graph blob: GraphHeader, map, offsets, signposts, pole neighbours, links.
struct GraphHeader { u64 count, plain, map, offsets, posts, pole, pole_count, links, links_bytes; };
constexpr char MAGIC[9] = "NOCELLS1";

void varint(string &out, u32 v) {
    while (v >= 128) out += char(v | 128), v >>= 7;
    out += char(v);
}
inline u32 varint(const uint8_t *&p) {
    u32 v = *p++;
    if (v < 128) return v;
    v &= 127;
    for (int s = 7;; s += 7) {
        u32 b = *p++;
        v |= (b & 127) << s;
        if (b < 128) return v;
    }
}

// ---------------------------------------------------------------- build

struct Row { u64 id; double lat, lon; P p; u64 key; u32 token; bool pole; };

template <class T> void put(string &out, const vector<T> &v) {
    out.append(reinterpret_cast<const char *>(v.data()), v.size() * sizeof(T));
    out.resize((out.size() + 7) & ~size_t(7));
}

string weave(const vector<Row> &rows, const vector<u32> *subset) {
    u32 n = subset ? subset->size() : rows.size();
    auto row = [&](u32 i) -> const Row & { return rows[subset ? (*subset)[i] : i]; };
    GraphHeader g{};
    g.count = n;
    string out(sizeof g, 0);
    if (subset) g.map = out.size(), put(out, *subset);
    u32 plain = n;
    while (plain && row(plain - 1).pole) plain--;
    g.plain = plain;
    if (n > SCAN) {
        vector<P> sites;
        vector<u32> node;  // site -> its first record
        for (u32 i = 0; i < plain; i++) {
            P p = row(i).p;
            if (sites.empty() || sites.back().x != p.x || sites.back().y != p.y) sites.push_back(p), node.push_back(i);
        }
        Delaunay d(sites);
        u32 S = sites.size();
        vector<u32> offsets, pole;
        vector<u64> posts;
        string links, one;
        for (u32 i = 0, s = 0; i < plain; i++) {
            if (i % GROUP == 0) {
                if (links.size() > UINT32_MAX) fail("graph exceeds 4 GiB of links");
                offsets.push_back(links.size());
            }
            if (i % SIGNPOST == 0) posts.push_back(row(i).key);
            if (s == S || node[s] != i) { links += '\0'; continue; }  // shares the previous site
            one.clear();
            for (u32 e = d.offset[s]; e < d.offset[s + 1]; e++) {
                // Zigzag distance in the file. Zero would mean itself, so it names the pole.
                int64_t delta = d.to[e] == S ? 0 : int64_t(node[d.to[e]]) - i;
                varint(one, delta < 0 ? u32(-delta) * 2 - 1 : u32(delta) * 2);
            }
            varint(links, one.size());
            links += one;
            s++;
        }
        for (u32 e = d.offset[S]; e < d.offset[S + 1]; e++) pole.push_back(node[d.to[e]]);
        g.offsets = out.size(), put(out, offsets);
        g.posts = out.size(), put(out, posts);
        g.pole = out.size(), g.pole_count = pole.size(), put(out, pole);
        g.links = out.size(), g.links_bytes = links.size();
        out += links;
        out.resize((out.size() + 7) & ~size_t(7));
    }
    memcpy(out.data(), &g, sizeof g);
    return out;
}

void check_place(double lat, double lon) {
    if (!(lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180)) fail("coordinate out of range");
}

// Splits on tabs. Numbers go through strtod, which rounds correctly.
struct Fields {
    vector<string> f;
    explicit Fields(const string &line) {
        size_t a = 0;
        for (;;) {
            size_t b = line.find('\t', a);
            f.push_back(line.substr(a, b == string::npos ? b : b - a));
            if (b == string::npos) break;
            a = b + 1;
        }
    }
    double num(size_t i) const {
        char *end;
        double v = std::strtod(f[i].c_str(), &end);
        if (f[i].empty() || *end || std::isnan(v)) fail("bad number: " + f[i]);
        return v;
    }
    u64 integer(size_t i) const {
        u64 v = 0;
        auto &s = f[i];
        auto r = std::from_chars(s.data(), s.data() + s.size(), v);
        if (r.ec != std::errc() || r.ptr != s.data() + s.size()) fail("bad integer: " + s);
        return v;
    }
};

bool read_line(FILE *f, string &out) {
    out.clear();
    char buf[4096];
    while (fgets(buf, sizeof buf, f)) {
        out += buf;
        if (out.back() == '\n') { out.pop_back(); return true; }
    }
    return !out.empty();
}

void build(const char *input, const char *output) {
    FILE *f = fopen(input, "r");
    if (!f) fail(string("cannot read ") + input);
    vector<Row> rows;
    vector<string> names;
    vector<u32> name_of;
    vector<std::pair<string, u32>> sorted_names;
    {
        // Token interning through a flat hash.
        vector<u32> table(1024, 0);
        string line;
        while (read_line(f, line)) {
            if (line.empty()) continue;
            Fields x(line);
            if (x.f.size() != 4 || x.f[3].empty()) fail("expected id, latitude, longitude, token");
            Row r{};
            r.id = x.integer(0);
            r.lat = x.num(1), r.lon = x.num(2);
            check_place(r.lat, r.lon);
            if (r.lon == 180) r.lon = -180;
            r.pole = r.lat == 90;
            r.p = r.pole ? P{} : project(r.lat, r.lon);
            r.key = r.pole ? ~0ull : layout_key(r.p);
            if (names.size() * 2 >= table.size()) {
                vector<u32> bigger(table.size() * 2, 0);
                for (u32 t = 0; t < names.size(); t++) {
                    size_t h = std::hash<string>()(names[t]) & (bigger.size() - 1);
                    while (bigger[h]) h = (h + 1) & (bigger.size() - 1);
                    bigger[h] = t + 1;
                }
                table.swap(bigger);
            }
            size_t h = std::hash<string>()(x.f[3]) & (table.size() - 1);
            while (table[h] && names[table[h] - 1] != x.f[3]) h = (h + 1) & (table.size() - 1);
            if (!table[h]) names.push_back(x.f[3]), table[h] = names.size();
            r.token = table[h] - 1;
            rows.push_back(r);
        }
        fclose(f);
    }
    if (rows.size() >= UINT32_MAX / 4) fail("too many records for 32-bit ranks");
    std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
        if (a.pole != b.pole) return b.pole;
        if (a.key != b.key) return a.key < b.key;
        if (a.p.x != b.p.x) return a.p.x < b.p.x;
        if (a.p.y != b.p.y) return a.p.y < b.p.y;
        return a.id < b.id;
    });
    vector<u32> alphabetical(names.size());
    std::iota(alphabetical.begin(), alphabetical.end(), 0);
    std::sort(alphabetical.begin(), alphabetical.end(), [&](u32 a, u32 b) { return names[a] < names[b]; });
    vector<vector<u32>> posting(names.size());
    for (u32 i = 0; i < rows.size(); i++) posting[rows[i].token].push_back(i);

    // One graph for every token and one for all places, built in parallel.
    vector<string> blobs(names.size() + 1);
    std::atomic<size_t> next{0};
    std::exception_ptr error;
    std::mutex lock;
    auto work = [&] {
        try {
            for (size_t i; (i = next++) < blobs.size();) {
                if (!i) blobs[0] = weave(rows, nullptr);
                else if (posting[i - 1].size() < rows.size()) blobs[i] = weave(rows, &posting[i - 1]);
            }
        } catch (...) { std::lock_guard<std::mutex> hold(lock); error = std::current_exception(); }
    };
    vector<std::thread> pool;
    unsigned workers = std::min<size_t>({4, std::max(1u, std::thread::hardware_concurrency()), blobs.size()});
    for (unsigned i = 1; i < workers; i++) pool.emplace_back(work);
    work();
    for (auto &t : pool) t.join();
    if (error) std::rethrow_exception(error);

    Header h{};
    memcpy(h.magic, MAGIC, 8);
    h.count = rows.size();
    h.plain = std::count_if(rows.begin(), rows.end(), [](auto &r) { return !r.pole; });
    h.tokens = names.size();
    u64 biggest = 0;
    bool decimal = true;  // every coordinate is exactly some integer / 1e7
    for (auto &r : rows) {
        biggest = std::max(biggest, r.id);
        for (double v : {r.lat, r.lon}) decimal &= std::nearbyint(v * 1e7) / 1e7 == v && !(v == 0 && std::signbit(v));
    }
    h.id_bytes = biggest > UINT32_MAX ? 8 : 4;
    h.coord_bytes = decimal ? 4 : 8;

    string temporary = string(output) + ".tmp." + std::to_string(getpid());
    FILE *o = fopen(temporary.c_str(), "wb");
    if (!o) fail(string("cannot write ") + temporary);
    try {
        u64 at = 0;
        auto write = [&](const void *p, size_t n) {
            if (n && fwrite(p, 1, n, o) != n) fail("write failed");
            at += n;
        };
        auto pad = [&] { u64 z = 0; write(&z, -at & 7); };
        write(&h, sizeof h);
        h.coords = at;
        for (auto &r : rows) {
            if (decimal) {
                int32_t c[2] = {int32_t(std::nearbyint(r.lat * 1e7)), int32_t(std::nearbyint(r.lon * 1e7))};
                write(c, sizeof c);
            } else write(&r.lat, 8), write(&r.lon, 8);
        }
        h.ids = at;
        for (auto &r : rows) write(&r.id, h.id_bytes);
        pad();
        h.everything = at;
        write(blobs[0].data(), blobs[0].size());
        vector<TokenEntry> entries;
        u64 name_at = 0;
        for (u32 t : alphabetical) {
            bool all = posting[t].size() == rows.size();
            entries.push_back({name_at, names[t].size(), posting[t].size(), all ? h.everything : at});
            name_at += names[t].size();
            if (!all) write(blobs[t + 1].data(), blobs[t + 1].size());
        }
        h.tokens_at = at;
        write(entries.data(), entries.size() * sizeof(TokenEntry));
        h.names = at;
        h.names_bytes = name_at;
        for (u32 t : alphabetical) write(names[t].data(), names[t].size());
        pad();
        h.bytes = at;
        rewind(o);
        write(&h, sizeof h);
        if (fclose(o)) { o = nullptr; fail("write failed"); }
        o = nullptr;
        if (rename(temporary.c_str(), output)) fail(string("cannot replace ") + output);
    } catch (...) {
        if (o) fclose(o);
        unlink(temporary.c_str());
        throw;
    }
}

// ---------------------------------------------------------------- query

struct Hit { double d; u64 id; bool operator<(const Hit &o) const { return d != o.d ? d < o.d : id < o.id; } };

class Reader {
    const char *base;
    size_t size;
    const Header *h;

    template <class T> const T *at(u64 off, u64 n) const {
        if (off % alignof(T) || off > size || n > (size - off) / sizeof(T)) fail("corrupt index");
        return reinterpret_cast<const T *>(base + off);
    }

    struct Graph {
        const GraphHeader *g;
        const u32 *map, *offsets, *pole;
        const u64 *posts;
        const uint8_t *links;
        u32 rank(u32 i) const { return map ? map[i] : i; }
    };
    Graph graph(u64 blob) const {
        const char *save = base + blob;
        auto *g = at<GraphHeader>(blob, 1);
        Graph r{g, nullptr, nullptr, nullptr, nullptr, nullptr};
        auto part = [&](u64 off) { return u64(save - base) + off; };
        if (g->map) r.map = at<u32>(part(g->map), g->count);
        if (g->links) {
            r.offsets = at<u32>(part(g->offsets), (g->plain + GROUP - 1) / GROUP);
            r.posts = at<u64>(part(g->posts), (g->plain + SIGNPOST - 1) / SIGNPOST);
            r.pole = at<u32>(part(g->pole), g->pole_count);
            r.links = at<uint8_t>(part(g->links), g->links_bytes);
        }
        return r;
    }
    void place(u32 r, double &lat, double &lon) const {
        if (h->coord_bytes == 8) {
            auto *c = reinterpret_cast<const double *>(base + h->coords) + size_t(r) * 2;
            lat = c[0], lon = c[1];
        } else {
            auto *c = reinterpret_cast<const int32_t *>(base + h->coords) + size_t(r) * 2;
            lat = c[0] / 1e7, lon = c[1] / 1e7;
        }
    }
    u64 id(u32 r) const {
        if (h->id_bytes == 8) return reinterpret_cast<const u64 *>(base + h->ids)[r];
        return reinterpret_cast<const u32 *>(base + h->ids)[r];
    }

    // Reused between queries. seen is one bit per node, undone after each use.
    vector<u64> seen;
    vector<u32> touched, frontier;
    using Item = std::pair<double, u32>;
    vector<Item> heap;

    bool first(u32 i) {
        u64 bit = 1ull << (i & 63), &w = seen[i >> 6];
        if (w & bit) return false;
        w |= bit;
        touched.push_back(i);
        return true;
    }
    void forget() {
        for (u32 i : touched) seen[i >> 6] = 0;
        touched.clear();
    }
    // Calls f(node) for each Delaunay neighbour. The pole is node g.plain.
    template <class F> void neighbours(const Graph &g, u32 i, F f) {
        if (i == g.g->plain) {
            for (u32 e = 0; e < g.g->pole_count; e++) f(g.pole[e]);
            return;
        }
        const uint8_t *p = g.links + g.offsets[i / GROUP];
        for (u32 skip = i % GROUP; skip--;) { u32 n = varint(p); p += n; }
        u32 n = varint(p);
        for (const uint8_t *end = p + n; p < end;) {
            u32 z = varint(p);
            f(z ? (z & 1 ? i - (z + 1) / 2 : i + z / 2) : u32(g.g->plain));
        }
    }
    double measure(const Graph &g, u32 i, const Origin &q) {
        evaluated++;
        if (i == g.g->plain) return q.to(90, 0);
        double x, y;
        place(g.rank(i), x, y);
        return q.to(x, y);
    }
    // Every record at a node: the leader and any records that share its site.
    template <class F> void records(const Graph &g, u32 i, F f) {
        if (i == g.g->plain) {
            for (u32 j = i; j < g.g->count; j++) f(g.rank(j));
            return;
        }
        f(g.rank(i));
        const uint8_t *p = g.links + g.offsets[i / GROUP];
        for (u32 skip = i % GROUP; skip--;) { u32 n = varint(p); p += n; }
        u32 n = varint(p);
        p += n;
        for (u32 j = i + 1; j < g.g->plain && !*p; j++, p++) f(g.rank(j));
    }
    u32 leader(const Graph &g, u32 i) {
        for (;; i--) {
            const uint8_t *p = g.links + g.offsets[i / GROUP];
            for (u32 skip = i % GROUP; skip--;) { u32 n = varint(p); p += n; }
            if (*p) return i;
        }
    }

    // Walk downhill to the nearest site. Where rounding cannot separate
    // candidates, flood the whole ambiguous disc instead of trusting it.
    Item nearest(const Graph &g, const Origin &q) {
        u32 at = g.g->plain;
        if (g.g->plain) {
            at = 0;
            if (!cold) {
                u64 key = layout_key(project(q.lat, q.lon));
                u64 n = (g.g->plain + SIGNPOST - 1) / SIGNPOST;
                u64 i = std::upper_bound(g.posts, g.posts + n, key) - g.posts;
                at = std::min(g.g->plain - 1, (i ? i - 1 : 0) * SIGNPOST + SIGNPOST / 2);
            }
            at = leader(g, at);
        }
        Item best{measure(g, at, q), at};
        for (;;) {
            Item next = best;
            bool vague = false;
            neighbours(g, best.second, [&](u32 j) {
                double d = measure(g, j, q);
                if (d < next.first) next = {d, j};
                if (d >= best.first && d <= widen(best.first)) vague = true;
            });
            steps++;
            if (next.first < best.first) { best = next; continue; }
            if (!vague) return best;
            first(best.second);
            frontier.assign(1, best.second);
            double limit = widen(best.first);
            Item found = best;
            while (!frontier.empty() && found.second == best.second) {
                u32 i = frontier.back();
                frontier.pop_back();
                neighbours(g, i, [&](u32 j) {
                    if (!first(j)) return;
                    double d = measure(g, j, q);
                    if (d < found.first) found = {d, j};
                    if (d <= limit) frontier.push_back(j);
                });
            }
            forget();
            if (found.second == best.second) return best;
            best = found;
        }
    }

  public:
    u64 evaluated = 0, steps = 0;
    bool cold = getenv("GEOTRIE_COLD") != nullptr;  // ablation: ignore signposts, start at node 0
    bool scan = getenv("GEOTRIE_SCAN") != nullptr;  // baseline: measure every match
    vector<Hit> hits;

    explicit Reader(const char *path) {
        int fd = open(path, O_RDONLY);
        struct stat s;
        if (fd < 0 || fstat(fd, &s)) fail(string("cannot open ") + path);
        size = s.st_size;
        if (size < sizeof(Header)) fail("not an index");
        base = static_cast<const char *>(mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0));
        close(fd);
        if (base == MAP_FAILED) fail("mmap failed");
        h = at<Header>(0, 1);
        if (memcmp(h->magic, MAGIC, 8) || h->bytes != size) fail("not a complete NOCELLS1 index");
        if ((h->id_bytes != 4 && h->id_bytes != 8) || (h->coord_bytes != 4 && h->coord_bytes != 8)) fail("corrupt index");
        at<char>(h->coords, h->count * 2 * h->coord_bytes);
        at<char>(h->ids, h->count * h->id_bytes);
        at<TokenEntry>(h->tokens_at, h->tokens);
        at<char>(h->names, h->names_bytes);
        seen.resize(h->count / 64 + 1);
    }
    const Header &header() const { return *h; }

    void query(double lat, double lon, u64 k, double radius, string_view token) {
        hits.clear();
        if (lon == 180) lon = -180;
        u64 blob = h->everything;
        if (token != "-") {
            auto *e = at<TokenEntry>(h->tokens_at, h->tokens), *end = e + h->tokens;
            auto name = [&](const TokenEntry &t) { return string_view(at<char>(h->names + t.name, t.length), t.length); };
            e = std::lower_bound(e, end, token, [&](const TokenEntry &t, string_view v) { return name(t) < v; });
            if (e == end || name(*e) != token) return;
            blob = e->blob;
        }
        Graph g = graph(blob);
        u64 n = g.g->count;
        bool unlimited = radius < 0;
        auto accept = [&](u32 r) {
            double x, y;
            place(r, x, y);
            double d = judged(lat, lon, x, y);
            if (unlimited || d <= radius) hits.push_back({d, id(r)});
        };
        auto finish = [&] {
            if (k && k < hits.size()) {
                std::nth_element(hits.begin(), hits.begin() + k, hits.end());
                hits.resize(k);
            }
            std::sort(hits.begin(), hits.end());
        };
        if (scan || !g.links || (unlimited && (!k || k >= n))) {
            evaluated += n;
            for (u32 i = 0; i < n; i++) accept(g.rank(i));
            return finish();
        }
        Origin q{lat, lon, std::cos(lat * RAD)};
        double limit = INFINITY;
        if (!unlimited) {
            double s = radius >= M_PI * 6371000 ? 1 : std::sin(radius / 12742000);
            limit = widen(s * s);
        }
        Item start = nearest(g, q);
        if (start.first > limit) return;
        first(start.second);
        if (!k || k >= n) {
            // Sites in a disc induce a connected Delaunay subgraph: flood it.
            frontier.assign(1, start.second);
            while (!frontier.empty()) {
                u32 i = frontier.back();
                frontier.pop_back();
                records(g, i, accept);
                neighbours(g, i, [&](u32 j) { if (first(j) && measure(g, j, q) <= limit) frontier.push_back(j); });
            }
        } else {
            // The next nearest site always touches one already reached.
            auto later = std::greater<Item>();
            heap.assign(1, start);
            u64 got = 0;
            double worst = 0;
            while (!heap.empty() && heap.front().first <= limit) {
                std::pop_heap(heap.begin(), heap.end(), later);
                Item i = heap.back();
                heap.pop_back();
                worst = std::max(worst, i.first);
                records(g, i.second, [&](u32 r) { accept(r); got++; });
                // got records lie within worst, so nothing past it can matter.
                if (got >= k) limit = std::min(limit, widen(worst));
                neighbours(g, i.second, [&](u32 j) {
                    if (!first(j)) return;
                    double d = measure(g, j, q);
                    if (d <= limit) heap.push_back({d, j}), std::push_heap(heap.begin(), heap.end(), later);
                });
            }
        }
        forget();
        finish();
    }

    // Independent structural check: symmetric links, planar edge count, connected.
    void audit() {
        auto *e = at<TokenEntry>(h->tokens_at, h->tokens);
        vector<u64> blobs{h->everything};
        for (u32 t = 0; t < h->tokens; t++) if (e[t].blob != h->everything) blobs.push_back(e[t].blob);
        u64 graphs = 0, nodes = 0, links = 0;
        for (u64 b : blobs) {
            Graph g = graph(b);
            if (!g.links) continue;
            vector<std::pair<u32, u32>> edges;
            u64 sites = 1;
            auto from = [&](u32 i) { neighbours(g, i, [&](u32 j) { edges.push_back({i, j}); }); };
            for (u32 i = 0; i < g.g->plain; i++) if (leader(g, i) == i) sites++, from(i);
            from(g.g->plain);
            std::sort(edges.begin(), edges.end());
            for (auto [x, y] : edges) if (x == y || !std::binary_search(edges.begin(), edges.end(), std::pair(y, x))) fail("asymmetric link");
            if (std::adjacent_find(edges.begin(), edges.end()) != edges.end()) fail("repeated link");
            // A sphere triangulation has 6V-12 directed links, a flat polygon 2V.
            if (sites > 3 && edges.size() != 6 * sites - 12 && edges.size() != 2 * sites) fail("not a triangulation");
            u64 reached = 1;
            first(g.g->plain);
            frontier.assign(1, g.g->plain);
            while (!frontier.empty()) {
                u32 i = frontier.back();
                frontier.pop_back();
                neighbours(g, i, [&](u32 j) { if (first(j)) reached++, frontier.push_back(j); });
            }
            forget();
            if (reached != sites) fail("disconnected graph");
            graphs++, nodes += sites, links += edges.size();
        }
        printf("graphs %" PRIu64 " sites %" PRIu64 " links %" PRIu64 "\n", graphs, nodes, links);
    }
    void stats() const {
        auto *e = at<TokenEntry>(h->tokens_at, h->tokens);
        auto links = [&](u64 b) { return graph(b).g->links_bytes; };
        u64 token_links = 0;
        for (u32 t = 0; t < h->tokens; t++) if (e[t].blob != h->everything) token_links += links(e[t].blob);
        printf("records %" PRIu64 " file %zu coords %" PRIu64 " ids %" PRIu64 " links_all %" PRIu64 " links_token %" PRIu64 "\n",
               h->count, size, h->count * 2 * h->coord_bytes, h->count * h->id_bytes, links(h->everything), token_links);
    }
};

struct Request { double lat, lon, radius; u64 k; string token; };
Request parse(const string &line) {
    Fields x(line);
    if (x.f.size() != 5) fail("expected latitude, longitude, k, radius, token");
    Request r{x.num(0), x.num(1), x.num(3), x.integer(2), x.f[4]};
    check_place(r.lat, r.lon);
    return r;
}

double now() { return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

int main(int argc, char **argv) try {
    string cmd = argc > 1 ? argv[1] : "", line;
    if (cmd == "build" && argc == 4) {
        build(argv[2], argv[3]);
    } else if (cmd == "query" && argc == 3) {
        Reader index(argv[2]);
        string out;
        while (read_line(stdin, line)) {
            Request r = parse(line);
            index.query(r.lat, r.lon, r.k, r.radius, r.token);
            out.clear();
            char digits[24];
            for (auto &hit : index.hits) {
                if (!out.empty()) out += ' ';
                out.append(digits, std::to_chars(digits, digits + 24, hit.id).ptr);
            }
            out += '\n';
            if (fwrite(out.data(), 1, out.size(), stdout) != out.size() || fflush(stdout)) fail("write failed");
        }
    } else if (cmd == "encode" && argc == 2) {
        codec::Book book;
        while (read_line(stdin, line)) {
            Fields x(line);
            if (x.f.size() != 3) fail("expected latitude, longitude, error");
            double lat = x.num(0), lon = x.num(1);
            check_place(lat, lon);
            puts(book.encode(lat, lon, x.num(2)).c_str());
        }
    } else if (cmd == "decode" && argc == 2) {
        codec::Book book;
        double lat, lon;
        while (read_line(stdin, line)) {
            book.decode(line, lat, lon);
            printf("%.17g\t%.17g\n", lat, lon);
        }
    } else if (cmd == "bench" && argc == 3) {
        // In-process kernel time per request on stdin: microseconds, metric evaluations, walk steps, results.
        double t0 = now();
        Reader index(argv[2]);
        fprintf(stderr, "open_us %.1f\n", now() - t0);
        vector<Request> all;
        while (read_line(stdin, line)) all.push_back(parse(line));
        for (auto &r : all) {
            index.evaluated = index.steps = 0;
            double t = now();
            index.query(r.lat, r.lon, r.k, r.radius, r.token);
            printf("%.3f\t%" PRIu64 "\t%" PRIu64 "\t%zu\n", now() - t, index.evaluated, index.steps, index.hits.size());
        }
    } else if (cmd == "audit" && argc == 3) {
        Reader(argv[2]).audit();
    } else if (cmd == "stats" && argc == 3) {
        Reader(argv[2]).stats();
    } else if (cmd == "codebook" && argc == 2) {
        double t = now();
        codec::Book book(false);
        printf("table_bytes %zu strips %zu setup_us %.0f\n", codec::table_bytes, book.strip_count(), now() - t);
        for (auto &s : book.shelves) {
            u64 size = 94, start = 0;
            int length = 1;
            while (s.begin >= start + size) start += size, size *= 94, length++;
            printf("chars %d level %d tier %d codes %" PRIu64 " share %.4f\n", length, s.level, s.tier, s.end - s.begin, double(s.end - s.begin) / double(size));
        }
    } else if (cmd == "predicate" && argc == 2) {
        // Eight doubles per line: signs of orient(a,b,c), incircle(a,b,c,d), and both exact paths.
        auto sgn = [](double v) { return (v > 0) - (v < 0); };
        while (read_line(stdin, line)) {
            Fields x(line);
            P p[4];
            for (int i = 0; i < 4; i++) p[i] = {x.num(i * 2), x.num(i * 2 + 1)};
            printf("%d\t%d\t%d\t%d\n", sgn(exact::orient(p[0], p[1], p[2])), sgn(exact::incircle(p[0], p[1], p[2], p[3])),
                   sgn(exact::orient_exact(p[0], p[1], p[2])), sgn(exact::incircle_exact(p[0], p[1], p[2], p[3])));
        }
    } else {
        fprintf(stderr, "usage: run build POINTS INDEX | query INDEX | encode | decode\n"
                        "       run bench INDEX | audit INDEX | stats INDEX | codebook | predicate\n");
        return 2;
    }
    return 0;
} catch (const std::exception &e) {
    fflush(stdout);
    fprintf(stderr, "wildcard-opus: %s\n", e.what());
    return 1;
}
