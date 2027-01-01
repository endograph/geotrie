// bench find|change DATA SEED > csv     One thread, one engine at a time. See bench.sh.
#include "rivals.h"
#include <functional>
#include <map>
using namespace rivals; using namespace std;

struct Query { Area area; Place at; double metres; }; // metres < 0: everything in the rectangle is wanted
struct Engine { string name; function<void(const Area&, Ids&, Work*)> find; double bytes, build; bool slow = false; };
static vector<Place> P; static string set_;

template <class T, class... A> Engine engine(const char* name, bool slow, A... a) {
  auto s = now(); auto t = make_shared<T>(P, a...); double b = since(s); return {name, [t](const Area& q, Ids& o, Work* w) { t->find(q, o, w); }, double(t->bytes()) / double(P.size()), b, slow};
}
static Engine trie(const char* name, bool freeze) {
  vector<double> a, o; for (auto& x : P) a.push_back(x.lat), o.push_back(x.lon);
  auto s = now(); auto t = make_shared<GeoTrie>(a.data(), o.data(), P.size()); if (freeze) t->freeze(); double b = since(s);
  return {name, [t](const Area& q, Ids& r, Work* w) { t->find(q, r, w); }, double(t->bytes()) / double(P.size()), b};
}
static vector<Query> queries(mt19937_64& r, const string& where, double m, int n) {
  double s = 90, N = -90, w = 180, e = -180; for (auto& x : P) s = min(s, x.lat), N = max(N, x.lat), w = min(w, x.lon), e = max(e, x.lon);
  auto u = [&] { return double(r() >> 11) * 0x1p-53; }; vector<Query> q;
  while (int(q.size()) < n) { Place c = P[r() % P.size()];
    if (where == "anywhere") c = {asin(sin(s * M_PI / 180) + u() * (sin(N * M_PI / 180) - sin(s * M_PI / 180))) * 180 / M_PI, w + u() * (e - w)};
    if (where == "polar") c = {(r() & 1 ? 1 : -1) * (85 + 5 * u()), 360 * u() - 180};
    if (where == "parallel" || where == "meridian") { double h = m / 111195 / 2; bool flat = where == "parallel"; // a strip m metres wide, as long as the data
      q.push_back({flat ? box(max(-90., c.lat - h), -180, min(90., c.lat + h), 180) : box(-90, max(-180., c.lon - h), 90, min(180., c.lon + h)), c, -1}); continue; }
    if (where == "date line" && fabs(c.lon) < 180 - m / 111195) continue;
    q.push_back({circle(c.lat, c.lon, m), c, m}); }
  return q;
}
static double quantile(vector<float> v, double p) { sort(v.begin(), v.end()); return v[min(v.size() - 1, size_t(p * double(v.size())))]; }
// Mean over the queries with the clock read once per pass. Used to choose settings.
static double mean(const Engine& e, const vector<Query>& q) { Ids out; double best = 1e18; for (int t = 0; t < 3; t++) { auto s = now(); for (auto& x : q) { out.clear(); e.find(x.area, out, nullptr); } best = min(best, since(s)); } return best * 1e9 / double(q.size()); }

static void find(uint64_t seed) {
  bool world = set_.rfind("world", 0) == 0 || set_ == "ocean", big = P.size() > 3000000; mt19937_64 r(seed), other(seed + 1000);
  vector<Engine> es; es.push_back(trie("GeoTrie", false)); es.push_back(trie("GeoTrie frozen", true));
  // Rivals with a setting get the one with the best geometric mean over three radii, on queries of their own.
  vector<vector<Query>> tune; for (double m : {300., 2000., 20000.}) tune.push_back(queries(other, "place", m, 200));
  auto tuned = [&](const char* name, auto make, vector<double> settings) { Engine best; double low = 1e18, at = 0; for (double x : settings) { Engine e = make(x); double g = 0; for (auto& q : tune) g += log(mean(e, q)); if (g < low) low = g, best = e, at = x; } best.name = name; printf("# %s %s setting %g\n", set_.c_str(), name, at); es.push_back(best); };
  tuned("dense grid", [](double x) { return engine<Grid>("", false, x); }, {0.5, 2, 8, 32, 128});
  tuned("hash grid", [](double x) { return engine<HashGrid>("", false, int(x)); }, big ? vector<double>{12, 14, 16} : vector<double>{12, 13, 14, 15, 16, 17, 18});
  tuned("flat keys", [](double x) { return engine<Flat>("", false, int(x)); }, {0, 1, 2, 3, 4});
  es.push_back(engine<Flat>("flat keys 4 cells untested", false, 0, false));
  es.push_back(engine<RTree>("packed R-tree", false)); es.push_back(engine<Scan>("full scan", true));
  if (!big) { es.push_back(engine<Sqlite>("SQLite R-tree", true)); es.push_back(engine<Level>("original on LevelDB", true, false)); es.push_back(engine<Level>("LevelDB binary keys", true, true)); }
  for (auto& e : es) printf("index,%s,%llu,%s,%zu,%.2f,%.1f\n", set_.c_str(), (unsigned long long)seed, e.name.c_str(), P.size(), e.bytes, e.build * 1e3);
  vector<pair<string, double>> kinds; for (double m : {50., 200., 500., 2000., 10000.}) kinds.push_back({"place", m}); kinds.push_back({"anywhere", 500}); kinds.push_back({"anywhere", 5000}); kinds.push_back({"parallel", 100}); kinds.push_back({"meridian", 100});
  if (world) for (double m : {100000., 1000000.}) kinds.push_back({"place", m}), kinds.push_back({"polar", m}); if (set_ == "world") kinds.push_back({"date line", 2000}), kinds.push_back({"date line", 20000});
  vector<u32> mark(P.size()); u32 round = 0; Scan truth(P);
  for (auto& [where, m] : kinds) {
    int n = m >= 1e6 ? 40 : (m >= 1e4 && !world) || m == 100 ? 100 : 1000; if (big) n = min(n, 300); auto q = queries(r, where, m, n); vector<vector<u32>> want(q.size());
    for (size_t i = 0; i < q.size(); i++) { Ids box; truth.find(q[i].area, box, nullptr); for (u32 j : box) if (q[i].metres < 0 || metres(q[i].at.lat, q[i].at.lon, P[j].lat, P[j].lon) <= m) want[i].push_back(j); }
    string load = load_average(); vector<vector<float>> t(es.size()); vector<double> total(es.size(), 1e18); vector<size_t> use(es.size());
    for (size_t e = 0; e < es.size(); e++) use[e] = es[e].slow ? min<size_t>(q.size(), 200) : q.size(), t[e].assign(use[e], 1e30f);
    Ids out; for (int pass = 0; pass < 5; pass++) for (size_t e = 0; e < es.size(); e++) { // engines take turns, so a busy spell hits them all
      if (es[e].slow && pass > 1) continue; // two passes: these take milliseconds
      double spent = 0;
      for (size_t i = 0; i < use[e]; i++) { out.clear(); auto s = now(); es[e].find(q[i].area, out, nullptr); double d = since(s); t[e][i] = min(t[e][i], float(d * 1e9)); spent += d;
        if (es[e].slow && !pass && spent > .1 && i >= 4) { use[e] = i + 1; t[e].resize(i + 1); } } // and a tenth of a second each
      auto s = now(); for (size_t i = 0; i < use[e]; i++) { out.clear(); es[e].find(q[i].area, out, nullptr); } total[e] = min(total[e], since(s)); }
    for (size_t e = 0; e < es.size(); e++) { Work w; size_t got = 0, here = 0;
      for (size_t i = 0; i < use[e]; i++) { out.clear(); es[e].find(q[i].area, out, &w); round++; for (u32 j : out) { if (mark[j] == round) { fprintf(stderr, "%s repeats a place\n", es[e].name.c_str()); exit(1); } mark[j] = round; } for (u32 j : want[i]) if (mark[j] != round) { fprintf(stderr, "%s misses a place\n", es[e].name.c_str()); exit(1); } got += out.size(); here += want[i].size(); }
      double k = double(max<size_t>(here, 1)); char read[32] = ""; if (w.rows) snprintf(read, 32, "%.3f", double(w.rows) / k);
      printf("find,%s,%llu,%s,%s,%g,%zu,%.0f,%.0f,%.1f,%.1f,%s,%.3f,%s\n", set_.c_str(), (unsigned long long)seed, es[e].name.c_str(), where.c_str(), m, use[e], quantile(t[e], .5), quantile(t[e], .99), total[e] * 1e9 / double(use[e]), double(here) / double(use[e]), read, double(got) / k, load.c_str()); }
    fflush(stdout);
  }
}

// Adds, removes and steady churn, each call timed. New places land within about 200 m of an existing one.
static void change(uint64_t seed) {
  mt19937_64 r(seed); auto u = [&] { return double(r() >> 11) * 0x1p-53; }; auto fresh = [&] { Place c = P[r() % P.size()]; return Place{clamp(c.lat + (u() - .5) * .004, -90., 90.), clamp(c.lon + (u() - .5) * .004, -180., 180.)}; };
  vector<vector<Query>> q; for (double m : {200., 2000.}) q.push_back(queries(r, "place", m, 300));
  const size_t M = 100000; vector<Place> in(M); for (auto& x : in) x = fresh(); vector<u32> gone(P.size()); iota(gone.begin(), gone.end(), 0u); shuffle(gone.begin(), gone.end(), r);
  size_t churn = min<size_t>(P.size(), 1000000); vector<Place> moved(churn); for (auto& x : moved) x = fresh(); vector<u32> turn(P.size()); iota(turn.begin(), turn.end(), 0u); shuffle(turn.begin(), turn.end(), r);
  auto run = [&](const char* name, auto make, size_t ops, auto begin, auto commit, auto bytes) {
    string load = load_average(); auto t = make(); auto say = [&](const char* what, vector<float>& v, double total, size_t n) { printf("change,%s,%llu,%s,%s,%.0f,%.0f,%.0f,%.1f,%s\n", set_.c_str(), (unsigned long long)seed, name, what, quantile(v, .5), quantile(v, .99), quantile(v, 1), total * 1e9 / double(n), load.c_str()); };
    auto search = [&](const char* when) { Engine e{name, [&](const Area& a, Ids& o, Work* w) { t->find(a, o, w); }, 0, 0}; printf("search,%s,%llu,%s,%s,%.1f,%.1f,%.2f,%s\n", set_.c_str(), (unsigned long long)seed, name, when, mean(e, q[0]), mean(e, q[1]), bytes(*t) / double(P.size()), load.c_str()); };
    search("built"); vector<float> v(ops); u32 base = u32(P.size()); begin(*t);
    auto timed = [&](const char* what, auto f) { double sum = 0; for (size_t i = 0; i < ops; i++) { auto s = now(); f(i); double d = since(s); v[i] = float(d * 1e9); sum += d; } say(what, v, sum, ops); };
    timed("add", [&](size_t i) { t->add(in[i].lat, in[i].lon, base + u32(i)); }); timed("remove added", [&](size_t i) { t->remove(in[i].lat, in[i].lon, base + u32(i)); });
    if (ops == M) { // then move places until as many moves as there are places, half of them long gone from where they were built
      vector<Place> now_ = P; auto s = now(); for (size_t i = 0; i < churn; i++) { u32 j = turn[i]; t->remove(now_[j].lat, now_[j].lon, j); now_[j] = moved[i]; t->add(now_[j].lat, now_[j].lon, j); } double d = since(s);
      printf("change,%s,%llu,%s,move (remove and add),,,,%.1f,%s\n", set_.c_str(), (unsigned long long)seed, name, d * 1e9 / double(churn), load.c_str()); commit(*t); search("after moving every place");
      if constexpr (requires { t->compact(); }) { s = now(); t->compact(); printf("change,%s,%llu,%s,compact (whole index, ms),,,,%.1f,%s\n", set_.c_str(), (unsigned long long)seed, name, since(s) * 1e3, load.c_str()); search("compacted"); } }
    else commit(*t);
    fflush(stdout); };
  auto none = [](auto&) {}; auto unknown = [](auto&) { return nan(""); };
  vector<double> a, o; for (auto& x : P) a.push_back(x.lat), o.push_back(x.lon);
  run("GeoTrie", [&] { return make_unique<GeoTrie>(a.data(), o.data(), P.size()); }, M, none, none, [](auto& t) { return double(t.bytes()); });
  run("B-tree of keys", [&] { return make_unique<BTree>(P); }, M, none, none, unknown);
  run("hash grid of arrays", [&] { return make_unique<LiveGrid>(P, set_.rfind("tokyo", 0) == 0 ? 17 : 14); }, M, none, none, unknown);
  run("SQLite R-tree", [&] { return make_unique<Sqlite>(P); }, M / 10, [](auto& t) { t.begin(); }, [](auto& t) { t.commit(); }, [](auto& t) { return t.bytes(); });
  run("LevelDB binary keys", [&] { return make_unique<Level>(P, true); }, M / 2, none, none, [](auto& t) { return t.bytes(); });
  { auto s = now(); vector<pair<u64, u32>> k; for (size_t i = 0; i < P.size(); i++) k.push_back({key(P[i].lat, P[i].lon), u32(i)}); sort(k.begin(), k.end()); k.reserve(k.size() + 1000); vector<float> v(1000); double sum = 0; for (size_t i = 0; i < 1000; i++) { pair<u64, u32> x{key(in[i].lat, in[i].lon), 0}; s = now(); k.insert(upper_bound(k.begin(), k.end(), x), x); double d = since(s); v[i] = float(d * 1e9); sum += d; } printf("change,%s,%llu,one sorted array,add,%.0f,%.0f,%.0f,%.1f,%s\n", set_.c_str(), (unsigned long long)seed, quantile(v, .5), quantile(v, .99), quantile(v, 1), sum * 1e9 / 1000, load_average().c_str()); }
  { vector<u32> order = turn; GeoTrie t; auto s = now(); for (u32 i : order) t.add(P[i].lat, P[i].lon, i); double d = since(s); printf("change,%s,%llu,GeoTrie,add from empty in random order,,,,%.1f,%s\n", set_.c_str(), (unsigned long long)seed, d * 1e9 / double(P.size()), load_average().c_str()); Engine e{"", [&](const Area& x, Ids& y, Work* w) { t.find(x, y, w); }, 0, 0}; printf("search,%s,%llu,GeoTrie,added one by one,%.1f,%.1f,%.2f,%s\n", set_.c_str(), (unsigned long long)seed, mean(e, q[0]), mean(e, q[1]), double(t.bytes()) / double(P.size()), load_average().c_str()); }
}

int main(int c, char** v) {
  if (c != 4) return fprintf(stderr, "bench find|change DATA SEED\n"), 2;
  quiet(); P = load(v[2]); set_ = v[2]; if (size_t i = set_.rfind('/'); i != set_.npos) set_ = set_.substr(i + 1); if (size_t i = set_.find(".tsv"); i != set_.npos) set_.resize(i);
  printf("# %s, %zu places, load at start %s\n", set_.c_str(), P.size(), load_average().c_str());
  if (string(v[1]) == "find") find(strtoull(v[3], 0, 10)); else change(strtoull(v[3], 0, 10));
}
