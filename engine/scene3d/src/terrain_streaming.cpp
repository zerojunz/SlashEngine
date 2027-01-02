#include "slash/scene3d/terrain_streaming.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace slash::scene3d {

namespace {

[[nodiscard]] float clamp01(float v) noexcept {
    if (!std::isfinite(v)) {
        return 0.0F;
    }
    return std::clamp(v, 0.0F, 1.0F);
}

[[nodiscard]] float smoothstep01(float t) noexcept {
    const float c = clamp01(t);
    return c * c * (3.0F - 2.0F * c);
}

[[nodiscard]] std::uint8_t to_u8(float v) noexcept {
    const float scaled = clamp01(v) * 255.0F + 0.5F;
    return static_cast<std::uint8_t>(std::clamp(scaled, 0.0F, 255.0F));
}

[[nodiscard]] std::optional<std::int32_t> floor_to_i32(double v) noexcept {
    if (!std::isfinite(v)) {
        return std::nullopt;
    }
    const double f = std::floor(v);
    if (f < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
        f > static_cast<double>(std::numeric_limits<std::int32_t>::max())) {
        return std::nullopt;
    }
    return static_cast<std::int32_t>(f);
}

[[nodiscard]] float dist_sq_point_segment_xz(float px, float pz, const Vec3& a, const Vec3& b,
                                             float& out_y) noexcept {
    const double ax = a.x;
    const double ay = a.y;
    const double az = a.z;
    const double bx = b.x;
    const double by = b.y;
    const double bz = b.z;
    const double abx = bx - ax;
    const double abz = bz - az;
    const double len_sq = abx * abx + abz * abz;
    double t = 0.0;
    if (len_sq > 1.0e-8) {
        t = ((static_cast<double>(px) - ax) * abx + (static_cast<double>(pz) - az) * abz) / len_sq;
        t = std::clamp(t, 0.0, 1.0);
    }
    const double cx = ax + abx * t;
    const double cz = az + abz * t;
    out_y = static_cast<float>(ay + (by - ay) * t);
    const double dx = static_cast<double>(px) - cx;
    const double dz = static_cast<double>(pz) - cz;
    return static_cast<float>(dx * dx + dz * dz);
}

[[nodiscard]] std::array<float, 3> triplanar_sample(const RvtBiomeLayer& layer, float wx, float wy,
                                                    float wz, const Vec3& normal) noexcept {
    const float nx = std::fabs(slash::to_float(normal.x));
    const float ny = std::fabs(slash::to_float(normal.y));
    const float nz = std::fabs(slash::to_float(normal.z));
    const float wx_w = nx * nx;
    const float wy_w = ny * ny;
    const float wz_w = nz * nz;
    const float sum = wx_w + wy_w + wz_w;
    if (sum <= 1.0e-6F) {
        return layer.albedo;
    }
    const float inv = 1.0F / sum;
    const float scale =
        std::isfinite(layer.uv_scale) && layer.uv_scale > 0.0F ? layer.uv_scale : 0.25F;
    const Vec2f sx = slash::cos_sin((wz + wy) * scale);
    const Vec2f sy = slash::cos_sin((wx + wz) * scale);
    const Vec2f sz = slash::cos_sin((wx + wy) * scale);
    const float mod = 0.92F + 0.08F * ((wx_w * sx.x + wy_w * sy.x + wz_w * sz.x) * inv);
    return {clamp01(layer.albedo[0] * mod), clamp01(layer.albedo[1] * mod),
            clamp01(layer.albedo[2] * mod)};
}

void visit_cdlod_node(const TerrainTile& t, const Vec3& viewer, float range0, int ox, int oz,
                      int span_x, int span_z, int lod, std::vector<CdlodNode>& out) {
    const double inv_cells = 1.0 / static_cast<double>(std::max(t.resolution - 1, 1));
    const double tile_w = t.world_size;
    const double wx0 =
        static_cast<double>(t.coord.tx) * tile_w + static_cast<double>(ox) * inv_cells * tile_w;
    const double wz0 =
        static_cast<double>(t.coord.tz) * tile_w + static_cast<double>(oz) * inv_cells * tile_w;
    const double wx1 = wx0 + static_cast<double>(span_x) * inv_cells * tile_w;
    const double wz1 = wz0 + static_cast<double>(span_z) * inv_cells * tile_w;

    const double vx = viewer.x;
    const double vy = viewer.y;
    const double vz = viewer.z;
    const double cx = std::clamp(vx, wx0, wx1);
    const double cy =
        std::clamp(vy, static_cast<double>(t.min_height), static_cast<double>(t.max_height));
    const double cz = std::clamp(vz, wz0, wz1);
    const double dx = vx - cx;
    const double dy = vy - cy;
    const double dz = vz - cz;
    const auto dist = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));

    const float lod_range = range0 * static_cast<float>(1 << lod);
    if (lod > 0 && span_x >= 2 && span_z >= 2 &&
        dist < range0 * static_cast<float>(1 << (lod - 1))) {
        const int hx = span_x / 2;
        const int hz = span_z / 2;
        visit_cdlod_node(t, viewer, range0, ox, oz, hx, hz, lod - 1, out);
        visit_cdlod_node(t, viewer, range0, ox + hx, oz, span_x - hx, hz, lod - 1, out);
        visit_cdlod_node(t, viewer, range0, ox, oz + hz, hx, span_z - hz, lod - 1, out);
        visit_cdlod_node(t, viewer, range0, ox + hx, oz + hz, span_x - hx, span_z - hz, lod - 1,
                         out);
        return;
    }

    const float morph_start = lod_range * 0.65F;
    const float morph = (lod_range > morph_start)
                            ? smoothstep01((dist - morph_start) / (lod_range - morph_start))
                            : 0.0F;
    out.push_back(CdlodNode{
        .coord = t.coord,
        .origin_x = ox,
        .origin_z = oz,
        .span_x = span_x,
        .span_z = span_z,
        .lod = lod,
        .morph_factor = morph,
    });
}

}

void TerrainTileGrid::configure(int tile_resolution, float tile_world_size, float load_radius,
                                float unload_radius) {
    const int new_res = std::clamp(tile_resolution, 3, 1025);
    const float new_size =
        (std::isfinite(tile_world_size) && tile_world_size > 1.0e-3F) ? tile_world_size : 64.0F;
    if (new_res != tile_resolution_ || new_size != tile_world_size_) {
        tiles_.clear();
        dirty_patches_.clear();
    }
    tile_resolution_ = new_res;
    tile_world_size_ = new_size;
    load_radius_ = (std::isfinite(load_radius) && load_radius > 0.0F) ? load_radius : 128.0F;
    const float raw_unload = (std::isfinite(unload_radius) && unload_radius > 0.0F)
                                 ? unload_radius
                                 : load_radius_ * 1.5F;
    unload_radius_ = std::max(raw_unload, load_radius_);
}

bool TerrainTileGrid::set_tile(TerrainTileCoord coord, std::vector<float> heights) {
    const std::size_t expected =
        static_cast<std::size_t>(tile_resolution_) * static_cast<std::size_t>(tile_resolution_);
    if (heights.size() != expected) {
        return false;
    }
    for (float& h : heights) {
        if (!std::isfinite(h)) {
            h = 0.0F;
        }
    }
    const auto it = tiles_.find(coord);
    const std::uint64_t next_rev = (it != tiles_.end()) ? (it->second.revision + 1U) : 1U;
    TerrainTile tile;
    tile.coord = coord;
    tile.resolution = tile_resolution_;
    tile.world_size = tile_world_size_;
    tile.heights = std::move(heights);
    tile.revision = next_rev;
    recompute_bounds(tile);
    tiles_[coord] = std::move(tile);
    dirty_patches_[coord] = TerrainDirtyPatch{
        .tx = coord.tx,
        .tz = coord.tz,
        .min_x = 0,
        .min_z = 0,
        .max_x = tile_resolution_ - 1,
        .max_z = tile_resolution_ - 1,
        .revision = next_rev,
    };
    return true;
}

bool TerrainTileGrid::unload_tile(TerrainTileCoord coord) {
    dirty_patches_.erase(coord);
    return tiles_.erase(coord) > 0U;
}

const TerrainTile* TerrainTileGrid::tile(TerrainTileCoord coord) const noexcept {
    const auto it = tiles_.find(coord);
    return it != tiles_.end() ? &it->second : nullptr;
}

TerrainTile* TerrainTileGrid::mutable_tile(TerrainTileCoord coord) noexcept {
    const auto it = tiles_.find(coord);
    return it != tiles_.end() ? &it->second : nullptr;
}

TerrainStreamingReport TerrainTileGrid::update_streaming(
    Vec3 viewer, const std::function<std::vector<float>(TerrainTileCoord)>& generator) {
    TerrainStreamingReport report{};
    if (!std::isfinite(viewer.x) || !std::isfinite(viewer.z)) {
        report.resident = tiles_.size();
        return report;
    }

    const double inv_size = 1.0 / static_cast<double>(tile_world_size_);
    const double vx = viewer.x;
    const double vz = viewer.z;
    const auto center_tx_opt = floor_to_i32(vx * inv_size);
    const auto center_tz_opt = floor_to_i32(vz * inv_size);
    if (!center_tx_opt.has_value() || !center_tz_opt.has_value()) {
        report.resident = tiles_.size();
        return report;
    }
    const std::int64_t center_tx = *center_tx_opt;
    const std::int64_t center_tz = *center_tz_opt;
    const double reach_d = std::ceil(static_cast<double>(load_radius_) * inv_size);
    const int tile_reach = (!std::isfinite(reach_d) || reach_d >= 64.0)
                               ? 64
                               : std::clamp(static_cast<int>(reach_d) + 1, 0, 64);
    const double load_sq = static_cast<double>(load_radius_) * static_cast<double>(load_radius_);
    const double unload_sq =
        static_cast<double>(unload_radius_) * static_cast<double>(unload_radius_);

    std::vector<TerrainTileCoord> to_evict;
    for (const auto& [coord, t] : tiles_) {
        (void)t;
        const double cx =
            (static_cast<double>(coord.tx) + 0.5) * static_cast<double>(tile_world_size_);
        const double cz =
            (static_cast<double>(coord.tz) + 0.5) * static_cast<double>(tile_world_size_);
        const double dx = cx - vx;
        const double dz = cz - vz;
        if (dx * dx + dz * dz > unload_sq) {
            to_evict.push_back(coord);
        }
    }
    for (const TerrainTileCoord& coord : to_evict) {
        if (unload_tile(coord)) {
            ++report.evicted;
        }
    }

    if (generator) {
        constexpr std::int64_t kI32Min = std::numeric_limits<std::int32_t>::min();
        constexpr std::int64_t kI32Max = std::numeric_limits<std::int32_t>::max();
        for (int dz_t = -tile_reach; dz_t <= tile_reach; ++dz_t) {
            for (int dx_t = -tile_reach; dx_t <= tile_reach; ++dx_t) {
                const std::int64_t tx64 = center_tx + dx_t;
                const std::int64_t tz64 = center_tz + dz_t;
                if (tx64 < kI32Min || tx64 > kI32Max || tz64 < kI32Min || tz64 > kI32Max) {
                    continue;
                }
                const TerrainTileCoord coord{static_cast<std::int32_t>(tx64),
                                             static_cast<std::int32_t>(tz64)};
                if (tiles_.contains(coord)) {
                    continue;
                }
                const double cx =
                    (static_cast<double>(coord.tx) + 0.5) * static_cast<double>(tile_world_size_);
                const double cz =
                    (static_cast<double>(coord.tz) + 0.5) * static_cast<double>(tile_world_size_);
                const double dx = cx - vx;
                const double dz = cz - vz;
                if (dx * dx + dz * dz <= load_sq) {
                    std::vector<float> h = generator(coord);
                    if (set_tile(coord, std::move(h))) {
                        ++report.loaded;
                    }
                }
            }
        }
    }

    report.resident = tiles_.size();
    return report;
}

std::optional<float> TerrainTileGrid::sample_height(float world_x, float world_z) const noexcept {
    if (!std::isfinite(world_x) || !std::isfinite(world_z)) {
        return std::nullopt;
    }
    const double inv_size = 1.0 / static_cast<double>(tile_world_size_);
    const auto tx_opt = floor_to_i32(static_cast<double>(world_x) * inv_size);
    const auto tz_opt = floor_to_i32(static_cast<double>(world_z) * inv_size);
    if (!tx_opt.has_value() || !tz_opt.has_value()) {
        return std::nullopt;
    }
    const std::int32_t tx = *tx_opt;
    const std::int32_t tz = *tz_opt;
    const TerrainTile* t = tile({tx, tz});
    if (t == nullptr || t->resolution < 2) {
        return std::nullopt;
    }
    const double local_x =
        (static_cast<double>(world_x) - static_cast<double>(tx) * tile_world_size_) * inv_size;
    const double local_z =
        (static_cast<double>(world_z) - static_cast<double>(tz) * tile_world_size_) * inv_size;
    const float fx =
        static_cast<float>(std::clamp(local_x, 0.0, 1.0)) * static_cast<float>(t->resolution - 1);
    const float fz =
        static_cast<float>(std::clamp(local_z, 0.0, 1.0)) * static_cast<float>(t->resolution - 1);
    const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, t->resolution - 1);
    const int z0 = std::clamp(static_cast<int>(std::floor(fz)), 0, t->resolution - 1);
    const int x1 = std::min(x0 + 1, t->resolution - 1);
    const int z1 = std::min(z0 + 1, t->resolution - 1);
    const float ux = fx - static_cast<float>(x0);
    const float uz = fz - static_cast<float>(z0);
    const auto at = [t](int x, int z) noexcept {
        return t->heights[static_cast<std::size_t>(z) * static_cast<std::size_t>(t->resolution) +
                          static_cast<std::size_t>(x)];
    };
    const float h00 = at(x0, z0);
    const float h10 = at(x1, z0);
    const float h01 = at(x0, z1);
    const float h11 = at(x1, z1);
    const float h0 = h00 + (h10 - h00) * ux;
    const float h1 = h01 + (h11 - h01) * ux;
    return h0 + (h1 - h0) * uz;
}

Vec3 TerrainTileGrid::sample_normal(float world_x, float world_z) const noexcept {
    const float step = tile_world_size_ / static_cast<float>(std::max(tile_resolution_ - 1, 1));
    const auto hc = sample_height(world_x, world_z);
    if (!hc.has_value()) {
        return {0.0F, 1.0F, 0.0F};
    }
    const auto hl = sample_height(world_x - step, world_z);
    const auto hr = sample_height(world_x + step, world_z);
    const auto hd = sample_height(world_x, world_z - step);
    const auto hu = sample_height(world_x, world_z + step);
    const float x_span = (hl.has_value() ? step : 0.0F) + (hr.has_value() ? step : 0.0F);
    const float z_span = (hd.has_value() ? step : 0.0F) + (hu.has_value() ? step : 0.0F);
    const float dx = x_span > 1.0e-6F ? (hr.value_or(*hc) - hl.value_or(*hc)) / x_span : 0.0F;
    const float dz = z_span > 1.0e-6F ? (hu.value_or(*hc) - hd.value_or(*hc)) / z_span : 0.0F;
    const double raw_x = -dx;
    const double raw_y = 1.0;
    const double raw_z = -dz;
    const double len = std::sqrt(raw_x * raw_x + raw_y * raw_y + raw_z * raw_z);
    if (!std::isfinite(len) || len <= 1.0e-6) {
        return {0.0F, 1.0F, 0.0F};
    }
    return {static_cast<real_t>(raw_x / len), static_cast<real_t>(raw_y / len),
            static_cast<real_t>(raw_z / len)};
}

std::vector<CdlodNode> TerrainTileGrid::select_cdlod_nodes(Vec3 viewer, float base_lod_range,
                                                           int max_lod) const {
    std::vector<CdlodNode> out;
    if (!std::isfinite(viewer.x) || !std::isfinite(viewer.y) || !std::isfinite(viewer.z)) {
        return out;
    }
    const float range0 = (std::isfinite(base_lod_range) && base_lod_range > 1.0F)
                             ? base_lod_range
                             : tile_world_size_;
    const int clamped_max_lod = std::clamp(max_lod, 0, 8);

    for (const auto& [coord, t] : tiles_) {
        (void)coord;
        const int cells = std::max(t.resolution - 1, 1);
        int root_lod = 0;
        while (root_lod < clamped_max_lod && (cells >> (root_lod + 1)) >= 2) {
            ++root_lod;
        }
        visit_cdlod_node(t, viewer, range0, 0, 0, cells, cells, root_lod, out);
    }
    return out;
}

std::size_t TerrainTileGrid::edit_height_brush(float world_x, float world_z, float radius,
                                               float delta) {
    if (!std::isfinite(world_x) || !std::isfinite(world_z) || !std::isfinite(radius) ||
        !std::isfinite(delta) || radius <= 0.0F || delta == 0.0F) {
        return 0U;
    }
    const float radius_sq = radius * radius;
    std::size_t modified = 0U;
    for (auto& [coord, t] : tiles_) {
        const float tile_x0 = static_cast<float>(coord.tx) * t.world_size;
        const float tile_z0 = static_cast<float>(coord.tz) * t.world_size;
        if (world_x + radius < tile_x0 || world_x - radius > tile_x0 + t.world_size ||
            world_z + radius < tile_z0 || world_z - radius > tile_z0 + t.world_size) {
            continue;
        }
        const float step = t.world_size / static_cast<float>(std::max(t.resolution - 1, 1));
        bool tile_changed = false;
        for (int gz = 0; gz < t.resolution; ++gz) {
            const float wz = tile_z0 + static_cast<float>(gz) * step;
            const float dz = wz - world_z;
            if (dz * dz > radius_sq) {
                continue;
            }
            for (int gx = 0; gx < t.resolution; ++gx) {
                const float wx = tile_x0 + static_cast<float>(gx) * step;
                const float dx = wx - world_x;
                const float d2 = dx * dx + dz * dz;
                if (d2 > radius_sq) {
                    continue;
                }
                const float weight = 1.0F - smoothstep01(std::sqrt(d2) / radius);
                const std::size_t idx =
                    static_cast<std::size_t>(gz) * static_cast<std::size_t>(t.resolution) +
                    static_cast<std::size_t>(gx);
                t.heights[idx] += delta * weight;
                mark_dirty_sample(t, gx, gz);
                tile_changed = true;
                ++modified;
            }
        }
        if (tile_changed) {
            ++t.revision;
            recompute_bounds(t);
            dirty_patches_[coord].revision = t.revision;
        }
    }
    return modified;
}

TerrainSplineResult TerrainTileGrid::carve_spline(const TerrainSplineStroke& stroke) {
    TerrainSplineResult res{};
    if (stroke.control_points.size() < 2U || !std::isfinite(stroke.half_width) ||
        !std::isfinite(stroke.blend_width) || !std::isfinite(stroke.depth_offset) ||
        stroke.half_width < 0.0F || stroke.blend_width < 0.0F) {
        return res;
    }
    for (const Vec3& p : stroke.control_points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            return res;
        }
    }
    const float outer = stroke.half_width + stroke.blend_width;
    if (outer <= 0.0F) {
        return res;
    }
    float s_min_x = slash::to_float(stroke.control_points[0].x);
    float s_max_x = slash::to_float(stroke.control_points[0].x);
    float s_min_z = slash::to_float(stroke.control_points[0].z);
    float s_max_z = slash::to_float(stroke.control_points[0].z);
    for (const Vec3& p : stroke.control_points) {
        const float px = slash::to_float(p.x);
        const float pz = slash::to_float(p.z);
        s_min_x = std::min(s_min_x, px);
        s_max_x = std::max(s_max_x, px);
        s_min_z = std::min(s_min_z, pz);
        s_max_z = std::max(s_max_z, pz);
    }
    s_min_x -= outer;
    s_max_x += outer;
    s_min_z -= outer;
    s_max_z += outer;
    res.min_x = s_min_x;
    res.min_z = s_min_z;
    res.max_x = s_max_x;
    res.max_z = s_max_z;

    const float outer_sq = outer * outer;
    for (auto& [coord, t] : tiles_) {
        const float tile_x0 = static_cast<float>(coord.tx) * t.world_size;
        const float tile_z0 = static_cast<float>(coord.tz) * t.world_size;
        if (s_max_x < tile_x0 || s_min_x > tile_x0 + t.world_size || s_max_z < tile_z0 ||
            s_min_z > tile_z0 + t.world_size) {
            continue;
        }
        const float step = t.world_size / static_cast<float>(std::max(t.resolution - 1, 1));
        bool tile_changed = false;
        for (int gz = 0; gz < t.resolution; ++gz) {
            const float wz = tile_z0 + static_cast<float>(gz) * step;
            if (wz < s_min_z || wz > s_max_z) {
                continue;
            }
            for (int gx = 0; gx < t.resolution; ++gx) {
                const float wx = tile_x0 + static_cast<float>(gx) * step;
                if (wx < s_min_x || wx > s_max_x) {
                    continue;
                }
                float best_d2 = std::numeric_limits<float>::infinity();
                float best_y = 0.0F;
                for (std::size_t s = 0U; s + 1U < stroke.control_points.size(); ++s) {
                    float seg_y = 0.0F;
                    const float d2 = dist_sq_point_segment_xz(wx, wz, stroke.control_points[s],
                                                              stroke.control_points[s + 1U], seg_y);
                    if (d2 < best_d2) {
                        best_d2 = d2;
                        best_y = seg_y;
                    }
                }
                if (best_d2 > outer_sq) {
                    continue;
                }
                const float dist = std::sqrt(best_d2);
                float alpha = 1.0F;
                if (dist > stroke.half_width) {
                    alpha =
                        (stroke.blend_width > 1.0e-6F)
                            ? (1.0F - smoothstep01((dist - stroke.half_width) / stroke.blend_width))
                            : 0.0F;
                }
                const std::size_t idx =
                    static_cast<std::size_t>(gz) * static_cast<std::size_t>(t.resolution) +
                    static_cast<std::size_t>(gx);
                const float cur_h = t.heights[idx];
                const float target_h = [&]() noexcept {
                    if (stroke.carve_river) {
                        return std::min(cur_h, best_y + stroke.depth_offset);
                    }
                    if (stroke.flatten_to_spline) {
                        return best_y + stroke.depth_offset;
                    }
                    return cur_h + stroke.depth_offset;
                }();
                t.heights[idx] = cur_h + (target_h - cur_h) * alpha;
                mark_dirty_sample(t, gx, gz);
                tile_changed = true;
                ++res.modified_samples;
            }
        }
        if (tile_changed) {
            ++t.revision;
            recompute_bounds(t);
            dirty_patches_[coord].revision = t.revision;
            ++res.dirty_tiles;
        }
    }
    return res;
}

std::vector<TerrainDirtyPatch> TerrainTileGrid::consume_dirty_patches() {
    std::vector<TerrainDirtyPatch> out;
    out.reserve(dirty_patches_.size());
    for (const auto& [coord, patch] : dirty_patches_) {
        out.push_back(patch);
    }
    dirty_patches_.clear();
    return out;
}

void TerrainTileGrid::mark_dirty_sample(TerrainTile& tile, int gx, int gz) {
    const auto it = dirty_patches_.find(tile.coord);
    if (it == dirty_patches_.end()) {
        dirty_patches_[tile.coord] = TerrainDirtyPatch{
            .tx = tile.coord.tx,
            .tz = tile.coord.tz,
            .min_x = gx,
            .min_z = gz,
            .max_x = gx,
            .max_z = gz,
            .revision = tile.revision,
        };
    } else {
        it->second.min_x = std::min(it->second.min_x, gx);
        it->second.min_z = std::min(it->second.min_z, gz);
        it->second.max_x = std::max(it->second.max_x, gx);
        it->second.max_z = std::max(it->second.max_z, gz);
    }
}

void TerrainTileGrid::recompute_bounds(TerrainTile& tile) const noexcept {
    if (tile.heights.empty()) {
        tile.min_height = 0.0F;
        tile.max_height = 0.0F;
        return;
    }
    float lo = tile.heights[0];
    float hi = tile.heights[0];
    for (const float h : tile.heights) {
        lo = std::min(lo, h);
        hi = std::max(hi, h);
    }
    tile.min_height = lo;
    tile.max_height = hi;
}

TerrainRvtAtlas::TerrainRvtAtlas(std::uint32_t page_texels, std::uint32_t max_physical_pages,
                                 float page_world_size)
    : page_texels_(std::clamp(page_texels, 4U, 256U)),
      max_physical_pages_(std::clamp(max_physical_pages, 1U, 4096U)),
      page_world_size_(
          (std::isfinite(page_world_size) && page_world_size > 1.0e-3F) ? page_world_size : 32.0F) {
}

std::uint32_t TerrainRvtAtlas::add_biome_layer(RvtBiomeLayer layer) {
    layer.roughness = clamp01(layer.roughness);
    for (float& c : layer.albedo) {
        c = clamp01(c);
    }
    layers_.push_back(std::move(layer));
    return static_cast<std::uint32_t>(layers_.size() - 1U);
}

void TerrainRvtAtlas::set_cliff_slope_threshold(float threshold) noexcept {
    cliff_slope_threshold_ = std::clamp(std::isfinite(threshold) ? threshold : 0.45F, 0.01F, 0.99F);
}

RvtSurfaceSample TerrainRvtAtlas::evaluate_surface(const TerrainTileGrid& grid, float world_x,
                                                   float world_z) const noexcept {
    RvtSurfaceSample sample{};
    if (layers_.empty()) {
        return sample;
    }
    const float h = grid.sample_height(world_x, world_z).value_or(0.0F);
    const Vec3 n = grid.sample_normal(world_x, world_z);
    const float slope = clamp01(1.0F - std::clamp(slash::to_float(n.y), 0.0F, 1.0F));
    const float cliff_blend = smoothstep01((slope - cliff_slope_threshold_) /
                                           std::max(1.0F - cliff_slope_threshold_, 0.05F));

    float total_w = 0.0F;
    float best_w = -1.0F;
    std::uint32_t best_idx = 0U;
    std::array<float, 3> accum_albedo{0.0F, 0.0F, 0.0F};
    float accum_rough = 0.0F;

    for (std::size_t i = 0U; i < layers_.size(); ++i) {
        const RvtBiomeLayer& layer = layers_[i];
        if (h < layer.height_min || h > layer.height_max) {
            continue;
        }
        if (slope < layer.slope_min || slope > layer.slope_max) {
            continue;
        }
        const float w =
            layer.triplanar ? (0.1F + cliff_blend * 4.0F) : std::max(0.05F, 1.0F - cliff_blend);
        const std::array<float, 3> c =
            layer.triplanar ? triplanar_sample(layer, world_x, h, world_z, n) : layer.albedo;
        accum_albedo[0] += c[0] * w;
        accum_albedo[1] += c[1] * w;
        accum_albedo[2] += c[2] * w;
        accum_rough += layer.roughness * w;
        total_w += w;
        if (w > best_w) {
            best_w = w;
            best_idx = static_cast<std::uint32_t>(i);
        }
    }

    if (total_w <= 1.0e-6F) {
        sample.albedo = layers_[0].albedo;
        sample.roughness = layers_[0].roughness;
        sample.cliff_blend = cliff_blend;
        sample.dominant_layer = 0U;
        return sample;
    }

    const float inv_w = 1.0F / total_w;
    sample.albedo = {clamp01(accum_albedo[0] * inv_w), clamp01(accum_albedo[1] * inv_w),
                     clamp01(accum_albedo[2] * inv_w)};
    sample.roughness = clamp01(accum_rough * inv_w);
    sample.cliff_blend = cliff_blend;
    sample.dominant_layer = best_idx;
    return sample;
}

const RvtPhysicalPage* TerrainRvtAtlas::request_page(const TerrainTileGrid& grid, RvtPageKey key,
                                                     std::uint64_t tick) {
    if (key.mip > 8U) {
        return nullptr;
    }
    if (const auto it = page_table_.find(key); it != page_table_.end()) {
        it->second.last_used_tick = tick;
        if (it->second.dirty) {
            bake_page(grid, it->second);
            it->second.dirty = false;
        }
        return &it->second;
    }

    std::uint32_t slot = 0U;
    if (page_table_.size() >= max_physical_pages_) {
        auto victim = page_table_.begin();
        for (auto it = page_table_.begin(); it != page_table_.end(); ++it) {
            if (it->second.last_used_tick < victim->second.last_used_tick ||
                (it->second.last_used_tick == victim->second.last_used_tick &&
                 it->first < victim->first)) {
                victim = it;
            }
        }
        slot = victim->second.physical_slot;
        page_table_.erase(victim);
        ++evictions_;
    } else {
        slot = next_slot_++;
    }

    RvtPhysicalPage page;
    page.key = key;
    page.physical_slot = slot;
    page.last_used_tick = tick;
    page.dirty = false;
    bake_page(grid, page);
    auto [inserted, ok] = page_table_.emplace(key, std::move(page));
    (void)ok;
    return &inserted->second;
}

std::size_t TerrainRvtAtlas::invalidate_world_rect(float min_x, float min_z, float max_x,
                                                   float max_z) {
    if (!std::isfinite(min_x) || !std::isfinite(min_z) || !std::isfinite(max_x) ||
        !std::isfinite(max_z)) {
        return 0U;
    }
    if (min_x > max_x) {
        std::swap(min_x, max_x);
    }
    if (min_z > max_z) {
        std::swap(min_z, max_z);
    }
    const double d_min_x = min_x;
    const double d_min_z = min_z;
    const double d_max_x = max_x;
    const double d_max_z = max_z;
    std::size_t invalidated = 0U;
    for (auto& [key, page] : page_table_) {
        const double size =
            static_cast<double>(page_world_size_) * static_cast<double>(1U << key.mip);
        const double px0 = static_cast<double>(key.page_x) * size;
        const double pz0 = static_cast<double>(key.page_z) * size;
        const double px1 = px0 + size;
        const double pz1 = pz0 + size;
        if (px1 >= d_min_x && px0 <= d_max_x && pz1 >= d_min_z && pz0 <= d_max_z) {
            page.dirty = true;
            ++invalidated;
        }
    }
    return invalidated;
}

void TerrainRvtAtlas::bake_page(const TerrainTileGrid& grid, RvtPhysicalPage& page) const {
    const std::size_t texel_count =
        static_cast<std::size_t>(page_texels_) * static_cast<std::size_t>(page_texels_);
    page.rgba_albedo.resize(texel_count * 4U);
    page.roughness_map.resize(texel_count);

    const float size = page_world_size_ * static_cast<float>(1U << page.key.mip);
    const float origin_x = static_cast<float>(page.key.page_x) * size;
    const float origin_z = static_cast<float>(page.key.page_z) * size;
    const float inv_t = 1.0F / static_cast<float>(page_texels_);

    for (std::uint32_t tz = 0U; tz < page_texels_; ++tz) {
        const float wz = origin_z + (static_cast<float>(tz) + 0.5F) * inv_t * size;
        for (std::uint32_t tx = 0U; tx < page_texels_; ++tx) {
            const float wx = origin_x + (static_cast<float>(tx) + 0.5F) * inv_t * size;
            const RvtSurfaceSample s = evaluate_surface(grid, wx, wz);
            const std::size_t idx =
                static_cast<std::size_t>(tz) * static_cast<std::size_t>(page_texels_) +
                static_cast<std::size_t>(tx);
            page.rgba_albedo[idx * 4U + 0U] = to_u8(s.albedo[0]);
            page.rgba_albedo[idx * 4U + 1U] = to_u8(s.albedo[1]);
            page.rgba_albedo[idx * 4U + 2U] = to_u8(s.albedo[2]);
            page.rgba_albedo[idx * 4U + 3U] = 255U;
            page.roughness_map[idx] = to_u8(s.roughness);
        }
    }
}

}
