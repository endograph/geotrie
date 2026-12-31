#pragma once

#include "geo.hpp"
#include "index_format.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace gt2 {

struct Hit {
    double dist;
    uint64_t id;
};

// Max-heap comparator: worst hit (largest dist, or largest id on tie) on top
struct HitWorse {
    bool operator()(const Hit& a, const Hit& b) const {
        if (a.dist != b.dist) return a.dist < b.dist;
        return a.id < b.id;
    }
};

// Sort comparator: best hit first (smallest dist, then smallest id)
struct HitBetter {
    bool operator()(const Hit& a, const Hit& b) const {
        if (a.dist != b.dist) return a.dist < b.dist;
        return a.id < b.id;
    }
};

struct PqItem {
    double d2;
    int32_t node;
};

struct PqGreater {
    bool operator()(const PqItem& a, const PqItem& b) const {
        return a.d2 > b.d2;
    }
};

class QueryEngine {
public:
    explicit QueryEngine(const std::string& index_path) {
        fd_ = ::open(index_path.c_str(), O_RDONLY);
        if (fd_ < 0) {
            throw std::runtime_error("Cannot open index file: " + index_path);
        }
        struct stat st{};
        if (::fstat(fd_, &st) != 0) {
            ::close(fd_);
            throw std::runtime_error("Cannot stat index file: " + index_path);
        }
        size_ = static_cast<size_t>(st.st_size);
        if (size_ < sizeof(FileHeader)) {
            ::close(fd_);
            throw std::runtime_error("Index file too small");
        }
        void* p = ::mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd_, 0);
        if (p == MAP_FAILED) {
            ::close(fd_);
            throw std::runtime_error("mmap failed");
        }
        base_ = static_cast<const uint8_t*>(p);
        header_ = reinterpret_cast<const FileHeader*>(base_);
        if (std::memcmp(header_->magic, FILE_MAGIC, 8) != 0) {
            ::munmap(p, size_);
            ::close(fd_);
            throw std::runtime_error("Invalid index magic");
        }
        tokens_ = reinterpret_cast<const TokenEntry*>(base_ + header_->token_table_offset);
        token_strings_ = reinterpret_cast<const char*>(base_ + header_->token_strings_offset);

        // Pre-reserve scratch buffers to avoid per-query allocations
        hits_.reserve(256);
        coarse_pq_.reserve(256);
        bvh_pq_.reserve(256);
        stack_.reserve(128);
    }

    ~QueryEngine() {
        if (base_) ::munmap(const_cast<uint8_t*>(base_), size_);
        if (fd_ >= 0) ::close(fd_);
    }

    QueryEngine(const QueryEngine&) = delete;
    QueryEngine& operator=(const QueryEngine&) = delete;

    const FileHeader& header() const { return *header_; }
    size_t file_size() const { return size_; }

    const std::vector<Hit>& query(double lat, double lon, uint64_t k, double radius_m, std::string_view token) {
        hits_.clear();
        if (header_->num_points == 0) return hits_;

        canonicalize_latlon(lat, lon);
        q_lat_ = lat;
        q_lon_ = lon;
        latlon_to_unit_double(lat, lon, qx_, qy_, qz_);
        k_ = k;
        radius_m_ = radius_m;
        max_d2_ = gc_meters_to_max_chord_sq(radius_m);

        if (token == "-") {
            filter_token_ = false;
            target_token_id_ = 0;
            target_mask_bit_ = 0;
            const auto* sh = reinterpret_cast<const SpatialIndexHeader*>(base_ + header_->main_index_offset);
            query_spatial_index(sh);
        } else {
            const TokenEntry* te = find_token(token);
            if (!te) return hits_;
            TokenPlan plan = static_cast<TokenPlan>(te->plan);
            if (plan == TokenPlan::POSTING_FLAT) {
                filter_token_ = false;
                const auto* pts = reinterpret_cast<const PointRecord*>(base_ + te->payload_offset);
                eval_points(pts, 0, static_cast<uint32_t>(te->count));
            } else if (plan == TokenPlan::POSTING_SPATIAL) {
                filter_token_ = false;
                const auto* sh = reinterpret_cast<const SpatialIndexHeader*>(base_ + te->payload_offset);
                query_spatial_index(sh);
            } else {
                filter_token_ = true;
                target_token_id_ = te->token_id;
                target_mask_bit_ = 1ULL << te->mask_bit;
                const auto* sh = reinterpret_cast<const SpatialIndexHeader*>(base_ + header_->main_index_offset);
                query_spatial_index(sh);
            }
        }

        std::sort(hits_.begin(), hits_.end(), HitBetter{});
        return hits_;
    }

private:
    const TokenEntry* find_token(std::string_view tok) const {
        uint64_t lo = 0, hi = header_->num_tokens;
        while (lo < hi) {
            uint64_t mid = lo + (hi - lo) / 2;
            const TokenEntry& te = tokens_[mid];
            std::string_view cur(token_strings_ + te.str_offset, te.str_len);
            if (cur == tok) return &te;
            if (cur < tok) lo = mid + 1;
            else hi = mid;
        }
        return nullptr;
    }

    inline void eval_points(const PointRecord* pts, uint32_t start, uint32_t count) {
        const bool filt = filter_token_;
        const uint32_t tid = target_token_id_;
        const double qx = qx_, qy = qy_, qz = qz_;
        const double qlat = q_lat_, qlon = q_lon_;
        const double rad = radius_m_;
        const uint64_t k = k_;
        double md2 = max_d2_;

        for (uint32_t i = start, end = start + count; i < end; ++i) {
            const PointRecord& p = pts[i];
            if (filt && p.token_id != tid) continue;

            double dx = qx - static_cast<double>(p.x);
            double dy = qy - static_cast<double>(p.y);
            double dz = qz - static_cast<double>(p.z);
            if (dx * dx + dy * dy + dz * dz > md2) continue;

            double d = haversine_distance(qlat, qlon, p.lat, p.lon);
            if (rad >= 0.0 && d > rad) continue;

            if (k == 0) {
                hits_.push_back({d, p.id});
            } else if (hits_.size() < k) {
                hits_.push_back({d, p.id});
                std::push_heap(hits_.begin(), hits_.end(), HitWorse{});
                if (hits_.size() == k) {
                    double cand_d2 = gc_meters_to_max_chord_sq(hits_.front().dist);
                    if (cand_d2 < md2) {
                        md2 = cand_d2;
                        max_d2_ = md2;
                    }
                }
            } else {
                const Hit& worst = hits_.front();
                if (d < worst.dist || (d == worst.dist && p.id < worst.id)) {
                    std::pop_heap(hits_.begin(), hits_.end(), HitWorse{});
                    hits_.back() = {d, p.id};
                    std::push_heap(hits_.begin(), hits_.end(), HitWorse{});
                    double cand_d2 = gc_meters_to_max_chord_sq(hits_.front().dist);
                    if (cand_d2 < md2) {
                        md2 = cand_d2;
                        max_d2_ = md2;
                    }
                }
            }
        }
    }

    void query_region_grid(const PointRecord* pts, const uint8_t* payload) {
        const auto* gh = reinterpret_cast<const GridHeader*>(payload);
        const auto* cells = reinterpret_cast<const GridCell*>(payload + sizeof(GridHeader));
        const uint32_t nu = gh->nu;
        const uint32_t nv = gh->nv;

        double qu = coord_axis_d(qx_, qy_, qz_, gh->axis_u);
        double qv = coord_axis_d(qx_, qy_, qz_, gh->axis_v);

        auto visit_cell = [&](uint32_t iu, uint32_t iv) {
            const GridCell& cell = cells[static_cast<size_t>(iu) * nv + iv];
            if (cell.count == 0) return;
            if (filter_token_ && (cell.token_mask & target_mask_bit_) == 0) return;
            if (cell.aabb.min_dist_sq(qx_, qy_, qz_) > max_d2_) return;
            eval_points(pts, cell.start, cell.count);
        };

        if (k_ == 0) {
            if (radius_m_ < 0.0) {
                for (uint32_t iu = 0; iu < nu; ++iu) {
                    for (uint32_t iv = 0; iv < nv; ++iv) {
                        visit_cell(iu, iv);
                    }
                }
                return;
            }
            double max_chord = std::sqrt(max_d2_) + 1e-5;
            int u_lo = std::clamp(static_cast<int>(std::floor((qu - max_chord - gh->u_min) * gh->inv_du)), 0, static_cast<int>(nu) - 1);
            int u_hi = std::clamp(static_cast<int>(std::floor((qu + max_chord - gh->u_min) * gh->inv_du)), 0, static_cast<int>(nu) - 1);
            int v_lo = std::clamp(static_cast<int>(std::floor((qv - max_chord - gh->v_min) * gh->inv_dv)), 0, static_cast<int>(nv) - 1);
            int v_hi = std::clamp(static_cast<int>(std::floor((qv + max_chord - gh->v_min) * gh->inv_dv)), 0, static_cast<int>(nv) - 1);
            for (int iu = u_lo; iu <= u_hi; ++iu) {
                for (int iv = v_lo; iv <= v_hi; ++iv) {
                    visit_cell(static_cast<uint32_t>(iu), static_cast<uint32_t>(iv));
                }
            }
            return;
        }

        // kNN ring expansion around clamped query cell (cu, cv)
        int cu = std::clamp(static_cast<int>(std::floor((qu - gh->u_min) * gh->inv_du)), 0, static_cast<int>(nu) - 1);
        int cv = std::clamp(static_cast<int>(std::floor((qv - gh->v_min) * gh->inv_dv)), 0, static_cast<int>(nv) - 1);

        int max_ring = std::max(std::max(cu, static_cast<int>(nu) - 1 - cu),
                                std::max(cv, static_cast<int>(nv) - 1 - cv));

        visit_cell(static_cast<uint32_t>(cu), static_cast<uint32_t>(cv));

        const double inf = std::numeric_limits<double>::infinity();
        const double u_min = static_cast<double>(gh->u_min);
        const double v_min = static_cast<double>(gh->v_min);
        const double du = static_cast<double>(gh->du);
        const double dv = static_cast<double>(gh->dv);

        for (int ring = 1; ring <= max_ring; ++ring) {
            double du_lo = (cu - ring >= 0)
                ? std::max(0.0, qu - (u_min + static_cast<double>(cu - ring + 1) * du) - 1e-5)
                : inf;
            double du_hi = (cu + ring < static_cast<int>(nu))
                ? std::max(0.0, (u_min + static_cast<double>(cu + ring) * du) - qu - 1e-5)
                : inf;
            double dv_lo = (cv - ring >= 0)
                ? std::max(0.0, qv - (v_min + static_cast<double>(cv - ring + 1) * dv) - 1e-5)
                : inf;
            double dv_hi = (cv + ring < static_cast<int>(nv))
                ? std::max(0.0, (v_min + static_cast<double>(cv + ring) * dv) - qv - 1e-5)
                : inf;

            double d_ring = std::min(std::min(du_lo, du_hi), std::min(dv_lo, dv_hi));
            if (d_ring * d_ring > max_d2_) break;

            int v_start = std::max(0, cv - ring);
            int v_end = std::min(static_cast<int>(nv) - 1, cv + ring);
            if (cu - ring >= 0) {
                for (int iv = v_start; iv <= v_end; ++iv) visit_cell(static_cast<uint32_t>(cu - ring), static_cast<uint32_t>(iv));
            }
            if (cu + ring < static_cast<int>(nu)) {
                for (int iv = v_start; iv <= v_end; ++iv) visit_cell(static_cast<uint32_t>(cu + ring), static_cast<uint32_t>(iv));
            }

            int u_start = std::max(0, cu - ring + 1);
            int u_end = std::min(static_cast<int>(nu) - 1, cu + ring - 1);
            if (cv - ring >= 0) {
                for (int iu = u_start; iu <= u_end; ++iu) visit_cell(static_cast<uint32_t>(iu), static_cast<uint32_t>(cv - ring));
            }
            if (cv + ring < static_cast<int>(nv)) {
                for (int iu = u_start; iu <= u_end; ++iu) visit_cell(static_cast<uint32_t>(iu), static_cast<uint32_t>(cv + ring));
            }
        }
    }

    void query_region_bvh(const PointRecord* pts, const uint8_t* payload) {
        const auto* bh = reinterpret_cast<const BvhHeader*>(payload);
        if (bh->num_nodes == 0) return;
        const auto* nodes = reinterpret_cast<const BvhNode*>(payload + sizeof(BvhHeader));

        if (k_ == 0) {
            stack_.clear();
            stack_.push_back(0);
            while (!stack_.empty()) {
                int32_t idx = stack_.back();
                stack_.pop_back();
                const BvhNode& node = nodes[idx];
                if (filter_token_ && (node.token_mask & target_mask_bit_) == 0) continue;
                if (node.aabb.min_dist_sq(qx_, qy_, qz_) > max_d2_) continue;
                if (node.left < 0) {
                    eval_points(pts, static_cast<uint32_t>(~node.left), node.right_or_count);
                } else {
                    stack_.push_back(static_cast<int32_t>(node.right_or_count));
                    stack_.push_back(node.left);
                }
            }
            return;
        }

        bvh_pq_.clear();
        double root_d2 = nodes[0].aabb.min_dist_sq(qx_, qy_, qz_);
        if (root_d2 <= max_d2_ && (!filter_token_ || (nodes[0].token_mask & target_mask_bit_) != 0)) {
            bvh_pq_.push_back({root_d2, 0});
        }
        while (!bvh_pq_.empty()) {
            std::pop_heap(bvh_pq_.begin(), bvh_pq_.end(), PqGreater{});
            PqItem cur = bvh_pq_.back();
            bvh_pq_.pop_back();
            if (cur.d2 > max_d2_) break;

            const BvhNode& node = nodes[cur.node];
            if (node.left < 0) {
                eval_points(pts, static_cast<uint32_t>(~node.left), node.right_or_count);
            } else {
                int32_t c0 = node.left;
                int32_t c1 = static_cast<int32_t>(node.right_or_count);
                if (!filter_token_ || (nodes[c0].token_mask & target_mask_bit_) != 0) {
                    double d0 = nodes[c0].aabb.min_dist_sq(qx_, qy_, qz_);
                    if (d0 <= max_d2_) {
                        bvh_pq_.push_back({d0, c0});
                        std::push_heap(bvh_pq_.begin(), bvh_pq_.end(), PqGreater{});
                    }
                }
                if (!filter_token_ || (nodes[c1].token_mask & target_mask_bit_) != 0) {
                    double d1 = nodes[c1].aabb.min_dist_sq(qx_, qy_, qz_);
                    if (d1 <= max_d2_) {
                        bvh_pq_.push_back({d1, c1});
                        std::push_heap(bvh_pq_.begin(), bvh_pq_.end(), PqGreater{});
                    }
                }
            }
        }
    }

    void query_region(const SpatialIndexHeader* sh, const PointRecord* pts, const RegionDesc& desc) {
        LayoutKind kind = static_cast<LayoutKind>(desc.layout_kind);
        if (kind == LayoutKind::FLAT_LEAF) {
            eval_points(pts, desc.point_start, desc.point_count);
        } else if (kind == LayoutKind::GRID_CELLS) {
            const uint8_t* payload = base_ + sh->region_data_offset + desc.payload_offset;
            query_region_grid(pts, payload);
        } else {
            const uint8_t* payload = base_ + sh->region_data_offset + desc.payload_offset;
            query_region_bvh(pts, payload);
        }
    }

    void query_spatial_index(const SpatialIndexHeader* sh) {
        if (sh->num_points == 0 || sh->num_coarse_nodes == 0) return;
        const auto* pts = reinterpret_cast<const PointRecord*>(base_ + sh->points_offset);
        const auto* cnodes = reinterpret_cast<const CoarseNode*>(base_ + sh->coarse_nodes_offset);
        const auto* regions = reinterpret_cast<const RegionDesc*>(base_ + sh->regions_offset);

        if (k_ == 0) {
            std::vector<int32_t> cstack;
            cstack.reserve(64);
            cstack.push_back(0);
            while (!cstack.empty()) {
                int32_t idx = cstack.back();
                cstack.pop_back();
                const CoarseNode& cn = cnodes[idx];
                if (filter_token_ && (cn.token_mask & target_mask_bit_) == 0) continue;
                if (cn.aabb.min_dist_sq(qx_, qy_, qz_) > max_d2_) continue;
                if (cn.left < 0) {
                    query_region(sh, pts, regions[~cn.left]);
                } else {
                    cstack.push_back(cn.right);
                    cstack.push_back(cn.left);
                }
            }
            return;
        }

        coarse_pq_.clear();
        double root_d2 = cnodes[0].aabb.min_dist_sq(qx_, qy_, qz_);
        if (root_d2 <= max_d2_ && (!filter_token_ || (cnodes[0].token_mask & target_mask_bit_) != 0)) {
            coarse_pq_.push_back({root_d2, 0});
        }
        while (!coarse_pq_.empty()) {
            std::pop_heap(coarse_pq_.begin(), coarse_pq_.end(), PqGreater{});
            PqItem cur = coarse_pq_.back();
            coarse_pq_.pop_back();
            if (cur.d2 > max_d2_) break;

            const CoarseNode& cn = cnodes[cur.node];
            if (cn.left < 0) {
                query_region(sh, pts, regions[~cn.left]);
            } else {
                int32_t c0 = cn.left;
                int32_t c1 = cn.right;
                if (!filter_token_ || (cnodes[c0].token_mask & target_mask_bit_) != 0) {
                    double d0 = cnodes[c0].aabb.min_dist_sq(qx_, qy_, qz_);
                    if (d0 <= max_d2_) {
                        coarse_pq_.push_back({d0, c0});
                        std::push_heap(coarse_pq_.begin(), coarse_pq_.end(), PqGreater{});
                    }
                }
                if (!filter_token_ || (cnodes[c1].token_mask & target_mask_bit_) != 0) {
                    double d1 = cnodes[c1].aabb.min_dist_sq(qx_, qy_, qz_);
                    if (d1 <= max_d2_) {
                        coarse_pq_.push_back({d1, c1});
                        std::push_heap(coarse_pq_.begin(), coarse_pq_.end(), PqGreater{});
                    }
                }
            }
        }
    }

    int fd_ = -1;
    size_t size_ = 0;
    const uint8_t* base_ = nullptr;
    const FileHeader* header_ = nullptr;
    const TokenEntry* tokens_ = nullptr;
    const char* token_strings_ = nullptr;

    // Per-query state
    double q_lat_ = 0.0, q_lon_ = 0.0;
    double qx_ = 0.0, qy_ = 0.0, qz_ = 0.0;
    uint64_t k_ = 0;
    double radius_m_ = -1.0;
    double max_d2_ = 5.0;
    bool filter_token_ = false;
    uint32_t target_token_id_ = 0;
    uint64_t target_mask_bit_ = 0;

    // Reusable scratch buffers
    std::vector<Hit> hits_;
    std::vector<PqItem> coarse_pq_;
    std::vector<PqItem> bvh_pq_;
    std::vector<int32_t> stack_;
};

}  // namespace gt2
