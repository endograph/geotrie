#include "engine.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

inline void skip_ws(const char*& p, const char* end) noexcept {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
}

inline bool parse_u32(const char*& p, const char* end, uint32_t& out) noexcept {
    while (p < end && (*p == ' ' || *p == '\t')) ++p;
    if (p >= end || *p < '0' || *p > '9') return false;
    uint64_t v = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        v = v * 10 + static_cast<uint64_t>(*p - '0');
        ++p;
    }
    out = static_cast<uint32_t>(v);
    return true;
}

inline bool parse_i32(const char*& p, const char* end, int32_t& out) noexcept {
    while (p < end && (*p == ' ' || *p == '\t')) ++p;
    if (p >= end) return false;
    bool neg = false;
    if (*p == '-') {
        neg = true;
        ++p;
    } else if (*p == '+') {
        ++p;
    }
    if (p >= end || *p < '0' || *p > '9') return false;
    int64_t v = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        ++p;
    }
    out = static_cast<int32_t>(neg ? -v : v);
    return true;
}

inline void append_u32(std::string& buf, uint32_t v) {
    char tmp[16];
    int n = 0;
    do {
        tmp[n++] = static_cast<char>('0' + (v % 10u));
        v /= 10u;
    } while (v != 0);
    while (n > 0) buf.push_back(tmp[--n]);
}

bool parse_input_buffer(const char* data, size_t size, region_neon::Builder& builder) {
    const char* p = data;
    const char* end = data + size;
    std::vector<int32_t> coords;
    coords.reserve(1024);

    while (p < end) {
        skip_ws(p, end);
        if (p >= end) break;
        char kind = *p++;
        uint32_t id = 0;
        if (!parse_u32(p, end, id)) return false;

        if (kind == 'P') {
            int32_t x = 0, y = 0;
            if (!parse_i32(p, end, x) || !parse_i32(p, end, y)) return false;
            builder.add_point(id, x, y);
        } else if (kind == 'V') {
            int32_t xlo = 0, ylo = 0, zlo = 0, xhi = 0, yhi = 0, zhi = 0;
            if (!parse_i32(p, end, xlo) || !parse_i32(p, end, ylo) || !parse_i32(p, end, zlo) ||
                !parse_i32(p, end, xhi) || !parse_i32(p, end, yhi) || !parse_i32(p, end, zhi)) {
                return false;
            }
            builder.add_box(id, xlo, ylo, zlo, xhi, yhi, zhi);
        } else if (kind == 'L' || kind == 'G') {
            uint32_t count = 0;
            if (!parse_u32(p, end, count)) return false;
            coords.resize(static_cast<size_t>(count) * 2);
            for (uint32_t i = 0; i < count; ++i) {
                if (!parse_i32(p, end, coords[2 * i]) || !parse_i32(p, end, coords[2 * i + 1])) {
                    return false;
                }
            }
            if (kind == 'L') {
                builder.add_polyline(id, coords.data(), count);
            } else {
                builder.add_polygon(id, coords.data(), count);
            }
        } else if (kind == 'T') {
            uint32_t count = 0;
            if (!parse_u32(p, end, count)) return false;
            coords.resize(static_cast<size_t>(count) * 3);
            for (uint32_t i = 0; i < count; ++i) {
                if (!parse_i32(p, end, coords[3 * i]) ||
                    !parse_i32(p, end, coords[3 * i + 1]) ||
                    !parse_i32(p, end, coords[3 * i + 2])) {
                    return false;
                }
            }
            builder.add_trajectory(id, coords.data(), count);
        } else {
            return false;
        }
    }
    return true;
}

int cmd_build(const char* input_path, const char* index_path) {
    int fd = ::open(input_path, O_RDONLY);
    if (fd < 0) {
        std::fprintf(stderr, "error: cannot open input %s: %s\n", input_path, std::strerror(errno));
        return 1;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0) {
        ::close(fd);
        std::fprintf(stderr, "error: cannot stat input %s\n", input_path);
        return 1;
    }

    region_neon::Builder builder;
    bool ok = true;
    if (st.st_size > 0) {
        size_t sz = static_cast<size_t>(st.st_size);
        void* mapped = ::mmap(nullptr, sz, PROT_READ, MAP_PRIVATE, fd, 0);
        if (mapped != MAP_FAILED) {
            ok = parse_input_buffer(static_cast<const char*>(mapped), sz, builder);
            ::munmap(mapped, sz);
        } else {
            std::string buf(sz, '\0');
            size_t got = 0;
            while (got < sz) {
                ssize_t r = ::read(fd, buf.data() + got, sz - got);
                if (r <= 0) break;
                got += static_cast<size_t>(r);
            }
            ok = parse_input_buffer(buf.data(), got, builder);
        }
    }
    ::close(fd);

    if (!ok) {
        std::fprintf(stderr, "error: failed to parse input %s\n", input_path);
        return 1;
    }

    builder.build();
    if (!builder.save(index_path)) {
        std::fprintf(stderr, "error: failed to write index %s\n", index_path);
        return 1;
    }
    return 0;
}

int cmd_query(const char* index_path) {
    region_neon::MappedIndex idx;
    if (!idx.open(index_path)) {
        std::fprintf(stderr, "error: cannot open index %s\n", index_path);
        return 1;
    }
    const region_neon::IndexView& view = idx.view();
    region_neon::QueryScratch scratch;
    scratch.hits.reserve(256);

    std::string out_buf;
    out_buf.reserve(4096);

    char* line = nullptr;
    size_t cap = 0;
    ssize_t len = 0;
    while ((len = ::getline(&line, &cap, stdin)) >= 0) {
        const char* p = line;
        const char* end = line + len;
        skip_ws(p, end);
        if (p >= end) continue;
        if (*p != 'Q') {
            std::free(line);
            std::fprintf(stderr, "error: expected query line starting with Q\n");
            return 1;
        }
        ++p;
        region_neon::Query q{};
        if (!parse_i32(p, end, q.xlo) || !parse_i32(p, end, q.ylo) ||
            !parse_i32(p, end, q.zlo) || !parse_i32(p, end, q.tlo) ||
            !parse_i32(p, end, q.xhi) || !parse_i32(p, end, q.yhi) ||
            !parse_i32(p, end, q.zhi) || !parse_i32(p, end, q.thi)) {
            std::free(line);
            std::fprintf(stderr, "error: malformed query line\n");
            return 1;
        }

        view.query(q, scratch);

        out_buf.clear();
        const auto& hits = scratch.hits;
        for (size_t i = 0; i < hits.size(); ++i) {
            if (i > 0) out_buf.push_back(' ');
            append_u32(out_buf, hits[i]);
        }
        out_buf.push_back('\n');
        if (std::fwrite(out_buf.data(), 1, out_buf.size(), stdout) != out_buf.size()) {
            std::free(line);
            return 1;
        }
        std::fflush(stdout);
    }
    std::free(line);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 4 && std::strcmp(argv[1], "build") == 0) {
        return cmd_build(argv[2], argv[3]);
    }
    if (argc == 3 && std::strcmp(argv[1], "query") == 0) {
        return cmd_query(argv[2]);
    }
    std::fprintf(stderr, "usage:\n  %s build INPUT INDEX\n  %s query INDEX\n", argv[0], argv[0]);
    return 2;
}
