#pragma once

#include "geo.hpp"
#include "index_format.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <queue>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace geotrie {

struct Candidate {
    double dist;
    uint64_t id;

    // Max-heap ordering: worse candidate (larger dist, or larger id on tie) at top.
    inline bool operator<(const Candidate& o) const noexcept {
        if (dist != o.dist) return dist < o.dist;
        return id < o.id;
    }
};

struct NodeVisit {
    float dist2;
    uint32_t node_idx;

    // Min-heap ordering: smallest dist2 at top.
    inline bool operator>(const NodeVisit& o) const noexcept {
        return dist2 > o.dist2;
    }
};

class MappedIndex {
public:
    MappedIndex() = default;
    ~MappedIndex() { close(); }

    MappedIndex(const MappedIndex&) = delete;
    MappedIndex& operator=(const MappedIndex&) = delete;

    void open(const std::string& path) {
        close();
        fd_ = ::open(path.c_str(), O_RDONLY);
        if (fd_ < 0) {
            throw std::runtime_error("Cannot open index file: " + path);
        }
        struct stat st{};
        if (::fstat(fd_, &st) != 0) {
            ::close(fd_);
            fd_ = -1;
            throw std::runtime_error("fstat failed on index file: " + path);
        }
        size_ = static_cast<size_t>(st.st_size);
        if (size_ < sizeof(IndexHeader)) {
            ::close(fd_);
            fd_ = -1;
            throw std::runtime_error("Index file too small");
        }
        data_ = static_cast<const uint8_t*>(::mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd_, 0));
        if (data_ == MAP_FAILED) {
            data_ = nullptr;
            ::close(fd_);
            fd_ = -1;
            throw std::runtime_error("mmap failed on index file: " + path);
        }

        hdr_ = reinterpret_cast<const IndexHeader*>(data_);
        if (std::memcmp(hdr_->magic, INDEX_MAGIC, 8) != 0 || hdr_->version != INDEX_VERSION) {
            close();
            throw std::runtime_error("Invalid index magic or version");
        }

        ids_ = reinterpret_cast<const uint64_t*>(data_ + hdr_->off_ids);
        lats_ = reinterpret_cast<const double*>(data_ + hdr_->off_lats);
        lons_ = reinterpret_cast<const double*>(data_ + hdr_->off_lons);
        ux_ = reinterpret_cast<const float*>(data_ + hdr_->off_ux);
        uy_ = reinterpret_cast<const float*>(data_ + hdr_->off_uy);
        uz_ = reinterpret_cast<const float*>(data_ + hdr_->off_uz);
        global_nodes_ = reinterpret_cast<const CurveNode*>(data_ + hdr_->off_global_nodes);
        tokens_ = reinterpret_cast<const TokenEntry*>(data_ + hdr_->off_tokens);
        token_strs_ = reinterpret_cast<const char*>(data_ + hdr_->off_token_strs);
        postings_ = reinterpret_cast<const uint32_t*>(data_ + hdr_->off_postings);
        token_nodes_ = reinterpret_cast<const CurveNode*>(data_ + hdr_->off_token_nodes);
    }

    void close() noexcept {
        if (data_ != nullptr) {
            ::munmap(const_cast<uint8_t*>(data_), size_);
            data_ = nullptr;
        }
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
        size_ = 0;
        hdr_ = nullptr;
    }

    const IndexHeader& header() const noexcept { return *hdr_; }
    size_t file_size() const noexcept { return size_; }

    const TokenEntry* find_token(std::string_view tok) const noexcept {
        uint64_t lo = 0;
        uint64_t hi = hdr_->num_tokens;
        while (lo < hi) {
            uint64_t mid = lo + ((hi - lo) >> 1);
            const TokenEntry& e = tokens_[mid];
            std::string_view sv(token_strs_ + e.str_offset, e.str_len);
            if (sv < tok) {
                lo = mid + 1;
            } else if (sv > tok) {
                hi = mid;
            } else {
                return &e;
            }
        }
        return nullptr;
    }

    const uint64_t* ids() const noexcept { return ids_; }
    const double* lats() const noexcept { return lats_; }
    const double* lons() const noexcept { return lons_; }
    const float* ux() const noexcept { return ux_; }
    const float* uy() const noexcept { return uy_; }
    const float* uz() const noexcept { return uz_; }
    const CurveNode* global_nodes() const noexcept { return global_nodes_; }
    const uint32_t* postings() const noexcept { return postings_; }
    const CurveNode* token_nodes() const noexcept { return token_nodes_; }

private:
    int fd_ = -1;
    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
    const IndexHeader* hdr_ = nullptr;

    const uint64_t* ids_ = nullptr;
    const double* lats_ = nullptr;
    const double* lons_ = nullptr;
    const float* ux_ = nullptr;
    const float* uy_ = nullptr;
    const float* uz_ = nullptr;
    const CurveNode* global_nodes_ = nullptr;
    const TokenEntry* tokens_ = nullptr;
    const char* token_strs_ = nullptr;
    const uint32_t* postings_ = nullptr;
    const CurveNode* token_nodes_ = nullptr;
};

class QueryEngine {
public:
    explicit QueryEngine(const MappedIndex& idx) : idx_(idx) {
        pq_buf_.reserve(1024);
        dfs_stack_.reserve(256);
        topk_buf_.reserve(256);
    }

    // Executes one query and fills `out_ids` with sorted matching IDs.
    void query(double q_lat, double q_lon, uint64_t k, double radius_m,
               std::string_view token, std::vector<uint64_t>& out_ids) {
        out_ids.clear();
        if (idx_.header().num_points == 0) return;

        if (q_lon == 180.0) q_lon = -180.0;
        Vec3f qu = latlon_to_unit_f(q_lat, q_lon);

        if (token == "-") {
            if (idx_.header().num_global_nodes == 0) return;
            run_tree_query<false>(q_lat, q_lon, qu, k, radius_m,
                                  idx_.global_nodes(), 0, nullptr, out_ids);
        } else {
            const TokenEntry* te = idx_.find_token(token);
            if (!te || te->posting_count == 0) return;

            if (te->tree_root == NO_TREE) {
                run_direct_scan(q_lat, q_lon, qu, k, radius_m,
                                idx_.postings() + te->posting_offset,
                                te->posting_count, out_ids);
            } else {
                run_tree_query<true>(q_lat, q_lon, qu, k, radius_m,
                                     idx_.token_nodes(), te->tree_root,
                                     idx_.postings(), out_ids);
            }
        }
    }

private:
    const MappedIndex& idx_;
    std::vector<NodeVisit> pq_buf_;
    std::vector<uint32_t> dfs_stack_;
    std::vector<Candidate> topk_buf_;

    void run_direct_scan(double q_lat, double q_lon, const Vec3f& qu,
                         uint64_t k, double radius_m,
                         const uint32_t* posts, uint32_t count,
                         std::vector<uint64_t>& out_ids) {
        const uint64_t* ids = idx_.ids();
        const double* lats = idx_.lats();
        const double* lons = idx_.lons();
        const float* ux = idx_.ux();
        const float* uy = idx_.uy();
        const float* uz = idx_.uz();

        const bool has_radius = (radius_m >= 0.0);
        const float chord2_lim = has_radius ? dist_m_to_chord2_upper(radius_m) : 5.0f;

        topk_buf_.clear();
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t pi = posts[i];
            if (has_radius) {
                float dx = ux[pi] - qu.x;
                float dy = uy[pi] - qu.y;
                float dz = uz[pi] - qu.z;
                if (dx * dx + dy * dy + dz * dz > chord2_lim) continue;
            }
            double d = exact_distance(q_lat, q_lon, lats[pi], lons[pi]);
            if (has_radius && d > radius_m) continue;
            topk_buf_.push_back({d, ids[pi]});
        }

        if (k > 0 && topk_buf_.size() > k) {
            std::partial_sort(topk_buf_.begin(), topk_buf_.begin() + k, topk_buf_.end());
            topk_buf_.resize(k);
        } else {
            std::sort(topk_buf_.begin(), topk_buf_.end());
        }

        out_ids.reserve(topk_buf_.size());
        for (const auto& c : topk_buf_) out_ids.push_back(c.id);
    }

    template <bool UsePostings>
    void run_tree_query(double q_lat, double q_lon, const Vec3f& qu,
                        uint64_t k, double radius_m,
                        const CurveNode* nodes, uint32_t root_idx,
                        const uint32_t* postings,
                        std::vector<uint64_t>& out_ids) {
        const uint64_t* ids = idx_.ids();
        const double* lats = idx_.lats();
        const double* lons = idx_.lons();
        const float* ux = idx_.ux();
        const float* uy = idx_.uy();
        const float* uz = idx_.uz();

        const bool has_radius = (radius_m >= 0.0);
        const float qx = qu.x, qy = qu.y, qz = qu.z;

        // Fast path: k == 0 (unlimited results, DFS traversal without heap overhead)
        if (k == 0) {
            float chord2_lim = has_radius ? dist_m_to_chord2_upper(radius_m) : 5.0f;
            topk_buf_.clear();
            dfs_stack_.clear();

            if (!has_radius || nodes[root_idx].box.min_dist2(qx, qy, qz) <= chord2_lim) {
                dfs_stack_.push_back(root_idx);
            }

            while (!dfs_stack_.empty()) {
                uint32_t ni = dfs_stack_.back();
                dfs_stack_.pop_back();
                const CurveNode& node = nodes[ni];

                if (node.is_leaf()) {
                    uint32_t start = node.first;
                    uint32_t cnt = node.count();
                    for (uint32_t j = 0; j < cnt; ++j) {
                        uint32_t pi = UsePostings ? postings[start + j] : (start + j);
                        if (has_radius) {
                            float dx = ux[pi] - qx;
                            float dy = uy[pi] - qy;
                            float dz = uz[pi] - qz;
                            if (dx * dx + dy * dy + dz * dz > chord2_lim) continue;
                        }
                        double d = exact_distance(q_lat, q_lon, lats[pi], lons[pi]);
                        if (has_radius && d > radius_m) continue;
                        topk_buf_.push_back({d, ids[pi]});
                    }
                } else {
                    uint32_t first = node.first;
                    uint32_t nkids = node.count();
                    for (uint32_t c = 0; c < nkids; ++c) {
                        uint32_t ci = first + c;
                        if (!has_radius || nodes[ci].box.min_dist2(qx, qy, qz) <= chord2_lim) {
                            dfs_stack_.push_back(ci);
                        }
                    }
                }
            }

            std::sort(topk_buf_.begin(), topk_buf_.end());
            out_ids.reserve(topk_buf_.size());
            for (const auto& c : topk_buf_) out_ids.push_back(c.id);
            return;
        }

        // Best-first branch-and-bound for k > 0
        double worst_d = has_radius ? radius_m : (MAX_EARTH_DIST_M + 1.0);
        float chord2_lim = has_radius ? dist_m_to_chord2_upper(radius_m) : 5.0f;

        float root_d2 = nodes[root_idx].box.min_dist2(qx, qy, qz);
        if (root_d2 > chord2_lim) return;

        pq_buf_.clear();
        pq_buf_.push_back({root_d2, root_idx});

        topk_buf_.clear();
        auto cmp_min = [](const NodeVisit& a, const NodeVisit& b) { return a.dist2 > b.dist2; };

        while (!pq_buf_.empty()) {
            std::pop_heap(pq_buf_.begin(), pq_buf_.end(), cmp_min);
            NodeVisit cur = pq_buf_.back();
            pq_buf_.pop_back();

            if (cur.dist2 > chord2_lim) break;

            const CurveNode& node = nodes[cur.node_idx];
            if (node.is_leaf()) {
                uint32_t start = node.first;
                uint32_t cnt = node.count();
                for (uint32_t j = 0; j < cnt; ++j) {
                    uint32_t pi = UsePostings ? postings[start + j] : (start + j);
                    float dx = ux[pi] - qx;
                    float dy = uy[pi] - qy;
                    float dz = uz[pi] - qz;
                    if (dx * dx + dy * dy + dz * dz > chord2_lim) continue;

                    double d = exact_distance(q_lat, q_lon, lats[pi], lons[pi]);
                    if (has_radius && d > radius_m) continue;

                    Candidate cand{d, ids[pi]};
                    if (topk_buf_.size() < k) {
                        topk_buf_.push_back(cand);
                        std::push_heap(topk_buf_.begin(), topk_buf_.end());
                        if (topk_buf_.size() == k) {
                            worst_d = std::min(worst_d, topk_buf_.front().dist);
                            chord2_lim = dist_m_to_chord2_upper(worst_d);
                        }
                    } else if (cand < topk_buf_.front()) {
                        std::pop_heap(topk_buf_.begin(), topk_buf_.end());
                        topk_buf_.back() = cand;
                        std::push_heap(topk_buf_.begin(), topk_buf_.end());
                        worst_d = std::min(worst_d, topk_buf_.front().dist);
                        chord2_lim = dist_m_to_chord2_upper(worst_d);
                    }
                }
            } else {
                uint32_t first = node.first;
                uint32_t nkids = node.count();
                for (uint32_t c = 0; c < nkids; ++c) {
                    uint32_t ci = first + c;
                    float cd2 = nodes[ci].box.min_dist2(qx, qy, qz);
                    if (cd2 <= chord2_lim) {
                        pq_buf_.push_back({cd2, ci});
                        std::push_heap(pq_buf_.begin(), pq_buf_.end(), cmp_min);
                    }
                }
            }
        }

        std::sort_heap(topk_buf_.begin(), topk_buf_.end());
        out_ids.reserve(topk_buf_.size());
        for (const auto& c : topk_buf_) out_ids.push_back(c.id);
    }
};

}  // namespace geotrie
