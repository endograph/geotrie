#include "codec.hpp"
#include "curve.hpp"
#include "geo.hpp"
#include "index_format.hpp"
#include "query.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

int cmd_build(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "Usage: run build POINTS INDEX [--mode=adaptive|hilbert|morton]\n");
        return 1;
    }
    std::string points_path = argv[2];
    std::string index_path = argv[3];
    geotrie::CurveMode mode = geotrie::CurveMode::AdaptiveSAHHilbert;

    if (argc >= 5) {
        std::string_view opt = argv[4];
        if (opt == "--mode=hilbert") mode = geotrie::CurveMode::StandardS2Hilbert;
        else if (opt == "--mode=morton") mode = geotrie::CurveMode::StandardMorton;
        else if (opt == "--mode=adaptive") mode = geotrie::CurveMode::AdaptiveSAHHilbert;
    }

    geotrie::build_index(points_path, index_path, mode);
    return 0;
}

int cmd_query(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "Usage: run query INDEX\n");
        return 1;
    }
    geotrie::MappedIndex idx;
    idx.open(argv[2]);
    geotrie::QueryEngine engine(idx);

    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    std::string line;
    std::vector<uint64_t> out_ids;
    std::string out_buf;
    out_buf.reserve(4096);

    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        const char* p = line.c_str();
        char* next = nullptr;

        double lat = std::strtod(p, &next);
        p = next;
        if (*p == '\t') ++p;

        double lon = std::strtod(p, &next);
        p = next;
        if (*p == '\t') ++p;

        uint64_t k = std::strtoull(p, &next, 10);
        p = next;
        if (*p == '\t') ++p;

        double radius = std::strtod(p, &next);
        p = next;
        if (*p == '\t') ++p;

        std::string_view token(p, static_cast<size_t>(line.c_str() + line.size() - p));

        engine.query(lat, lon, k, radius, token, out_ids);

        out_buf.clear();
        for (size_t i = 0; i < out_ids.size(); ++i) {
            if (i > 0) out_buf.push_back(' ');
            char num[32];
            int len = std::snprintf(num, sizeof(num), "%llu",
                                    static_cast<unsigned long long>(out_ids[i]));
            out_buf.append(num, static_cast<size_t>(len));
        }
        out_buf.push_back('\n');
        std::fwrite(out_buf.data(), 1, out_buf.size(), stdout);
        std::fflush(stdout);
    }
    return 0;
}

int cmd_encode() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        const char* p = line.c_str();
        char* next = nullptr;
        double lat = std::strtod(p, &next);
        p = next;
        if (*p == '\t') ++p;
        double lon = std::strtod(p, &next);
        p = next;
        if (*p == '\t') ++p;
        double max_err = std::strtod(p, &next);

        std::string code = geotrie::encode_location(lat, lon, max_err);
        code.push_back('\n');
        std::fwrite(code.data(), 1, code.size(), stdout);
        std::fflush(stdout);
    }
    return 0;
}

int cmd_decode() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    std::string line;
    char buf[128];
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        auto [lat, lon] = geotrie::decode_location(line);
        int len = std::snprintf(buf, sizeof(buf), "%.12f\t%.12f\n", lat, lon);
        std::fwrite(buf, 1, static_cast<size_t>(len), stdout);
        std::fflush(stdout);
    }
    return 0;
}

int cmd_stats(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "Usage: run stats INDEX\n");
        return 1;
    }
    geotrie::MappedIndex idx;
    idx.open(argv[2]);
    const auto& h = idx.header();
    std::printf("curve_mode=%u points=%llu bytes=%zu bytes_per_pt=%.2f "
                "global_nodes=%llu tokens=%llu token_nodes=%llu avg_curve_step_m=%.2f\n",
                h.curve_mode,
                static_cast<unsigned long long>(h.num_points),
                idx.file_size(),
                h.num_points ? static_cast<double>(idx.file_size()) / h.num_points : 0.0,
                static_cast<unsigned long long>(h.num_global_nodes),
                static_cast<unsigned long long>(h.num_tokens),
                static_cast<unsigned long long>(h.num_token_nodes),
                h.avg_curve_step_m);
    return 0;
}

int cmd_bench(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "Usage: run bench INDEX < queries.tsv\n");
        return 1;
    }
    auto t0 = std::chrono::steady_clock::now();
    geotrie::MappedIndex idx;
    idx.open(argv[2]);
    double open_us = std::chrono::duration<double, std::micro>(
                         std::chrono::steady_clock::now() - t0)
                         .count();

    struct Q {
        double lat, lon, r;
        uint64_t k;
        std::string tok;
    };
    std::vector<Q> qs;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const char* p = line.c_str();
        char* next = nullptr;
        double lat = std::strtod(p, &next); p = (*next == '\t') ? next + 1 : next;
        double lon = std::strtod(p, &next); p = (*next == '\t') ? next + 1 : next;
        uint64_t k = std::strtoull(p, &next, 10); p = (*next == '\t') ? next + 1 : next;
        double r = std::strtod(p, &next); p = (*next == '\t') ? next + 1 : next;
        std::string tok(p);
        qs.push_back({lat, lon, r, k, std::move(tok)});
    }

    geotrie::QueryEngine engine(idx);
    std::vector<uint64_t> out;
    std::vector<double> lat_us;
    lat_us.reserve(qs.size());
    uint64_t total_hits = 0;

    for (const auto& q : qs) {
        auto s = std::chrono::steady_clock::now();
        engine.query(q.lat, q.lon, q.k, q.r, q.tok, out);
        double us = std::chrono::duration<double, std::micro>(
                        std::chrono::steady_clock::now() - s)
                        .count();
        lat_us.push_back(us);
        total_hits += out.size();
    }

    std::sort(lat_us.begin(), lat_us.end());
    auto pct = [&](double p) {
        if (lat_us.empty()) return 0.0;
        size_t i = std::min(lat_us.size() - 1, static_cast<size_t>(lat_us.size() * p / 100.0));
        return lat_us[i];
    };
    std::printf("open_us=%.1f n=%zu hits=%llu p50_us=%.2f p95_us=%.2f p99_us=%.2f\n",
                open_us, qs.size(), static_cast<unsigned long long>(total_hits),
                pct(50), pct(95), pct(99));
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "Usage: run <build|query|encode|decode|stats|bench> ...\n");
        return 1;
    }
    try {
        std::string_view cmd = argv[1];
        if (cmd == "build") return cmd_build(argc, argv);
        if (cmd == "query") return cmd_query(argc, argv);
        if (cmd == "encode") return cmd_encode();
        if (cmd == "decode") return cmd_decode();
        if (cmd == "stats") return cmd_stats(argc, argv);
        if (cmd == "bench") return cmd_bench(argc, argv);
        std::fprintf(stderr, "Unknown command: %s\n", argv[1]);
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Error: %s\n", e.what());
        return 1;
    }
}
