#include "builder.hpp"
#include "geo.hpp"
#include "query.hpp"

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace {

static inline int cmd_build(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: run build POINTS INDEX\n");
        return 2;
    }
    return tree_neon::build_index(argv[2], argv[3]) ? 0 : 1;
}

static inline int cmd_query(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: run query INDEX\n");
        return 2;
    }
    tree_neon::MappedIndex index;
    if (!index.open(argv[2])) return 1;

    char* line = nullptr;
    size_t cap = 0;
    ssize_t nread = 0;
    std::string out_buf;
    out_buf.reserve(4096);

    while ((nread = ::getline(&line, &cap, stdin)) != -1) {
        while (nread > 0 && (line[nread - 1] == '\n' || line[nread - 1] == '\r')) {
            line[--nread] = '\0';
        }
        if (nread == 0) continue;

        const char* p = line;
        char* next = nullptr;
        double lat = std::strtod(p, &next);
        p = (*next == '\t') ? next + 1 : next;

        double lon = std::strtod(p, &next);
        p = (*next == '\t') ? next + 1 : next;

        uint32_t k = static_cast<uint32_t>(std::strtoull(p, &next, 10));
        p = (*next == '\t') ? next + 1 : next;

        double radius = std::strtod(p, &next);
        p = (*next == '\t') ? next + 1 : next;

        const char* tok_end = line + nread;
        while (tok_end > p && (tok_end[-1] == ' ' || tok_end[-1] == '\t')) --tok_end;
        std::string_view token(p, static_cast<size_t>(tok_end - p));

        const auto& hits = index.query(lat, lon, k, radius, token);
        out_buf.clear();
        char num_buf[32];
        for (size_t i = 0; i < hits.size(); ++i) {
            if (i > 0) out_buf.push_back(' ');
            auto res = std::to_chars(num_buf, num_buf + sizeof(num_buf), hits[i].id);
            out_buf.append(num_buf, static_cast<size_t>(res.ptr - num_buf));
        }
        out_buf.push_back('\n');
        std::fwrite(out_buf.data(), 1, out_buf.size(), stdout);
        std::fflush(stdout);
    }
    std::free(line);
    return 0;
}

static inline int cmd_encode() {
    tree_neon::SphericalCodec codec;
    char* line = nullptr;
    size_t cap = 0;
    ssize_t nread = 0;
    while ((nread = ::getline(&line, &cap, stdin)) != -1) {
        while (nread > 0 && (line[nread - 1] == '\n' || line[nread - 1] == '\r')) {
            line[--nread] = '\0';
        }
        if (nread == 0) continue;

        const char* p = line;
        char* next = nullptr;
        double lat = std::strtod(p, &next);
        p = (*next == '\t') ? next + 1 : next;
        double lon = std::strtod(p, &next);
        p = (*next == '\t') ? next + 1 : next;
        double max_err = std::strtod(p, &next);

        std::string code = codec.encode(lat, lon, max_err);
        code.push_back('\n');
        std::fwrite(code.data(), 1, code.size(), stdout);
        std::fflush(stdout);
    }
    std::free(line);
    return 0;
}

static inline int cmd_decode() {
    tree_neon::SphericalCodec codec;
    char* line = nullptr;
    size_t cap = 0;
    ssize_t nread = 0;
    while ((nread = ::getline(&line, &cap, stdin)) != -1) {
        while (nread > 0 && (line[nread - 1] == '\n' || line[nread - 1] == '\r')) {
            line[--nread] = '\0';
        }
        if (nread == 0) continue;

        double lat = 0.0, lon = 0.0;
        if (!codec.decode(std::string(line, static_cast<size_t>(nread)), lat, lon)) {
            std::fprintf(stderr, "error: invalid code: %s\n", line);
            std::free(line);
            return 1;
        }
        std::fprintf(stdout, "%.15g\t%.15g\n", lat, lon);
        std::fflush(stdout);
    }
    std::free(line);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: run <build|query|encode|decode> ...\n");
        return 2;
    }
    const char* cmd = argv[1];
    if (std::strcmp(cmd, "build") == 0) return cmd_build(argc, argv);
    if (std::strcmp(cmd, "query") == 0) return cmd_query(argc, argv);
    if (std::strcmp(cmd, "encode") == 0) return cmd_encode();
    if (std::strcmp(cmd, "decode") == 0) return cmd_decode();
    std::fprintf(stderr, "error: unknown command: %s\n", cmd);
    return 2;
}
