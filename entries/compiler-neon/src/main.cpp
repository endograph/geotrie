#include "codec.hpp"
#include "compiler.hpp"
#include "query.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>

namespace {

inline void strip_cr(std::string& s) {
    if (!s.empty() && s.back() == '\r') s.pop_back();
}

int cmd_build(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "Usage: ./run build POINTS INDEX\n");
        return 2;
    }
    gt2::build_index_file(argv[2], argv[3]);
    return 0;
}

int cmd_query(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "Usage: ./run query INDEX\n");
        return 2;
    }
    gt2::QueryEngine engine(argv[2]);

    std::string line;
    std::string out_buf;
    out_buf.reserve(4096);

    while (std::getline(std::cin, line)) {
        strip_cr(line);
        if (line.empty()) continue;

        const char* p = line.c_str();
        const char* end = p + line.size();
        char* next = nullptr;

        double lat = std::strtod(p, &next);
        p = next;
        while (p < end && *p == '\t') ++p;

        double lon = std::strtod(p, &next);
        p = next;
        while (p < end && *p == '\t') ++p;

        uint64_t k = std::strtoull(p, &next, 10);
        p = next;
        while (p < end && *p == '\t') ++p;

        double radius = std::strtod(p, &next);
        p = next;
        while (p < end && *p == '\t') ++p;

        const char* tok_start = p;
        while (p < end && *p != '\t' && *p != '\r' && *p != '\n') ++p;
        std::string_view token(tok_start, static_cast<size_t>(p - tok_start));

        const auto& hits = engine.query(lat, lon, k, radius, token);

        out_buf.clear();
        for (size_t i = 0; i < hits.size(); ++i) {
            if (i > 0) out_buf.push_back(' ');
            char num[32];
            int len = std::snprintf(num, sizeof(num), "%llu",
                                    static_cast<unsigned long long>(hits[i].id));
            out_buf.append(num, static_cast<size_t>(len));
        }
        out_buf.push_back('\n');
        std::fwrite(out_buf.data(), 1, out_buf.size(), stdout);
        std::fflush(stdout);
    }
    return 0;
}

int cmd_encode() {
    std::string line;
    while (std::getline(std::cin, line)) {
        strip_cr(line);
        if (line.empty()) continue;
        const char* p = line.c_str();
        const char* end = p + line.size();
        char* next = nullptr;

        double lat = std::strtod(p, &next);
        p = next;
        while (p < end && *p == '\t') ++p;

        double lon = std::strtod(p, &next);
        p = next;
        while (p < end && *p == '\t') ++p;

        double err = std::strtod(p, &next);
        std::string code = gt2::codec::encode(lat, lon, err);
        std::fwrite(code.data(), 1, code.size(), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
    }
    return 0;
}

int cmd_decode() {
    std::string line;
    while (std::getline(std::cin, line)) {
        strip_cr(line);
        if (line.empty()) continue;
        double lat = 0.0, lon = 0.0;
        gt2::codec::decode(line, lat, lon);
        std::fprintf(stdout, "%.10f\t%.10f\n", lat, lon);
        std::fflush(stdout);
    }
    return 0;
}

int cmd_inspect(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "Usage: ./run inspect INDEX\n");
        return 2;
    }
    gt2::QueryEngine engine(argv[2]);
    const auto& h = engine.header();
    std::fprintf(stdout,
                 "points=%llu tokens=%llu bytes=%zu "
                 "regions_flat=%llu regions_grid=%llu regions_bvh=%llu "
                 "tokens_flat=%llu tokens_spatial=%llu tokens_filtered=%llu\n",
                 static_cast<unsigned long long>(h.num_points),
                 static_cast<unsigned long long>(h.num_tokens),
                 engine.file_size(),
                 static_cast<unsigned long long>(h.stats_regions_flat),
                 static_cast<unsigned long long>(h.stats_regions_grid),
                 static_cast<unsigned long long>(h.stats_regions_bvh),
                 static_cast<unsigned long long>(h.stats_tokens_flat),
                 static_cast<unsigned long long>(h.stats_tokens_spatial),
                 static_cast<unsigned long long>(h.stats_tokens_filtered));
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    if (argc < 2) {
        std::fprintf(stderr, "Usage: ./run <build|query|encode|decode|inspect> ...\n");
        return 2;
    }

    try {
        std::string_view cmd(argv[1]);
        if (cmd == "build") return cmd_build(argc, argv);
        if (cmd == "query") return cmd_query(argc, argv);
        if (cmd == "encode") return cmd_encode();
        if (cmd == "decode") return cmd_decode();
        if (cmd == "inspect") return cmd_inspect(argc, argv);
        std::fprintf(stderr, "Unknown command: %s\n", argv[1]);
        return 2;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Error: %s\n", e.what());
        return 1;
    }
}
