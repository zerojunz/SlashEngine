#include "slash/navigation/tiled_navmesh.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <utility>

namespace slash::navigation {
namespace {

constexpr float kEpsilon = 1.0e-5F;
constexpr std::uint64_t kPolyMask = 0xFFFFFFULL;
constexpr std::uint64_t kSlotMask = 0xFFFFFFULL;
constexpr std::uint64_t kGenMask = 0xFFFFULL;

[[nodiscard]] float dist_sq_3d(Vec3 a, Vec3 b) noexcept {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

[[nodiscard]] float dist_3d(Vec3 a, Vec3 b) noexcept {
    return std::sqrt(dist_sq_3d(a, b));
}

[[nodiscard]] bool aabb_overlaps(Vec3 a_min, Vec3 a_max, Vec3 b_min, Vec3 b_max) noexcept {
    return a_min.x <= b_max.x && a_max.x >= b_min.x && a_min.y <= b_max.y && a_max.y >= b_min.y &&
           a_min.z <= b_max.z && a_max.z >= b_min.z;
}

[[nodiscard]] float point_to_aabb_dist_sq(Vec3 p, Vec3 bmin, Vec3 bmax) noexcept {
    const float cx = std::clamp(p.x, bmin.x, bmax.x);
    const float cy = std::clamp(p.y, bmin.y, bmax.y);
    const float cz = std::clamp(p.z, bmin.z, bmax.z);
    return dist_sq_3d(p, {cx, cy, cz});
}

[[nodiscard]] bool is_finite_vec(Vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] Vec3 closest_point_on_segment(Vec3 p, Vec3 a, Vec3 b) noexcept {
    const Vec3 ab{b.x - a.x, b.y - a.y, b.z - a.z};
    const real_t len2 = ab.x * ab.x + ab.y * ab.y + ab.z * ab.z;
    if (len2 <= static_cast<real_t>(kEpsilon * kEpsilon)) {
        return a;
    }
    const real_t t = std::clamp<real_t>(
        ((p.x - a.x) * ab.x + (p.y - a.y) * ab.y + (p.z - a.z) * ab.z) / len2, 0.0, 1.0);
    return {a.x + ab.x * t, a.y + ab.y * t, a.z + ab.z * t};
}

[[nodiscard]] bool point_in_poly_xz(Vec3 p, const std::vector<Vec3>& verts,
                                    const std::vector<std::uint32_t>& indices) noexcept {
    const std::size_t n = indices.size();
    if (n < 3U) {
        return false;
    }
    bool inside = false;
    for (std::size_t i = 0U, j = n - 1U; i < n; j = i++) {
        const Vec3 vi = verts[indices[i]];
        const Vec3 vj = verts[indices[j]];
        const bool straddles = (vi.z > p.z) != (vj.z > p.z);
        if (straddles) {
            const real_t x_intersect = vj.x + ((p.z - vj.z) * (vi.x - vj.x)) / (vi.z - vj.z);
            if (p.x < x_intersect) {
                inside = !inside;
            }
        }
    }
    return inside;
}

[[nodiscard]] Vec3 closest_point_on_poly(Vec3 p, const std::vector<Vec3>& verts,
                                         const NavTilePoly& poly) noexcept {
    if (poly.indices.size() < 3U) {
        return poly.centroid;
    }
    if (point_in_poly_xz(p, verts, poly.indices)) {
        return {p.x, poly.centroid.y, p.z};
    }
    Vec3 best = verts[poly.indices[0]];
    float best_d2 = dist_sq_3d(p, best);
    const std::size_t n = poly.indices.size();
    for (std::size_t i = 0U; i < n; ++i) {
        const Vec3 a = verts[poly.indices[i]];
        const Vec3 b = verts[poly.indices[(i + 1U) % n]];
        const Vec3 cand = closest_point_on_segment(p, a, b);
        const float d2 = dist_sq_3d(p, cand);
        if (d2 < best_d2) {
            best_d2 = d2;
            best = cand;
        }
    }
    return best;
}

[[nodiscard]] bool filter_allows(const NavTilePoly& poly, const NavQueryFilter& filter) noexcept {
    if (poly.carved) {
        return false;
    }
    if ((poly.flags & filter.exclude_flags) != 0U) {
        return false;
    }
    return (poly.flags & filter.include_flags) != 0U;
}

[[nodiscard]] bool obstacle_bounds(const DynamicObstacle& obs, Vec3& out_min,
                                   Vec3& out_max) noexcept {
    if (!obs.active) {
        return false;
    }
    if (obs.shape == ObstacleShape::Cylinder) {
        const float r = std::max(obs.radius, 0.0F);
        const float hh = std::max(obs.height, 0.0F) * 0.5F;
        out_min = {obs.center.x - r, obs.center.y - hh, obs.center.z - r};
        out_max = {obs.center.x + r, obs.center.y + hh, obs.center.z + r};
    } else {
        const real_t hx = std::max<real_t>(obs.half_extents.x, 0.0);
        const real_t hy = std::max<real_t>(obs.half_extents.y, 0.0);
        const real_t hz = std::max<real_t>(obs.half_extents.z, 0.0);
        out_min = {obs.center.x - hx, obs.center.y - hy, obs.center.z - hz};
        out_max = {obs.center.x + hx, obs.center.y + hy, obs.center.z + hz};
    }
    return true;
}

[[nodiscard]] bool obstacle_carves_poly(const DynamicObstacle& obs, const NavTilePoly& poly,
                                        float agent_radius) noexcept {
    Vec3 omin;
    Vec3 omax;
    if (!obstacle_bounds(obs, omin, omax)) {
        return false;
    }
    const float pad = std::max(agent_radius, 0.0F);
    const Vec3 exp_min{omin.x - pad, omin.y - 0.1F, omin.z - pad};
    const Vec3 exp_max{omax.x + pad, omax.y + 0.1F, omax.z + pad};
    if (!aabb_overlaps(exp_min, exp_max, poly.bounds_min, poly.bounds_max)) {
        return false;
    }
    if (obs.shape == ObstacleShape::Cylinder) {
        const float dx = poly.centroid.x - obs.center.x;
        const float dz = poly.centroid.z - obs.center.z;
        const float r = std::max(obs.radius, 0.0F) + pad;
        return (dx * dx + dz * dz) <= (r * r);
    }
    return poly.centroid.x >= exp_min.x && poly.centroid.x <= exp_max.x &&
           poly.centroid.z >= exp_min.z && poly.centroid.z <= exp_max.z;
}

[[nodiscard]] float tri_area_2d(Vec3 a, Vec3 b, Vec3 c) noexcept {
    return (b.x - a.x) * (c.z - a.z) - (c.x - a.x) * (b.z - a.z);
}

[[nodiscard]] std::vector<Vec3>
string_pull_funnel(Vec3 start, Vec3 goal, const std::vector<std::pair<Vec3, Vec3>>& portals) {
    std::vector<Vec3> path;
    path.push_back(start);
    if (portals.empty()) {
        if (dist_sq_3d(start, goal) > kEpsilon * kEpsilon) {
            path.push_back(goal);
        }
        return path;
    }

    std::vector<std::pair<Vec3, Vec3>> list = portals;
    list.emplace_back(goal, goal);

    Vec3 portal_apex = start;
    Vec3 portal_left = start;
    Vec3 portal_right = start;
    std::size_t apex_idx = 0U;
    std::size_t left_idx = 0U;
    std::size_t right_idx = 0U;

    for (std::size_t i = 0U; i < list.size(); ++i) {
        const Vec3 left = list[i].first;
        const Vec3 right = list[i].second;

        if (tri_area_2d(portal_apex, portal_right, right) <= 0.0F) {
            if (dist_sq_3d(portal_apex, portal_right) <= kEpsilon * kEpsilon ||
                tri_area_2d(portal_apex, portal_left, right) > 0.0F) {
                portal_right = right;
                right_idx = i;
            } else {
                if (dist_sq_3d(path.back(), portal_left) > kEpsilon * kEpsilon) {
                    path.push_back(portal_left);
                }
                portal_apex = portal_left;
                apex_idx = left_idx;
                portal_left = portal_apex;
                portal_right = portal_apex;
                left_idx = apex_idx;
                right_idx = apex_idx;
                i = apex_idx;
                continue;
            }
        }

        if (tri_area_2d(portal_apex, portal_left, left) >= 0.0F) {
            if (dist_sq_3d(portal_apex, portal_left) <= kEpsilon * kEpsilon ||
                tri_area_2d(portal_apex, portal_right, left) < 0.0F) {
                portal_left = left;
                left_idx = i;
            } else {
                if (dist_sq_3d(path.back(), portal_right) > kEpsilon * kEpsilon) {
                    path.push_back(portal_right);
                }
                portal_apex = portal_right;
                apex_idx = right_idx;
                portal_left = portal_apex;
                portal_right = portal_apex;
                left_idx = apex_idx;
                right_idx = apex_idx;
                i = apex_idx;
                continue;
            }
        }
    }

    if (dist_sq_3d(path.back(), goal) > kEpsilon * kEpsilon) {
        path.push_back(goal);
    }
    return path;
}

}

TiledNavMesh::TiledNavMesh(float tile_size, float portal_weld_epsilon) noexcept
    : tile_size_((std::isfinite(tile_size) && tile_size > 0.5F) ? tile_size : 32.0F),
      portal_weld_epsilon_((std::isfinite(portal_weld_epsilon) && portal_weld_epsilon > 1.0e-4F)
                               ? portal_weld_epsilon
                               : 0.05F) {
    layers_.push_back({.layer = 0, .agent_radius = 0.5F, .agent_height = 1.8F});
}

void TiledNavMesh::add_layer(const NavLayerConfig& config) {
    NavLayerConfig clean = config;
    if (!std::isfinite(clean.agent_radius) || clean.agent_radius < 0.0F) {
        clean.agent_radius = 0.5F;
    }
    bool updated = false;
    for (NavLayerConfig& existing : layers_) {
        if (existing.layer == clean.layer) {
            existing = clean;
            updated = true;
            break;
        }
    }
    if (!updated) {
        layers_.push_back(clean);
    }
    std::sort(layers_.begin(), layers_.end(), [](const NavLayerConfig& a, const NavLayerConfig& b) {
        if (a.agent_radius != b.agent_radius) {
            return a.agent_radius < b.agent_radius;
        }
        return a.layer < b.layer;
    });
}

std::int32_t TiledNavMesh::find_layer_for_radius(float agent_radius) const noexcept {
    if (layers_.empty()) {
        return 0;
    }
    std::int32_t best_layer = layers_.back().layer;
    for (const NavLayerConfig& cfg : layers_) {
        if (cfg.agent_radius >= agent_radius - kEpsilon) {
            return cfg.layer;
        }
        best_layer = cfg.layer;
    }
    return best_layer;
}

NavPolyRef TiledNavMesh::encode_ref(std::uint32_t slot_index, std::uint32_t poly_index,
                                    std::uint16_t generation) noexcept {
    const auto gen = static_cast<std::uint64_t>(generation == 0U ? 1U : generation);
    return ((gen & kGenMask) << 48U) |
           ((static_cast<std::uint64_t>(slot_index) & kSlotMask) << 24U) |
           (static_cast<std::uint64_t>(poly_index) & kPolyMask);
}

void TiledNavMesh::decode_ref(NavPolyRef ref, std::uint32_t& slot_index, std::uint32_t& poly_index,
                              std::uint16_t& generation) noexcept {
    poly_index = static_cast<std::uint32_t>(ref & kPolyMask);
    slot_index = static_cast<std::uint32_t>((ref >> 24U) & kSlotMask);
    generation = static_cast<std::uint16_t>((ref >> 48U) & kGenMask);
}

bool TiledNavMesh::is_valid_ref(NavPolyRef ref) const noexcept {
    if (ref == kInvalidPolyRef) {
        return false;
    }
    std::uint32_t slot = 0U;
    std::uint32_t poly = 0U;
    std::uint16_t gen = 0U;
    decode_ref(ref, slot, poly, gen);
    if (slot >= slots_.size()) {
        return false;
    }
    const TileSlot& s = slots_[slot];
    return s.occupied && s.generation == gen && poly < s.tile.polygons.size();
}

Result<NavTile> TiledNavMesh::build_tile_from_mesh(const NavTileCoord& coord,
                                                   const NavigationMesh& mesh) const {
    if (mesh.vertices.empty() || mesh.polygons.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "navigation mesh must have vertices and polygons");
    }
    for (const Vec3& v : mesh.vertices) {
        if (!is_finite_vec(v)) {
            return make_error(ErrorCode::InvalidArgument,
                              "navigation mesh contains non-finite vertex coordinates");
        }
    }
    NavTile tile;
    tile.coord = coord;
    tile.agent_radius = mesh.agent_radius;
    tile.vertices = mesh.vertices;
    tile.polygons.reserve(mesh.polygons.size());

    bool has_bounds = false;
    for (const std::vector<int>& raw_poly : mesh.polygons) {
        if (raw_poly.size() < 3U) {
            continue;
        }
        NavTilePoly poly;
        poly.indices.reserve(raw_poly.size());
        Vec3 pmin{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                  std::numeric_limits<float>::max()};
        Vec3 pmax{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
                  std::numeric_limits<float>::lowest()};
        Vec3 sum{0.0F, 0.0F, 0.0F};
        for (const int idx : raw_poly) {
            if (idx < 0 || static_cast<std::size_t>(idx) >= tile.vertices.size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "navigation polygon vertex index out of range");
            }
            const auto u_idx = static_cast<std::uint32_t>(idx);
            poly.indices.push_back(u_idx);
            const Vec3& v = tile.vertices[u_idx];
            pmin.x = std::min(pmin.x, v.x);
            pmin.y = std::min(pmin.y, v.y);
            pmin.z = std::min(pmin.z, v.z);
            pmax.x = std::max(pmax.x, v.x);
            pmax.y = std::max(pmax.y, v.y);
            pmax.z = std::max(pmax.z, v.z);
            sum.x += v.x;
            sum.y += v.y;
            sum.z += v.z;
        }
        const float inv = 1.0F / static_cast<float>(poly.indices.size());
        poly.centroid = {sum.x * inv, sum.y * inv, sum.z * inv};
        poly.bounds_min = pmin;
        poly.bounds_max = pmax;
        if (!has_bounds) {
            tile.bounds_min = pmin;
            tile.bounds_max = pmax;
            has_bounds = true;
        } else {
            tile.bounds_min.x = std::min(tile.bounds_min.x, pmin.x);
            tile.bounds_min.y = std::min(tile.bounds_min.y, pmin.y);
            tile.bounds_min.z = std::min(tile.bounds_min.z, pmin.z);
            tile.bounds_max.x = std::max(tile.bounds_max.x, pmax.x);
            tile.bounds_max.y = std::max(tile.bounds_max.y, pmax.y);
            tile.bounds_max.z = std::max(tile.bounds_max.z, pmax.z);
        }
        tile.polygons.push_back(std::move(poly));
    }
    if (tile.polygons.empty()) {
        return make_error(ErrorCode::InvalidArgument, "navigation mesh had no valid polygons");
    }
    build_bvh(tile);
    return tile;
}

void TiledNavMesh::build_bvh(NavTile& tile) const {
    tile.bvh.clear();
    if (tile.polygons.empty()) {
        return;
    }
    std::vector<std::int32_t> order(tile.polygons.size());
    for (std::size_t i = 0U; i < tile.polygons.size(); ++i) {
        order[i] = static_cast<std::int32_t>(i);
    }

    auto build_recursive = [&](auto&& self, std::size_t begin, std::size_t end) -> std::int32_t {
        const auto node_idx = static_cast<std::int32_t>(tile.bvh.size());
        tile.bvh.push_back({});

        Vec3 bmin{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                  std::numeric_limits<float>::max()};
        Vec3 bmax{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
                  std::numeric_limits<float>::lowest()};
        for (std::size_t i = begin; i < end; ++i) {
            const NavTilePoly& p = tile.polygons[static_cast<std::size_t>(order[i])];
            bmin.x = std::min(bmin.x, p.bounds_min.x);
            bmin.y = std::min(bmin.y, p.bounds_min.y);
            bmin.z = std::min(bmin.z, p.bounds_min.z);
            bmax.x = std::max(bmax.x, p.bounds_max.x);
            bmax.y = std::max(bmax.y, p.bounds_max.y);
            bmax.z = std::max(bmax.z, p.bounds_max.z);
        }
        tile.bvh[static_cast<std::size_t>(node_idx)].bounds_min = bmin;
        tile.bvh[static_cast<std::size_t>(node_idx)].bounds_max = bmax;

        if (end - begin == 1U) {
            tile.bvh[static_cast<std::size_t>(node_idx)].poly_index = order[begin];
            return node_idx;
        }

        const float ex = bmax.x - bmin.x;
        const float ey = bmax.y - bmin.y;
        const float ez = bmax.z - bmin.z;
        int axis = 0;
        if (ez >= ex && ez >= ey) {
            axis = 2;
        } else if (ey >= ex) {
            axis = 1;
        }

        const std::size_t mid = begin + (end - begin) / 2U;
        std::nth_element(order.begin() + static_cast<std::ptrdiff_t>(begin),
                         order.begin() + static_cast<std::ptrdiff_t>(mid),
                         order.begin() + static_cast<std::ptrdiff_t>(end),
                         [&](std::int32_t a, std::int32_t b) {
                             const Vec3& ca = tile.polygons[static_cast<std::size_t>(a)].centroid;
                             const Vec3& cb = tile.polygons[static_cast<std::size_t>(b)].centroid;
                             if (axis == 0) {
                                 return ca.x < cb.x;
                             }
                             if (axis == 1) {
                                 return ca.y < cb.y;
                             }
                             return ca.z < cb.z;
                         });

        const std::int32_t left = self(self, begin, mid);
        const std::int32_t right = self(self, mid, end);
        tile.bvh[static_cast<std::size_t>(node_idx)].left = left;
        tile.bvh[static_cast<std::size_t>(node_idx)].right = right;
        return node_idx;
    };

    (void)build_recursive(build_recursive, 0U, order.size());
}

void TiledNavMesh::build_intra_tile_links(std::uint32_t slot_index) {
    TileSlot& slot = slots_[slot_index];
    NavTile& tile = slot.tile;
    for (NavTilePoly& poly : tile.polygons) {
        poly.links.clear();
    }

    const float eps2 = portal_weld_epsilon_ * portal_weld_epsilon_;
    const std::size_t n_polys = tile.polygons.size();
    for (std::size_t i = 0U; i < n_polys; ++i) {
        NavTilePoly& pi = tile.polygons[i];
        const std::size_t ei_count = pi.indices.size();
        for (std::size_t j = i + 1U; j < n_polys; ++j) {
            NavTilePoly& pj = tile.polygons[j];
            if (!aabb_overlaps(
                    {pi.bounds_min.x - portal_weld_epsilon_, pi.bounds_min.y - portal_weld_epsilon_,
                     pi.bounds_min.z - portal_weld_epsilon_},
                    {pi.bounds_max.x + portal_weld_epsilon_, pi.bounds_max.y + portal_weld_epsilon_,
                     pi.bounds_max.z + portal_weld_epsilon_},
                    pj.bounds_min, pj.bounds_max)) {
                continue;
            }
            const std::size_t ej_count = pj.indices.size();
            for (std::size_t ei = 0U; ei < ei_count; ++ei) {
                const Vec3 a0 = tile.vertices[pi.indices[ei]];
                const Vec3 a1 = tile.vertices[pi.indices[(ei + 1U) % ei_count]];
                if (dist_sq_3d(a0, a1) <= eps2) {
                    continue;
                }
                for (std::size_t ej = 0U; ej < ej_count; ++ej) {
                    const Vec3 b0 = tile.vertices[pj.indices[ej]];
                    const Vec3 b1 = tile.vertices[pj.indices[(ej + 1U) % ej_count]];
                    if (dist_sq_3d(b0, b1) <= eps2) {
                        continue;
                    }
                    const bool match_rev = dist_sq_3d(a0, b1) <= eps2 && dist_sq_3d(a1, b0) <= eps2;
                    const bool match_fwd = dist_sq_3d(a0, b0) <= eps2 && dist_sq_3d(a1, b1) <= eps2;
                    if (match_rev || match_fwd) {
                        Vec3 i_left = a0;
                        Vec3 i_right = a1;
                        if (tri_area_2d(pi.centroid, i_left, i_right) < 0.0F) {
                            std::swap(i_left, i_right);
                        }
                        Vec3 j_left = b0;
                        Vec3 j_right = b1;
                        if (tri_area_2d(pj.centroid, j_left, j_right) < 0.0F) {
                            std::swap(j_left, j_right);
                        }
                        pi.links.push_back(
                            {.edge_index = static_cast<std::uint32_t>(ei),
                             .target_ref = encode_ref(slot_index, static_cast<std::uint32_t>(j),
                                                      slot.generation),
                             .portal_left = i_left,
                             .portal_right = i_right});
                        pj.links.push_back(
                            {.edge_index = static_cast<std::uint32_t>(ej),
                             .target_ref = encode_ref(slot_index, static_cast<std::uint32_t>(i),
                                                      slot.generation),
                             .portal_left = j_left,
                             .portal_right = j_right});
                    }
                }
            }
        }
    }
}

void TiledNavMesh::stitch_cross_tile_links(std::uint32_t slot_index) {
    TileSlot& slot = slots_[slot_index];
    NavTile& tile = slot.tile;
    const float eps2 = portal_weld_epsilon_ * portal_weld_epsilon_;

    const std::int32_t offsets[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (const auto& off : offsets) {
        const std::int64_t nx64 = static_cast<std::int64_t>(tile.coord.x) + off[0];
        const std::int64_t ny64 = static_cast<std::int64_t>(tile.coord.y) + off[1];
        if (nx64 < std::numeric_limits<std::int32_t>::min() ||
            nx64 > std::numeric_limits<std::int32_t>::max() ||
            ny64 < std::numeric_limits<std::int32_t>::min() ||
            ny64 > std::numeric_limits<std::int32_t>::max()) {
            continue;
        }
        const NavTileCoord ncoord{static_cast<std::int32_t>(nx64), static_cast<std::int32_t>(ny64),
                                  tile.coord.layer};
        const auto nit = coord_to_slot_.find(ncoord);
        if (nit == coord_to_slot_.end()) {
            continue;
        }
        const std::uint32_t nslot_idx = nit->second;
        TileSlot& nslot = slots_[nslot_idx];
        NavTile& ntile = nslot.tile;

        for (std::size_t i = 0U; i < tile.polygons.size(); ++i) {
            NavTilePoly& pi = tile.polygons[i];
            const std::size_t ei_count = pi.indices.size();
            for (std::size_t j = 0U; j < ntile.polygons.size(); ++j) {
                NavTilePoly& pj = ntile.polygons[j];
                if (!aabb_overlaps({pi.bounds_min.x - portal_weld_epsilon_,
                                    pi.bounds_min.y - portal_weld_epsilon_,
                                    pi.bounds_min.z - portal_weld_epsilon_},
                                   {pi.bounds_max.x + portal_weld_epsilon_,
                                    pi.bounds_max.y + portal_weld_epsilon_,
                                    pi.bounds_max.z + portal_weld_epsilon_},
                                   pj.bounds_min, pj.bounds_max)) {
                    continue;
                }
                const std::size_t ej_count = pj.indices.size();
                for (std::size_t ei = 0U; ei < ei_count; ++ei) {
                    const Vec3 a0 = tile.vertices[pi.indices[ei]];
                    const Vec3 a1 = tile.vertices[pi.indices[(ei + 1U) % ei_count]];
                    if (dist_sq_3d(a0, a1) <= eps2) {
                        continue;
                    }
                    for (std::size_t ej = 0U; ej < ej_count; ++ej) {
                        const Vec3 b0 = ntile.vertices[pj.indices[ej]];
                        const Vec3 b1 = ntile.vertices[pj.indices[(ej + 1U) % ej_count]];
                        if (dist_sq_3d(b0, b1) <= eps2) {
                            continue;
                        }
                        const bool match_rev =
                            dist_sq_3d(a0, b1) <= eps2 && dist_sq_3d(a1, b0) <= eps2;
                        const bool match_fwd =
                            dist_sq_3d(a0, b0) <= eps2 && dist_sq_3d(a1, b1) <= eps2;
                        if (match_rev || match_fwd) {
                            Vec3 i_left = a0;
                            Vec3 i_right = a1;
                            if (tri_area_2d(pi.centroid, i_left, i_right) < 0.0F) {
                                std::swap(i_left, i_right);
                            }
                            Vec3 j_left = b0;
                            Vec3 j_right = b1;
                            if (tri_area_2d(pj.centroid, j_left, j_right) < 0.0F) {
                                std::swap(j_left, j_right);
                            }
                            pi.links.push_back(
                                {.edge_index = static_cast<std::uint32_t>(ei),
                                 .target_ref = encode_ref(nslot_idx, static_cast<std::uint32_t>(j),
                                                          nslot.generation),
                                 .portal_left = i_left,
                                 .portal_right = i_right});
                            pj.links.push_back(
                                {.edge_index = static_cast<std::uint32_t>(ej),
                                 .target_ref = encode_ref(slot_index, static_cast<std::uint32_t>(i),
                                                          slot.generation),
                                 .portal_left = j_left,
                                 .portal_right = j_right});
                        }
                    }
                }
            }
        }
    }
}

void TiledNavMesh::unstitch_references_to_slot(std::uint32_t slot_index) {
    for (std::size_t s = 0U; s < slots_.size(); ++s) {
        if (!slots_[s].occupied || s == slot_index) {
            continue;
        }
        for (NavTilePoly& poly : slots_[s].tile.polygons) {
            std::erase_if(poly.links, [slot_index](const NavPortalLink& link) {
                std::uint32_t target_slot = 0U;
                std::uint32_t target_poly = 0U;
                std::uint16_t gen = 0U;
                decode_ref(link.target_ref, target_slot, target_poly, gen);
                return target_slot == slot_index;
            });
        }
    }
}

Result<void> TiledNavMesh::add_tile(NavTile tile) {
    if (tile.vertices.empty() || tile.polygons.empty()) {
        return make_error(ErrorCode::InvalidArgument, "nav tile must not be empty");
    }
    if (tile.bvh.empty()) {
        build_bvh(tile);
    }

    if (const auto existing = coord_to_slot_.find(tile.coord); existing != coord_to_slot_.end()) {
        const std::uint32_t slot_idx = existing->second;
        unstitch_references_to_slot(slot_idx);
        TileSlot& slot = slots_[slot_idx];
        slot.generation = static_cast<std::uint16_t>(slot.generation + 1U);
        if (slot.generation == 0U) {
            slot.generation = 1U;
        }
        tile.generation = slot.generation;
        slot.tile = std::move(tile);
        slot.occupied = true;
        build_intra_tile_links(slot_idx);
        stitch_cross_tile_links(slot_idx);
        apply_obstacles_to_slot(slot_idx);
        return {};
    }

    auto slot_idx = static_cast<std::uint32_t>(slots_.size());
    for (std::size_t i = 0U; i < slots_.size(); ++i) {
        if (!slots_[i].occupied) {
            slot_idx = static_cast<std::uint32_t>(i);
            break;
        }
    }
    if (slot_idx == slots_.size()) {
        slots_.push_back({});
    }

    TileSlot& slot = slots_[slot_idx];
    slot.generation = static_cast<std::uint16_t>(slot.generation + 1U);
    if (slot.generation == 0U) {
        slot.generation = 1U;
    }
    tile.generation = slot.generation;
    const NavTileCoord coord = tile.coord;
    slot.tile = std::move(tile);
    slot.occupied = true;
    coord_to_slot_[coord] = slot_idx;
    ++active_tile_count_;

    build_intra_tile_links(slot_idx);
    stitch_cross_tile_links(slot_idx);
    apply_obstacles_to_slot(slot_idx);
    return {};
}

bool TiledNavMesh::remove_tile(const NavTileCoord& coord) {
    const auto it = coord_to_slot_.find(coord);
    if (it == coord_to_slot_.end()) {
        return false;
    }
    const std::uint32_t slot_idx = it->second;
    unstitch_references_to_slot(slot_idx);
    TileSlot& slot = slots_[slot_idx];
    slot.occupied = false;
    slot.generation = static_cast<std::uint16_t>(slot.generation + 1U);
    if (slot.generation == 0U) {
        slot.generation = 1U;
    }
    slot.tile = {};
    coord_to_slot_.erase(it);
    --active_tile_count_;
    std::erase(dirty_tiles_, coord);
    return true;
}

bool TiledNavMesh::has_tile(const NavTileCoord& coord) const noexcept {
    return coord_to_slot_.contains(coord);
}

void TiledNavMesh::mark_tiles_dirty_for_obstacle(const DynamicObstacle& obstacle) {
    Vec3 omin;
    Vec3 omax;
    DynamicObstacle active_copy = obstacle;
    active_copy.active = true;
    if (!obstacle_bounds(active_copy, omin, omax)) {
        return;
    }
    for (const auto& [coord, slot_idx] : coord_to_slot_) {
        const NavTile& tile = slots_[slot_idx].tile;
        const float pad = std::max(tile.agent_radius, 0.0F) + 0.1F;
        if (aabb_overlaps({omin.x - pad, omin.y - pad, omin.z - pad},
                          {omax.x + pad, omax.y + pad, omax.z + pad}, tile.bounds_min,
                          tile.bounds_max)) {
            if (std::find(dirty_tiles_.begin(), dirty_tiles_.end(), coord) == dirty_tiles_.end()) {
                dirty_tiles_.push_back(coord);
            }
        }
    }
}

void TiledNavMesh::apply_obstacles_to_slot(std::uint32_t slot_index) {
    TileSlot& slot = slots_[slot_index];
    if (!slot.occupied) {
        return;
    }
    NavTile& tile = slot.tile;
    for (NavTilePoly& poly : tile.polygons) {
        poly.carved = false;
        for (const auto& [id, obs] : obstacles_) {
            (void)id;
            if (obstacle_carves_poly(obs, poly, tile.agent_radius)) {
                poly.carved = true;
                break;
            }
        }
    }
}

std::uint32_t TiledNavMesh::add_obstacle(const DynamicObstacle& obstacle) {
    DynamicObstacle copy = obstacle;
    const std::uint32_t id = copy.id != 0U ? copy.id : next_obstacle_id_++;
    if (id >= next_obstacle_id_) {
        next_obstacle_id_ = id + 1U;
    }
    copy.id = id;
    obstacles_[id] = copy;
    mark_tiles_dirty_for_obstacle(copy);
    return id;
}

bool TiledNavMesh::update_obstacle(const DynamicObstacle& obstacle) {
    const auto it = obstacles_.find(obstacle.id);
    if (it == obstacles_.end()) {
        return false;
    }
    mark_tiles_dirty_for_obstacle(it->second);
    it->second = obstacle;
    mark_tiles_dirty_for_obstacle(it->second);
    return true;
}

bool TiledNavMesh::remove_obstacle(std::uint32_t obstacle_id) {
    const auto it = obstacles_.find(obstacle_id);
    if (it == obstacles_.end()) {
        return false;
    }
    const DynamicObstacle prev = it->second;
    obstacles_.erase(it);
    mark_tiles_dirty_for_obstacle(prev);
    return true;
}

std::size_t TiledNavMesh::process_dirty_tiles(std::size_t max_tiles) {
    const std::size_t budget = max_tiles == 0U ? dirty_tiles_.size() : max_tiles;
    std::size_t processed = 0U;
    while (!dirty_tiles_.empty() && processed < budget) {
        const NavTileCoord coord = dirty_tiles_.front();
        dirty_tiles_.erase(dirty_tiles_.begin());
        const auto it = coord_to_slot_.find(coord);
        if (it != coord_to_slot_.end()) {
            apply_obstacles_to_slot(it->second);
            ++processed;
        }
    }
    return processed;
}

NavPointQueryResult TiledNavMesh::find_nearest_poly(const Vec3& point, const Vec3& extents,
                                                    std::int32_t layer,
                                                    const NavQueryFilter& filter) const {
    NavPointQueryResult best;
    if (!is_finite_vec(point) || !is_finite_vec(extents)) {
        return best;
    }
    best.distance_sq = std::numeric_limits<float>::max();

    const Vec3 qmin{point.x - std::fabs(extents.x), point.y - std::fabs(extents.y),
                    point.z - std::fabs(extents.z)};
    const Vec3 qmax{point.x + std::fabs(extents.x), point.y + std::fabs(extents.y),
                    point.z + std::fabs(extents.z)};

    std::vector<std::int32_t> stack;
    stack.reserve(64U);

    for (std::size_t s = 0U; s < slots_.size(); ++s) {
        const TileSlot& slot = slots_[s];
        if (!slot.occupied || slot.tile.coord.layer != layer) {
            continue;
        }
        const NavTile& tile = slot.tile;
        if (!aabb_overlaps(qmin, qmax, tile.bounds_min, tile.bounds_max) || tile.bvh.empty()) {
            continue;
        }

        stack.clear();
        stack.push_back(0);
        while (!stack.empty()) {
            const std::int32_t idx = stack.back();
            stack.pop_back();
            ++best.bvh_nodes_visited;
            const NavTileBvhNode& node = tile.bvh[static_cast<std::size_t>(idx)];
            if (!aabb_overlaps(qmin, qmax, node.bounds_min, node.bounds_max)) {
                continue;
            }
            if (point_to_aabb_dist_sq(point, node.bounds_min, node.bounds_max) > best.distance_sq) {
                continue;
            }
            if (node.poly_index >= 0) {
                const auto p_idx = static_cast<std::uint32_t>(node.poly_index);
                const NavTilePoly& poly = tile.polygons[p_idx];
                if (!filter_allows(poly, filter)) {
                    continue;
                }
                const Vec3 cp = closest_point_on_poly(point, tile.vertices, poly);
                const float d2 = dist_sq_3d(point, cp);
                if (d2 < best.distance_sq) {
                    best.distance_sq = d2;
                    best.nearest_point = cp;
                    best.ref = encode_ref(static_cast<std::uint32_t>(s), p_idx, slot.generation);
                }
            } else {
                if (node.left >= 0 && node.right >= 0) {
                    const float dl = point_to_aabb_dist_sq(
                        point, tile.bvh[static_cast<std::size_t>(node.left)].bounds_min,
                        tile.bvh[static_cast<std::size_t>(node.left)].bounds_max);
                    const float dr = point_to_aabb_dist_sq(
                        point, tile.bvh[static_cast<std::size_t>(node.right)].bounds_min,
                        tile.bvh[static_cast<std::size_t>(node.right)].bounds_max);
                    if (dl < dr) {
                        stack.push_back(node.right);
                        stack.push_back(node.left);
                    } else {
                        stack.push_back(node.left);
                        stack.push_back(node.right);
                    }
                } else if (node.left >= 0) {
                    stack.push_back(node.left);
                } else if (node.right >= 0) {
                    stack.push_back(node.right);
                }
            }
        }
    }

    if (best.ref == kInvalidPolyRef) {
        best.distance_sq = 0.0F;
    }
    return best;
}

std::vector<NavPolyRef> TiledNavMesh::query_polygons(const Vec3& aabb_min, const Vec3& aabb_max,
                                                     std::int32_t layer,
                                                     const NavQueryFilter& filter) const {
    std::vector<NavPolyRef> out;
    if (!is_finite_vec(aabb_min) || !is_finite_vec(aabb_max)) {
        return out;
    }
    const Vec3 qmin{std::min(aabb_min.x, aabb_max.x), std::min(aabb_min.y, aabb_max.y),
                    std::min(aabb_min.z, aabb_max.z)};
    const Vec3 qmax{std::max(aabb_min.x, aabb_max.x), std::max(aabb_min.y, aabb_max.y),
                    std::max(aabb_min.z, aabb_max.z)};

    std::vector<std::int32_t> stack;
    for (std::size_t s = 0U; s < slots_.size(); ++s) {
        const TileSlot& slot = slots_[s];
        if (!slot.occupied || slot.tile.coord.layer != layer) {
            continue;
        }
        const NavTile& tile = slot.tile;
        if (!aabb_overlaps(qmin, qmax, tile.bounds_min, tile.bounds_max) || tile.bvh.empty()) {
            continue;
        }
        stack.clear();
        stack.push_back(0);
        while (!stack.empty()) {
            const std::int32_t idx = stack.back();
            stack.pop_back();
            const NavTileBvhNode& node = tile.bvh[static_cast<std::size_t>(idx)];
            if (!aabb_overlaps(qmin, qmax, node.bounds_min, node.bounds_max)) {
                continue;
            }
            if (node.poly_index >= 0) {
                const auto p_idx = static_cast<std::uint32_t>(node.poly_index);
                if (filter_allows(tile.polygons[p_idx], filter)) {
                    out.push_back(
                        encode_ref(static_cast<std::uint32_t>(s), p_idx, slot.generation));
                }
            } else {
                if (node.left >= 0) {
                    stack.push_back(node.left);
                }
                if (node.right >= 0) {
                    stack.push_back(node.right);
                }
            }
        }
    }
    return out;
}

NavPathResult TiledNavMesh::find_path(const NavPathRequest& request) const {
    NavPathResult result;
    const NavPointQueryResult start_q =
        find_nearest_poly(request.start, request.search_extents, request.layer, request.filter);
    const NavPointQueryResult goal_q =
        find_nearest_poly(request.goal, request.search_extents, request.layer, request.filter);
    if (start_q.ref == kInvalidPolyRef || goal_q.ref == kInvalidPolyRef) {
        return result;
    }

    if (start_q.ref == goal_q.ref) {
        result.found = true;
        result.corridor.push_back(start_q.ref);
        result.points.push_back(start_q.nearest_point);
        if (dist_sq_3d(start_q.nearest_point, goal_q.nearest_point) > kEpsilon * kEpsilon) {
            result.points.push_back(goal_q.nearest_point);
        }
        result.total_cost = dist_3d(start_q.nearest_point, goal_q.nearest_point);
        return result;
    }

    struct OpenNode {
        float f_score = 0.0F;
        float g_cost = 0.0F;
        NavPolyRef ref = kInvalidPolyRef;
        bool operator>(const OpenNode& other) const noexcept { return f_score > other.f_score; }
    };

    auto get_poly = [&](NavPolyRef ref) noexcept -> const NavTilePoly* {
        std::uint32_t s = 0U;
        std::uint32_t p = 0U;
        std::uint16_t g = 0U;
        decode_ref(ref, s, p, g);
        if (s >= slots_.size() || !slots_[s].occupied || slots_[s].generation != g ||
            p >= slots_[s].tile.polygons.size()) {
            return nullptr;
        }
        return &slots_[s].tile.polygons[p];
    };

    std::priority_queue<OpenNode, std::vector<OpenNode>, std::greater<>> open;
    std::unordered_map<NavPolyRef, float> g_score;
    std::unordered_map<NavPolyRef, NavPolyRef> parent;
    std::unordered_map<NavPolyRef, std::pair<Vec3, Vec3>> parent_portal;

    g_score[start_q.ref] = 0.0F;
    open.push({dist_3d(start_q.nearest_point, goal_q.nearest_point), 0.0F, start_q.ref});

    NavPolyRef best_reached = start_q.ref;
    float best_goal_dist = dist_3d(start_q.nearest_point, goal_q.nearest_point);
    bool reached_goal = false;

    while (!open.empty()) {
        const OpenNode cur = open.top();
        open.pop();

        if (cur.ref == goal_q.ref) {
            reached_goal = true;
            best_reached = cur.ref;
            break;
        }

        const NavTilePoly* poly = get_poly(cur.ref);
        if (poly == nullptr) {
            continue;
        }

        const float cur_g = g_score[cur.ref];
        if (cur.g_cost > cur_g + 1.0e-3F) {
            continue;
        }

        for (const NavPortalLink& link : poly->links) {
            const NavTilePoly* nb = get_poly(link.target_ref);
            if (nb == nullptr || !filter_allows(*nb, request.filter)) {
                continue;
            }
            const float step_cost =
                dist_3d(poly->centroid, nb->centroid) * std::max(nb->area_cost, 0.01F);
            const float tentative_g = cur_g + step_cost;
            const auto git = g_score.find(link.target_ref);
            if (git == g_score.end() || tentative_g < git->second) {
                g_score[link.target_ref] = tentative_g;
                parent[link.target_ref] = cur.ref;
                parent_portal[link.target_ref] = {link.portal_left, link.portal_right};
                const float h = dist_3d(nb->centroid, goal_q.nearest_point);
                if (h < best_goal_dist) {
                    best_goal_dist = h;
                    best_reached = link.target_ref;
                }
                open.push({tentative_g + h, tentative_g, link.target_ref});
            }
        }
    }

    if (!reached_goal && best_reached == start_q.ref) {
        return result;
    }

    result.found = true;
    result.partial = !reached_goal;
    result.total_cost = g_score[best_reached];

    std::vector<NavPolyRef> rev_corridor;
    std::vector<std::pair<Vec3, Vec3>> rev_portals;
    NavPolyRef trace = best_reached;
    while (trace != start_q.ref) {
        rev_corridor.push_back(trace);
        if (const auto pit = parent_portal.find(trace); pit != parent_portal.end()) {
            rev_portals.push_back(pit->second);
        }
        const auto parent_it = parent.find(trace);
        if (parent_it == parent.end()) {
            break;
        }
        trace = parent_it->second;
    }
    rev_corridor.push_back(start_q.ref);

    std::reverse(rev_corridor.begin(), rev_corridor.end());
    std::reverse(rev_portals.begin(), rev_portals.end());
    result.corridor = std::move(rev_corridor);

    Vec3 end_pos = goal_q.nearest_point;
    if (!reached_goal) {
        if (const NavTilePoly* last = get_poly(best_reached); last != nullptr) {
            end_pos = last->centroid;
        }
    }
    result.points = string_pull_funnel(start_q.nearest_point, end_pos, rev_portals);
    return result;
}

std::vector<NavPathResult>
TiledNavMesh::find_paths_batch(const std::vector<NavPathRequest>& requests,
                               jobs::Pool* pool) const {
    std::vector<NavPathResult> results(requests.size());
    if (requests.empty()) {
        return results;
    }
    if (pool == nullptr || pool->thread_count() <= 0 || requests.size() == 1U) {
        for (std::size_t i = 0U; i < requests.size(); ++i) {
            results[i] = find_path(requests[i]);
        }
        return results;
    }
    pool->parallel_for(requests.size(),
                       [&](std::size_t idx) { results[idx] = find_path(requests[idx]); });
    return results;
}

NavCrowd::NavCrowd(const TiledNavMesh* navmesh, std::size_t max_agents) noexcept
    : navmesh_(navmesh), max_agents_(max_agents) {}

std::uint32_t NavCrowd::add_agent(const CrowdAgentParams& params) {
    if (agents_.size() >= max_agents_) {
        return 0U;
    }
    CrowdAgentState st;
    st.id = next_agent_id_++;
    st.params = params;
    st.arrived = !params.has_target;
    agents_.push_back(std::move(st));
    return agents_.back().id;
}

bool NavCrowd::remove_agent(std::uint32_t agent_id) {
    const auto it = std::find_if(agents_.begin(), agents_.end(),
                                 [agent_id](const CrowdAgentState& a) { return a.id == agent_id; });
    if (it == agents_.end()) {
        return false;
    }
    agents_.erase(it);
    return true;
}

bool NavCrowd::set_agent_target(std::uint32_t agent_id, const Vec3& target) {
    for (CrowdAgentState& a : agents_) {
        if (a.id == agent_id) {
            a.params.target = target;
            a.params.has_target = true;
            a.arrived = false;
            a.path.clear();
            a.waypoint_index = 0U;
            if (navmesh_ != nullptr) {
                NavPathRequest req;
                req.start = a.params.position;
                req.goal = target;
                req.layer = a.params.layer;
                const NavPathResult res = navmesh_->find_path(req);
                if (res.found) {
                    a.path = res.points;
                    a.waypoint_index = a.path.size() > 1U ? 1U : 0U;
                }
            }
            return true;
        }
    }
    return false;
}

const CrowdAgentState* NavCrowd::agent(std::uint32_t agent_id) const noexcept {
    for (const CrowdAgentState& a : agents_) {
        if (a.id == agent_id) {
            return &a;
        }
    }
    return nullptr;
}

void NavCrowd::step(float dt_seconds, jobs::Pool* pool) {
    if (!std::isfinite(dt_seconds) || dt_seconds <= 0.0F || agents_.empty()) {
        return;
    }
    const std::size_t count = agents_.size();
    std::vector<Vec3> desired_vel(count, {0.0F, 0.0F, 0.0F});
    std::vector<std::uint8_t> next_arrived(count, 0U);
    std::vector<std::size_t> next_waypoint(count, 0U);

    auto compute_agent = [&](std::size_t i) {
        const CrowdAgentState& a = agents_[i];
        next_waypoint[i] = a.waypoint_index;
        next_arrived[i] = a.arrived ? 1U : 0U;
        if (!a.params.has_target || a.arrived) {
            return;
        }

        Vec3 goal = a.params.target;
        if (!a.path.empty() && next_waypoint[i] < a.path.size()) {
            goal = a.path[next_waypoint[i]];
            while (next_waypoint[i] + 1U < a.path.size() &&
                   dist_3d(a.params.position, goal) < std::max(a.params.radius, 0.25F)) {
                ++next_waypoint[i];
                goal = a.path[next_waypoint[i]];
            }
        }

        const Vec3 to_goal{goal.x - a.params.position.x, 0.0F, goal.z - a.params.position.z};
        const float dist = std::sqrt(to_goal.x * to_goal.x + to_goal.z * to_goal.z);
        if (dist <= std::max(a.params.radius * 0.5F, 0.1F)) {
            next_arrived[i] = 1U;
            desired_vel[i] = {0.0F, 0.0F, 0.0F};
            return;
        }

        const float speed = std::min(a.params.max_speed, dist / std::max(dt_seconds, 0.05F));
        const Vec3 pref{to_goal.x / dist * speed, 0.0F, to_goal.z / dist * speed};

        Vec3 avoid{0.0F, 0.0F, 0.0F};
        for (std::size_t j = 0U; j < count; ++j) {
            if (j == i) {
                continue;
            }
            const CrowdAgentState& b = agents_[j];
            const double dx_d =
                static_cast<double>(a.params.position.x) - static_cast<double>(b.params.position.x);
            const double dz_d =
                static_cast<double>(a.params.position.z) - static_cast<double>(b.params.position.z);
            const auto dx = static_cast<float>(dx_d);
            const auto dz = static_cast<float>(dz_d);
            const float d = std::sqrt(dx * dx + dz * dz);
            const float min_r = std::max(a.params.radius + b.params.radius, 0.1F);
            const float combined_r = min_r * 2.5F;
            if (d < combined_r && d > kEpsilon) {
                const float nx = dx / d;
                const float nz = dz / d;
                const float prox = (combined_r - d) / combined_r;
                const float push = prox * a.params.max_speed * a.params.separation_weight;
                avoid.x += nx * push;
                avoid.z += nz * push;
                const float closing = -(pref.x * nx + pref.z * nz);
                if (closing > 0.0F) {
                    const float side_x = -nz;
                    const float side_z = nx;
                    const float sidestep = prox * a.params.max_speed * 1.25F;
                    avoid.x += side_x * sidestep;
                    avoid.z += side_z * sidestep;
                }
            } else if (d <= kEpsilon) {
                const float side = (a.id < b.id) ? -1.0F : 1.0F;
                avoid.z += side * a.params.max_speed;
            }
        }

        Vec3 v{pref.x + avoid.x, 0.0F, pref.z + avoid.z};
        const float v_len = std::sqrt(v.x * v.x + v.z * v.z);
        if (v_len > a.params.max_speed && v_len > kEpsilon) {
            const float s = a.params.max_speed / v_len;
            v.x *= s;
            v.z *= s;
        }
        desired_vel[i] = v;
    };

    if (pool != nullptr && pool->thread_count() > 0 && count > 1U) {
        pool->parallel_for(count, compute_agent);
    } else {
        for (std::size_t i = 0U; i < count; ++i) {
            compute_agent(i);
        }
    }

    for (std::size_t i = 0U; i < count; ++i) {
        CrowdAgentState& a = agents_[i];
        a.waypoint_index = next_waypoint[i];
        a.arrived = next_arrived[i] != 0U;
        const Vec3 dv{desired_vel[i].x - a.params.velocity.x, 0.0F,
                      desired_vel[i].z - a.params.velocity.z};
        const float dv_len = std::sqrt(dv.x * dv.x + dv.z * dv.z);
        const float max_dv = std::max(a.params.max_acceleration, 0.1F) * dt_seconds;
        if (dv_len > max_dv && dv_len > kEpsilon) {
            const float s = max_dv / dv_len;
            a.params.velocity.x += dv.x * s;
            a.params.velocity.z += dv.z * s;
        } else {
            a.params.velocity.x = desired_vel[i].x;
            a.params.velocity.z = desired_vel[i].z;
        }
        a.params.position.x += a.params.velocity.x * dt_seconds;
        a.params.position.z += a.params.velocity.z * dt_seconds;
    }
}

}
