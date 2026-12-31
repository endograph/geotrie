#include "build.h"
#include "codec.h"
#include "query.h"
#include <chrono>

// Blocking line reader over stdin. Lines stay valid until the next call.
struct Lines {
  std::vector<char> buf = std::vector<char>(1 << 16);
  size_t at = 0, have = 0, seen = 0; bool eof = false;
  bool next(const char*& s, const char*& e) {
    for (size_t from = at;;) {
      if (const char* nl = (const char*)std::memchr(buf.data() + from, '\n', have - from)) {
        s = buf.data() + at; e = nl; at = nl - buf.data() + 1;
      } else if (eof) {
        if (at == have) return false;
        s = buf.data() + at; e = buf.data() + have; at = have;
      } else {
        std::memmove(buf.data(), buf.data() + at, have - at);
        have -= at; at = 0; from = have;
        if (have == buf.size()) buf.resize(2 * have);
        ssize_t n = read(0, buf.data() + have, buf.size() - have);
        if (n < 0 && errno != EINTR) die("read failed on stdin");
        if (n == 0) eof = true;
        if (n > 0) have += n;
        continue;
      }
      seen++;
      if (e > s && e[-1] == '\r') --e;
      return true;
    }
  }
};
static void emit(const char* p, size_t n) {
  while (n) {
    ssize_t w = write(1, p, n);
    if (w < 0) { if (errno == EINTR) continue; std::exit(1); }
    p += w; n -= w;
  }
}

struct Query { double lat, lon, radius; u64 k; std::string token; };
static bool parse_query(const char* s, const char* e, Query& q) {
  std::string_view f[5];
  if (split(s, e, f, 5) != 5 || !parse_place(f[0], f[1], q.lat, q.lon) ||
      !parse_u64(f[2].data(), f[2].data() + f[2].size(), q.k) ||
      !parse_double(f[3].data(), f[3].data() + f[3].size(), q.radius) || f[4].empty()) return false;
  q.token.assign(f[4]);
  return true;
}
[[noreturn]] static void bad(const char* what, const Lines& in) {
  die(std::string("bad ") + what + " at input line " + std::to_string(in.seen));
}

static double now() {
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int main(int argc, char** argv) {
  std::string cmd = argc > 1 ? argv[1] : "";
  const char *s, *e;
  Lines in;

  if (cmd == "build" && argc == 4) {
    double t = now();
    Builder b;
    read_rows(argv[2], b.r);
    double p = now(); size_t n = b.r.size();
    b.write(argv[3]);
    std::fprintf(stderr, "%zu rows: parse %.1f ms, compile %.1f ms\n", n, (p - t) / 1e6, (now() - p) / 1e6);
    return 0;
  }
  if (cmd == "query" && argc == 3) {
    Index ix; ix.open(argv[2]);
    Searcher f(ix); Query q;
    std::vector<char> out(1 << 12);
    while (in.next(s, e)) {
      if (!parse_query(s, e, q)) bad("query", in);
      f.run(q.lat, q.lon, q.k, q.radius, q.token);
      if (out.size() < f.out.size() * 21 + 1) out.resize(f.out.size() * 21 + 1);
      char* p = out.data();
      for (u64 id : f.out) { p = put_u64(p, id); *p++ = ' '; }
      if (p > out.data()) --p;
      *p++ = '\n';
      emit(out.data(), p - out.data());
    }
    return 0;
  }
  if (cmd == "encode" && argc == 2) {
    Codec c; std::string_view f[3];
    while (in.next(s, e)) {
      double a, b, m; char code[16];
      if (split(s, e, f, 3) != 3 || !parse_place(f[0], f[1], a, b) ||
          !parse_double(f[2].data(), f[2].data() + f[2].size(), m)) bad("encode request", in);
      if (!(m >= 3)) die("finest supported error is 3 m");
      if (!c.encode(a, b, m, code)) die("internal error: no covering cell");
      size_t n = std::strlen(code); code[n] = '\n';
      emit(code, n + 1);
    }
    return 0;
  }
  if (cmd == "decode" && argc == 2) {
    Codec c;
    while (in.next(s, e)) {
      double a, b; char out[64];
      if (!c.decode(s, e, a, b)) bad("code", in);
      emit(out, std::snprintf(out, sizeof out, "%.9f\t%.9f\n", a, b));
    }
    return 0;
  }

  // Diagnostics, outside the submission contract.
  if (cmd == "verify" && argc == 3) {
    Index ix; ix.open(argv[2]);
    if (!ix.verify()) die("index body checksum mismatch");
    std::puts("ok");
    return 0;
  }
  if (cmd == "stats" && argc == 3) {
    Index ix; ix.open(argv[2]);
    std::printf("rows %llu tokens %llu file %llu\n", (unsigned long long)ix.h.rows,
                (unsigned long long)ix.h.tokens, (unsigned long long)ix.h.file_size);
    for (int i = 0; i < SECTIONS; i++)
      std::printf("%-13s %12llu  %6.2f B/row\n", SECTION_NAME[i], (unsigned long long)ix.h.len[i],
                  (double)ix.h.len[i] / (double)std::max<u64>(1, ix.h.rows));
    return 0;
  }
  if (cmd == "bench" && argc >= 3) {                   // queries on stdin; in-process kernel time
    int reps = argc > 3 ? atoi(argv[3]) : 32;
    Index ix; ix.open(argv[2]);
    Searcher f(ix);
    std::vector<Query> qs; Query q;
    while (in.next(s, e)) { if (!parse_query(s, e, q)) bad("query", in); qs.push_back(q); }
    if (qs.empty()) return 0;
    std::vector<double> ns(qs.size(), INFINITY);
    u64 sink = 0;
    // Interleave queries so each one finds caches and predictors used by others.
    for (int r = 0; r < reps; r++)
      for (size_t i = 0; i < qs.size(); i++) {
        double t = now();
        f.run(qs[i].lat, qs[i].lon, qs[i].k, qs[i].radius, qs[i].token);
        t = now() - t;
        ns[i] = std::min(ns[i], t);
        for (u64 x : f.out) sink = sink * 31 + x;
      }
    std::sort(ns.begin(), ns.end());
    auto at = [&](double p) { return ns[std::min(ns.size() - 1, (size_t)(p * ns.size()))]; };
    double c = (double)qs.size() * reps;
    std::printf("p50 %.0f p95 %.0f p99 %.0f ns | groups %.1f leaves %.1f rows %.1f passed %.1f exact %.2f | %016llx\n",
                at(.5), at(.95), at(.99), f.work.groups / c, f.work.leaves / c, f.work.rows / c,
                f.work.passed / c, f.work.exact / c, (unsigned long long)sink);
    return 0;
  }
  if (cmd == "scan" && argc == 3) {                    // exhaustive control over the source TSV
    Rows r; read_rows(argv[2], r);
    Query q; std::vector<Hit> h;
    while (in.next(s, e)) {
      if (!parse_query(s, e, q)) bad("query", in);
      canonical(q.lat, q.lon);
      Metric m(q.lat, q.lon); h.clear();
      for (size_t i = 0; i < r.size(); i++) {
        if (q.token != "-" && r.words[r.tok[i]] != q.token) continue;
        double d = m(r.lat[i], r.lon[i]);
        if (q.radius < 0 || d <= q.radius) h.push_back({d, r.id[i]});
      }
      std::sort(h.begin(), h.end(), [](const Hit& a, const Hit& b) { return a.d != b.d ? a.d < b.d : a.id < b.id; });
      if (q.k && h.size() > q.k) h.resize(q.k);
      std::string o;
      for (auto& x : h) o += std::to_string(x.id) + ' ';
      if (!o.empty()) o.pop_back();
      o += '\n'; emit(o.data(), o.size());
    }
    return 0;
  }
  if (cmd == "metric" && argc == 2) {                  // lat lon lat lon -> hex doubles
    std::string_view f[4];
    while (in.next(s, e)) {
      double a, b, x, y;
      if (split(s, e, f, 4) != 4 || !parse_place(f[0], f[1], a, b) || !parse_place(f[2], f[3], x, y)) bad("pair", in);
      std::printf("%a %a ", a, b);
      canonical(a, b); canonical(x, y);
      std::printf("%a\n", Metric(a, b)(x, y));
    }
    return 0;
  }
  if (cmd == "grid" && argc == 2) {                    // cell counts and worst places to encode
    Codec c;
    for (int g = 0; g < 3; g++) {
      const Grid& G = c.grid[g];
      std::fprintf(stderr, "%g m: %llu cells in %zu blocks, density %.4f\n", Codec::METRES[g],
                   (unsigned long long)G.cells, G.blocks.size(),
                   (double)G.cells * (1 - cos(Codec::METRES[g] / EARTH)) / 2);
      size_t step = std::max<size_t>(1, G.blocks.size() / 1500);
      for (size_t i = 0; i < G.blocks.size(); i += step) {
        const Block& b = G.blocks[i];
        double w = 180.0 / b.n;
        // Block edges, and circumcentres between the outer rings, at cell seams.
        double r[4] = {b.lo, b.hi, b.lat + b.step / 3, b.lat + (b.rings - 1.0) * b.step - b.step / 3};
        for (double y : r) for (int j = 0; j < 4; j++)
          std::printf("%.17g\t%.17g\t%g\n", std::min(90.0, std::max(-90.0, y / RAD)),
                      -180 + w * j * 0.5 + 360.0 / b.n * (b.n / 3), Codec::METRES[g]);
      }
    }
    return 0;
  }
  std::fprintf(stderr, "usage: run build POINTS INDEX | query INDEX | encode | decode\n"
                       "       run verify INDEX | stats INDEX | bench INDEX [REPS] | scan POINTS | metric | grid\n");
  return 64;
}
