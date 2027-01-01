// Reads an OpenStreetMap .osm.pbf extract and writes two point sets as text:
//   PREFIX-places.tsv   named places: latitude, longitude, labels. A place mapped as
//                       an area sits at the mean of its outline's corners.
//   PREFIX-streets.tsv  every vertex of every street or path, once, with the class
//                       and name of the first way through it
// Usage: osm IN.osm.pbf PREFIX      Format: wiki.openstreetmap.org/wiki/PBF_Format
#include <zlib.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
using std::string; using std::string_view; using std::vector; using u64 = uint64_t; using i64 = int64_t;
struct Wire { // protocol buffer fields, bounds checked
    const uint8_t *p, *end; uint32_t field = 0, type = 0; u64 value = 0; string_view bytes;
    Wire(string_view s) : p(reinterpret_cast<const uint8_t*>(s.data())), end(p + s.size()) {}
    u64 varint() { u64 v = 0; for (int s = 0; s < 64; s += 7) { if (p == end) throw std::runtime_error("truncated"); uint8_t b = *p++; v |= u64(b & 127) << s; if (b < 128) return v; } throw std::runtime_error("bad varint"); }
    i64 zigzag() { u64 v = varint(); return i64(v >> 1) ^ -i64(v & 1); }
    bool more() const { return p < end; }
    void skip(size_t n) { if (n > size_t(end - p)) throw std::runtime_error("truncated"); p += n; }
    bool next() {
        if (p == end) return false; u64 k = varint(); field = uint32_t(k >> 3); type = k & 7; const uint8_t* at;
        switch (type) { case 0: value = varint(); break; case 1: skip(8); break; case 5: skip(4); break; case 2: { size_t n = varint(); at = p; skip(n); bytes = {reinterpret_cast<const char*>(at), n}; break; } default: throw std::runtime_error("bad field"); }
        return true;
    }
};
struct Spot { i64 id; double lat, lon; }; struct Way { string cls, name, labels; vector<i64> refs; };
static vector<Spot> nodes; static vector<Way> ways; static FILE* places; static size_t placeCount;
struct Tags { string cls, name, labels; }; // labels: comma separated, empty unless a named place
struct Collect {
    Tags t; bool place = false;
    static string clean(string_view s) { size_t n = std::min<size_t>(s.size(), 60); while (n && n < s.size() && (uint8_t(s[n]) & 0xC0) == 0x80) n--; // whole characters
        string o(s.substr(0, n)); for (char& c : o) if (uint8_t(c) < 32 || c == ',') c = ' '; return o; }
    void put(string_view k, string_view v) { string c = clean(v); if (!c.empty() && v != "yes" && v != "no") t.labels += (t.labels.empty() ? "" : ",") + string(k) + "=" + c; }
    void add(string_view k, string_view v) {
        if (k == "highway") t.cls = clean(v); else if (k == "name") t.name = clean(v);
        else if (k == "amenity" || k == "shop" || k == "tourism" || k == "leisure" || k == "office" || k == "healthcare" || k == "craft" || k == "historic") { place = true; put(k, v); }
        else if (k == "brand" || k == "cuisine") put(k, v);
    }
    Tags done() { if (!place || t.name.empty()) t.labels.clear(); return std::move(t); }
};
static void writePlace(double lat, double lon, const string& labels) { fprintf(places, "%.7f\t%.7f\t%s\n", lat, lon, labels.c_str()); placeCount++; }
static void block(string_view data) {
    vector<string_view> text, groups; i64 grain = 100, lat0 = 0, lon0 = 0;
    for (Wire w(data); w.next();) switch (w.field) { case 1: for (Wire s(w.bytes); s.next();) if (s.field == 1) text.push_back(s.bytes); break; case 2: groups.push_back(w.bytes); break; case 17: grain = i64(w.value); break; case 19: lat0 = i64(w.value); break; case 20: lon0 = i64(w.value); break; }
    auto deg = [&](i64 v, i64 base) { return 1e-9 * double(base + grain * v); };
    for (auto g : groups) for (Wire w(g); w.next();) {
        if (w.field == 2) { // dense nodes: deltas in parallel arrays
            string_view id, la, lo, kv; for (Wire d(w.bytes); d.next();) (d.field == 1 ? id : d.field == 8 ? la : d.field == 9 ? lo : d.field == 10 ? kv : data) = d.bytes;
            Wire a(id), b(la), c(lo), k(kv); i64 i = 0, x = 0, y = 0;
            while (a.more()) { i += a.zigzag(); x += b.zigzag(); y += c.zigzag(); Spot s{i, deg(x, lat0), deg(y, lon0)}; nodes.push_back(s);
                Collect t; while (k.more()) { u64 key = k.varint(); if (!key) break; u64 v = k.varint(); t.add(text.at(key), text.at(v)); }
                if (auto d = t.done(); !d.labels.empty()) writePlace(s.lat, s.lon, d.labels); }
        } else if (w.field == 3) {
            vector<u64> keys, vals; Way y; for (Wire d(w.bytes); d.next();) { if (d.field == 2) for (Wire l(d.bytes); l.more();) keys.push_back(l.varint()); if (d.field == 3) for (Wire l(d.bytes); l.more();) vals.push_back(l.varint()); if (d.field == 8) { i64 r = 0; for (Wire l(d.bytes); l.more();) y.refs.push_back(r += l.zigzag()); } }
            Collect t; for (size_t i = 0; i < std::min(keys.size(), vals.size()); i++) t.add(text.at(keys[i]), text.at(vals[i]));
            auto d = t.done(); if ((d.cls.empty() && d.labels.empty()) || y.refs.empty()) continue; y.cls = d.cls; y.name = d.name; y.labels = d.labels; ways.push_back(std::move(y));
        } else if (w.field == 1) throw std::runtime_error("plain nodes are not supported");
    }
}
int main(int c, char** v) {
    if (c != 3) { fprintf(stderr, "usage: osm IN.osm.pbf PREFIX\n"); return 2; }
    std::ifstream in(v[1], std::ios::binary); string prefix = v[2]; places = fopen((prefix + "-places.tsv").c_str(), "w"); if (!in || !places) { perror("open"); return 1; }
    for (;;) {
        uint8_t h[4]; if (!in.read(reinterpret_cast<char*>(h), 4)) break; size_t n = size_t(h[0]) << 24 | size_t(h[1]) << 16 | size_t(h[2]) << 8 | h[3]; if (n > 65536) throw std::runtime_error("bad header");
        string head(n, 0), blob; if (!in.read(head.data(), long(n))) throw std::runtime_error("truncated"); string type; size_t size = 0; for (Wire w(head); w.next();) { if (w.field == 1) type = w.bytes; if (w.field == 3) size = w.value; }
        if (size > 32u << 20) throw std::runtime_error("bad blob"); blob.resize(size); if (!in.read(blob.data(), long(size))) throw std::runtime_error("truncated");
        if (type != "OSMData") continue; string raw; size_t full = 0; string_view packed; for (Wire w(blob); w.next();) { if (w.field == 1) raw = w.bytes; if (w.field == 2) full = w.value; if (w.field == 3) packed = w.bytes; }
        if (!packed.empty()) { if (full > 64u << 20) throw std::runtime_error("bad blob"); raw.resize(full); uLongf got = full; if (uncompress(reinterpret_cast<Bytef*>(raw.data()), &got, reinterpret_cast<const Bytef*>(packed.data()), packed.size()) != Z_OK || got != full) throw std::runtime_error("bad zlib data"); }
        if (raw.empty()) throw std::runtime_error("unsupported compression"); block(raw);
    }
    std::sort(nodes.begin(), nodes.end(), [](auto& a, auto& b) { return a.id < b.id; }); vector<bool> used(nodes.size()); size_t streets = 0;
    auto find = [&](i64 id) { auto i = std::lower_bound(nodes.begin(), nodes.end(), id, [](auto& a, i64 b) { return a.id < b; }); return i != nodes.end() && i->id == id ? size_t(i - nodes.begin()) : nodes.size(); };
    FILE* out = fopen((prefix + "-streets.tsv").c_str(), "w"); if (!out) { perror("open"); return 1; }
    for (auto& w : ways) {
        double la = 0, lo = 0; size_t k = 0, n = w.refs.size(); bool ring = n > 1 && w.refs[0] == w.refs[n - 1];
        for (size_t i = 0; i < n; i++) { size_t at = find(w.refs[i]); if (at == nodes.size()) continue; auto& s = nodes[at]; if (!ring || i) la += s.lat, lo += s.lon, k++;
            if (!w.cls.empty() && !used[at]) { used[at] = true; streets++; fprintf(out, "%.7f\t%.7f\thighway=%s%s%s\n", s.lat, s.lon, w.cls.c_str(), w.name.empty() ? "" : ",name=", w.name.c_str()); } }
        if (k && !w.labels.empty()) writePlace(la / double(k), lo / double(k), w.labels);
    }
    if (fclose(places) || fclose(out)) { perror("write"); return 1; }
    printf("%zu nodes, %zu ways kept, %zu places, %zu street vertices\n", nodes.size(), ways.size(), placeCount, streets);
}
