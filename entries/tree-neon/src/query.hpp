#pragma once

#include "format.hpp"
#include "geo.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#define TREE_NEON_SIMD 1
#else
#define TREE_NEON_SIMD 0
#endif

namespace tree_neon {

struct Hit {
    double dist;
    uint64_t id;
};

struct HitWorse {
    // Returns true if a is strictly better than b (so max-heap puts worst at top)
    bool operator()(const Hit& a, const Hit& b) const noexcept {
        return (a.dist < b.dist) || (a.dist == b.dist && a.id < b.id);
    }
};

struct HitAsc {
    bool operator()(const Hit& a, const Hit& b) const noexcept {
        return (a.dist < b.dist) || (a.dist == b.dist && a.id < b.id);
    }
};

struct QueueItem {
    float dist2;
    uint32_t node_idx;
};

struct QueueMin {
    // Min-heap comparator for std::push_heap / std::pop_heap
    bool operator()(const QueueItem& a, const QueueItem& b) const noexcept {
        return a.dist2 > b.dist2;
    }
};

class MappedIndex {
public:
    MappedIndex() = default;
    ~MappedIndex() { close(); }

    MappedIndex(const MappedIndex&) = delete;
    MappedIndex& operator=(const MappedIndex&) = delete;

    bool open(const char* path) {
        fd_ = ::open(path, O_RDONLY);
        if (fd_ < 0) {
            std::fprintf(stderr, "error: cannot open index: %s\n", path);
            return false;
        }
        struct stat st{};
        if (::fstat(fd_, &st) != 0 || st.st_size < static_cast<off_t>(sizeof(IndexHeader))) {
            std::fprintf(stderr, "error: invalid index file size\n");
            close();
            return false;
        }
        size_ = static_cast<size_t>(st.st_size);
        void* p = ::mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd_, 0);
        if (p == MAP_FAILED) {
            std::fprintf(stderr, "error: mmap failed\n");
            close();
            return false;
        }
        base_ = static_cast<const uint8_t*>(p);
        hdr_ = reinterpret_cast<const IndexHeader*>(base_);
        if (std::memcmp(hdr_->magic, INDEX_MAGIC, 8) != 0 || hdr_->version != INDEX_VERSION) {
            std::fprintf(stderr, "error: invalid index header\n");
            close();
            return false;
        }
        if (hdr_->total_file_bytes > size_) {
            std::fprintf(stderr, "error: truncated index file\n");
            close();
            return false;
        }

        ids_u32_ = (hdr_->flags & FLAG_IDS_U32) != 0;
        global_nodes_  = reinterpret_cast<const QBVHNode*>(base_ + hdr_->off_global_nodes);
        global_x_      = reinterpret_cast<const float*>(base_ + hdr_->off_global_x);
        global_y_      = reinterpret_cast<const float*>(base_ + hdr_->off_global_y);
        global_z_      = reinterpret_cast<const float*>(base_ + hdr_->off_global_z);
        exact_lat_     = reinterpret_cast<const double*>(base_ + hdr_->off_exact_lat);
        exact_lon_     = reinterpret_cast<const double*>(base_ + hdr_->off_exact_lon);
        exact_id32_    = reinterpret_cast<const uint32_t*>(base_ + hdr_->off_exact_id);
        exact_id64_    = reinterpret_cast<const uint64_t*>(base_ + hdr_->off_exact_id);
        token_table_   = reinterpret_cast<const TokenEntry*>(base_ + hdr_->off_token_table);
        token_strings_ = reinterpret_cast<const char*>(base_ + hdr_->off_token_strings);
        token_nodes_   = reinterpret_cast<const QBVHNode*>(base_ + hdr_->off_token_nodes);
        token_x_       = reinterpret_cast<const float*>(base_ + hdr_->off_token_x);
        token_y_       = reinterpret_cast<const float*>(base_ + hdr_->off_token_y);
        token_z_       = reinterpret_cast<const float*>(base_ + hdr_->off_token_z);
        token_gidx_    = reinterpret_cast<const uint32_t*>(base_ + hdr_->off_token_gidx);

        pqueue_.reserve(1024);
        stack_.reserve(1024);
        results_.reserve(1024);
        return true;
    }

    void close() {
        if (base_) {
            ::munmap(const_cast<uint8_t*>(base_), size_);
            base_ = nullptr;
        }
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
        size_ = 0;
        hdr_ = nullptr;
    }

    const TokenEntry* find_token(std::string_view tok) const noexcept {
        if (hdr_->num_tokens == 0) return nullptr;
        uint64_t h = hash_token(tok.data(), tok.size());
        uint32_t mask = hdr_->hash_table_cap - 1;
        uint32_t slot = static_cast<uint32_t>(h & mask);
        while (true) {
            const TokenEntry& e = token_table_[slot];
            if (e.hash == 0) return nullptr;
            if (e.hash == h && e.str_len == tok.size() &&
                std::memcmp(token_strings_ + e.str_off, tok.data(), tok.size()) == 0) {
                return &e;
            }
            slot = (slot + 1) & mask;
        }
    }

    // Execute query and populate `results_` sorted by (distance, id).
    const std::vector<Hit>& query(double qlat, double qlon, uint32_t k, double radius, std::string_view token) {
        results_.clear();
        if (hdr_->num_points == 0) return results_;

        double qxd, qyd, qzd;
        latlon_to_xyz(qlat, qlon, qxd, qyd, qzd);
        float qxf = static_cast<float>(qxd);
        float qyf = static_cast<float>(qyd);
        float qzf = static_cast<float>(qzd);

        const QBVHNode* nodes = nullptr;
        const float* xs = nullptr;
        const float* ys = nullptr;
        const float* zs = nullptr;
        const uint32_t* gidx_map = nullptr; // nullptr means identity (global)
        uint32_t root_node = 0;
        uint32_t flat_start = 0;
        uint32_t flat_count = 0;
        bool use_tree = false;

        if (token.size() == 1 && token[0] == '-') {
            nodes = global_nodes_;
            xs = global_x_;
            ys = global_y_;
            zs = global_z_;
            gidx_map = nullptr;
            if (hdr_->global_root_is_leaf) {
                use_tree = false;
                flat_start = 0;
                flat_count = hdr_->num_points;
            } else {
                use_tree = true;
                root_node = 0;
            }
        } else {
            const TokenEntry* te = find_token(token);
            if (!te) return results_;
            if (te->flags & TOKEN_FLAG_SHARES_GLOBAL) {
                nodes = global_nodes_;
                xs = global_x_;
                ys = global_y_;
                zs = global_z_;
                gidx_map = nullptr;
                if (te->flags & TOKEN_FLAG_HAS_TREE) {
                    use_tree = true;
                    root_node = 0;
                } else {
                    use_tree = false;
                    flat_start = 0;
                    flat_count = hdr_->num_points;
                }
            } else {
                nodes = token_nodes_;
                xs = token_x_;
                ys = token_y_;
                zs = token_z_;
                gidx_map = token_gidx_;
                if (te->flags & TOKEN_FLAG_HAS_TREE) {
                    use_tree = true;
                    root_node = te->root_node;
                } else {
                    use_tree = false;
                    flat_start = te->data_off;
                    flat_count = te->count;
                }
            }
        }

        if (k == 0) {
            run_range(qlat, qlon, qxf, qyf, qzf, radius,
                      nodes, xs, ys, zs, gidx_map, use_tree, root_node, flat_start, flat_count);
        } else {
            run_knn(qlat, qlon, qxf, qyf, qzf, k, radius,
                    nodes, xs, ys, zs, gidx_map, use_tree, root_node, flat_start, flat_count);
        }
        return results_;
    }

private:
    inline uint64_t get_id(uint32_t gidx) const noexcept {
        return ids_u32_ ? static_cast<uint64_t>(exact_id32_[gidx]) : exact_id64_[gidx];
    }

    static inline void eval_node_boxes(const QBVHNode& node,
                                       float qxf, float qyf, float qzf,
                                       float out_d2[4]) noexcept {
#if TREE_NEON_SIMD
        float32x4_t qx = vdupq_n_f32(qxf);
        float32x4_t qy = vdupq_n_f32(qyf);
        float32x4_t qz = vdupq_n_f32(qzf);
        float32x4_t cx = vminq_f32(vmaxq_f32(qx, vld1q_f32(node.min_x)), vld1q_f32(node.max_x));
        float32x4_t cy = vminq_f32(vmaxq_f32(qy, vld1q_f32(node.min_y)), vld1q_f32(node.max_y));
        float32x4_t cz = vminq_f32(vmaxq_f32(qz, vld1q_f32(node.min_z)), vld1q_f32(node.max_z));
        float32x4_t dx = vsubq_f32(qx, cx);
        float32x4_t dy = vsubq_f32(qy, cy);
        float32x4_t dz = vsubq_f32(qz, cz);
        float32x4_t d2 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
        vst1q_f32(out_d2, d2);
#else
        for (int i = 0; i < 4; ++i) {
            float cx = std::min(std::max(qxf, node.min_x[i]), node.max_x[i]);
            float cy = std::min(std::max(qyf, node.min_y[i]), node.max_y[i]);
            float cz = std::min(std::max(qzf, node.min_z[i]), node.max_z[i]);
            float dx = qxf - cx;
            float dy = qyf - cy;
            float dz = qzf - cz;
            out_d2[i] = dx * dx + dy * dy + dz * dz;
        }
#endif
    }

    inline void scan_leaf_range(uint32_t start, uint32_t count,
                                double qlat, double qlon,
                                float qxf, float qyf, float qzf,
                                double radius, float thresh_c2,
                                const float* xs, const float* ys, const float* zs,
                                const uint32_t* gidx_map) {
        uint32_t i = start;
        uint32_t end = start + count;
        bool has_radius = (radius >= 0.0);

#if TREE_NEON_SIMD
        if (has_radius) {
            float32x4_t qx = vdupq_n_f32(qxf);
            float32x4_t qy = vdupq_n_f32(qyf);
            float32x4_t qz = vdupq_n_f32(qzf);
            float32x4_t thr = vdupq_n_f32(thresh_c2);
            for (; i + 4 <= end; i += 4) {
                float32x4_t dx = vsubq_f32(qx, vld1q_f32(xs + i));
                float32x4_t dy = vsubq_f32(qy, vld1q_f32(ys + i));
                float32x4_t dz = vsubq_f32(qz, vld1q_f32(zs + i));
                float32x4_t d2 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
                uint32x4_t mask = vcleq_f32(d2, thr);
                if (vmaxvq_u32(mask) == 0) continue;
                alignas(16) uint32_t m[4];
                vst1q_u32(m, mask);
                for (int lane = 0; lane < 4; ++lane) {
                    if (m[lane]) {
                        uint32_t gidx = gidx_map ? gidx_map[i + lane] : (i + lane);
                        double d = exact_distance(qlat, qlon, exact_lat_[gidx], exact_lon_[gidx]);
                        if (d <= radius) {
                            results_.push_back({d, get_id(gidx)});
                        }
                    }
                }
            }
        }
#endif
        for (; i < end; ++i) {
            if (has_radius) {
                float dx = qxf - xs[i];
                float dy = qyf - ys[i];
                float dz = qzf - zs[i];
                if (dx * dx + dy * dy + dz * dz > thresh_c2) continue;
            }
            uint32_t gidx = gidx_map ? gidx_map[i] : i;
            double d = exact_distance(qlat, qlon, exact_lat_[gidx], exact_lon_[gidx]);
            if (!has_radius || d <= radius) {
                results_.push_back({d, get_id(gidx)});
            }
        }
    }

    inline void scan_leaf_knn(uint32_t start, uint32_t count,
                              double qlat, double qlon,
                              float qxf, float qyf, float qzf,
                              uint32_t k, double radius,
                              double& max_dist, float& thresh_c2,
                              const float* xs, const float* ys, const float* zs,
                              const uint32_t* gidx_map) {
        uint32_t i = start;
        uint32_t end = start + count;
        bool has_radius = (radius >= 0.0);

        auto consider = [&](uint32_t idx) {
            uint32_t gidx = gidx_map ? gidx_map[idx] : idx;
            double d = exact_distance(qlat, qlon, exact_lat_[gidx], exact_lon_[gidx]);
            if (has_radius && d > radius) return;
            uint64_t id = get_id(gidx);
            if (results_.size() < k) {
                results_.push_back({d, id});
                std::push_heap(results_.begin(), results_.end(), HitWorse{});
                if (results_.size() == k) {
                    if (results_[0].dist < max_dist) {
                        max_dist = results_[0].dist;
                        thresh_c2 = dist_to_chord2_upper(max_dist);
                    }
                }
            } else {
                const Hit& worst = results_[0];
                if (d < worst.dist || (d == worst.dist && id < worst.id)) {
                    std::pop_heap(results_.begin(), results_.end(), HitWorse{});
                    results_.back() = {d, id};
                    std::push_heap(results_.begin(), results_.end(), HitWorse{});
                    if (results_[0].dist < max_dist) {
                        max_dist = results_[0].dist;
                        thresh_c2 = dist_to_chord2_upper(max_dist);
                    }
                }
            }
        };

#if TREE_NEON_SIMD
        float32x4_t qx = vdupq_n_f32(qxf);
        float32x4_t qy = vdupq_n_f32(qyf);
        float32x4_t qz = vdupq_n_f32(qzf);
        for (; i + 4 <= end; i += 4) {
            float32x4_t dx = vsubq_f32(qx, vld1q_f32(xs + i));
            float32x4_t dy = vsubq_f32(qy, vld1q_f32(ys + i));
            float32x4_t dz = vsubq_f32(qz, vld1q_f32(zs + i));
            float32x4_t d2 = vfmaq_f32(vfmaq_f32(vmulq_f32(dx, dx), dy, dy), dz, dz);
            float32x4_t thr = vdupq_n_f32(thresh_c2);
            uint32x4_t mask = vcleq_f32(d2, thr);
            if (vmaxvq_u32(mask) == 0) continue;
            alignas(16) uint32_t m[4];
            vst1q_u32(m, mask);
            for (int lane = 0; lane < 4; ++lane) {
                if (m[lane]) {
                    consider(i + lane);
                }
            }
        }
#endif
        for (; i < end; ++i) {
            float dx = qxf - xs[i];
            float dy = qyf - ys[i];
            float dz = qzf - zs[i];
            if (dx * dx + dy * dy + dz * dz <= thresh_c2) {
                consider(i);
            }
        }
    }

    void run_range(double qlat, double qlon, float qxf, float qyf, float qzf,
                   double radius,
                   const QBVHNode* nodes,
                   const float* xs, const float* ys, const float* zs,
                   const uint32_t* gidx_map,
                   bool use_tree, uint32_t root_node,
                   uint32_t flat_start, uint32_t flat_count) {
        float thresh_c2 = (radius >= 0.0) ? dist_to_chord2_upper(radius)
                                          : std::numeric_limits<float>::infinity();
        if (!use_tree) {
            scan_leaf_range(flat_start, flat_count, qlat, qlon, qxf, qyf, qzf,
                            radius, thresh_c2, xs, ys, zs, gidx_map);
        } else {
            stack_.clear();
            stack_.push_back(root_node);
            while (!stack_.empty()) {
                uint32_t ni = stack_.back();
                stack_.pop_back();
                const QBVHNode& node = nodes[ni];
                float d2[4];
                eval_node_boxes(node, qxf, qyf, qzf, d2);
                for (int i = 0; i < 4; ++i) {
                    uint32_t cnt = node.child_count[i];
                    if (cnt == 0 || d2[i] > thresh_c2) continue;
                    if (cnt & CHILD_INTERNAL_BIT) {
                        stack_.push_back(node.child_ref[i]);
                    } else {
                        scan_leaf_range(node.child_ref[i], cnt, qlat, qlon, qxf, qyf, qzf,
                                        radius, thresh_c2, xs, ys, zs, gidx_map);
                    }
                }
            }
        }
        std::sort(results_.begin(), results_.end(), HitAsc{});
    }

    void run_knn(double qlat, double qlon, float qxf, float qyf, float qzf,
                 uint32_t k, double radius,
                 const QBVHNode* nodes,
                 const float* xs, const float* ys, const float* zs,
                 const uint32_t* gidx_map,
                 bool use_tree, uint32_t root_node,
                 uint32_t flat_start, uint32_t flat_count) {
        double max_dist = (radius >= 0.0) ? radius : std::numeric_limits<double>::infinity();
        float thresh_c2 = (radius >= 0.0) ? dist_to_chord2_upper(radius)
                                          : std::numeric_limits<float>::infinity();

        if (!use_tree) {
            scan_leaf_knn(flat_start, flat_count, qlat, qlon, qxf, qyf, qzf,
                          k, radius, max_dist, thresh_c2, xs, ys, zs, gidx_map);
        } else {
            pqueue_.clear();
            pqueue_.push_back({0.0f, root_node});
            while (!pqueue_.empty()) {
                std::pop_heap(pqueue_.begin(), pqueue_.end(), QueueMin{});
                QueueItem cur = pqueue_.back();
                pqueue_.pop_back();
                if (cur.dist2 > thresh_c2) break;

                const QBVHNode& node = nodes[cur.node_idx];
                float d2[4];
                eval_node_boxes(node, qxf, qyf, qzf, d2);

                // Collect valid children within current threshold and sort by ascending d2
                int order[4];
                int nvalid = 0;
                for (int i = 0; i < 4; ++i) {
                    if (node.child_count[i] != 0 && d2[i] <= thresh_c2) {
                        order[nvalid++] = i;
                    }
                }
                for (int a = 1; a < nvalid; ++a) {
                    int key = order[a];
                    int b = a - 1;
                    while (b >= 0 && d2[order[b]] > d2[key]) {
                        order[b + 1] = order[b];
                        --b;
                    }
                    order[b + 1] = key;
                }

                // Scan leaf children immediately to tighten thresh_c2 before pushing internals
                for (int idx = 0; idx < nvalid; ++idx) {
                    int i = order[idx];
                    if (d2[i] > thresh_c2) break;
                    uint32_t cnt = node.child_count[i];
                    if (!(cnt & CHILD_INTERNAL_BIT)) {
                        scan_leaf_knn(node.child_ref[i], cnt, qlat, qlon, qxf, qyf, qzf,
                                      k, radius, max_dist, thresh_c2, xs, ys, zs, gidx_map);
                    }
                }
                for (int idx = 0; idx < nvalid; ++idx) {
                    int i = order[idx];
                    if (d2[i] > thresh_c2) break;
                    uint32_t cnt = node.child_count[i];
                    if (cnt & CHILD_INTERNAL_BIT) {
                        pqueue_.push_back({d2[i], node.child_ref[i]});
                        std::push_heap(pqueue_.begin(), pqueue_.end(), QueueMin{});
                    }
                }
            }
        }
        std::sort(results_.begin(), results_.end(), HitAsc{});
    }

    int fd_ = -1;
    size_t size_ = 0;
    const uint8_t* base_ = nullptr;
    const IndexHeader* hdr_ = nullptr;
    bool ids_u32_ = false;

    const QBVHNode* global_nodes_ = nullptr;
    const float* global_x_ = nullptr;
    const float* global_y_ = nullptr;
    const float* global_z_ = nullptr;
    const double* exact_lat_ = nullptr;
    const double* exact_lon_ = nullptr;
    const uint32_t* exact_id32_ = nullptr;
    const uint64_t* exact_id64_ = nullptr;
    const TokenEntry* token_table_ = nullptr;
    const char* token_strings_ = nullptr;
    const QBVHNode* token_nodes_ = nullptr;
    const float* token_x_ = nullptr;
    const float* token_y_ = nullptr;
    const float* token_z_ = nullptr;
    const uint32_t* token_gidx_ = nullptr;

    std::vector<QueueItem> pqueue_;
    std::vector<uint32_t> stack_;
    std::vector<Hit> results_;
};

} // namespace tree_neon
