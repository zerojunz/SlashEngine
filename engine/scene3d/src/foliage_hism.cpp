#include "slash/scene3d/foliage_hism.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace slash::scene3d {

namespace {

[[nodiscard]] float clamp01(float v) noexcept {
    if (!std::isfinite(v)) {
        return 0.0F;
    }
    return std::clamp(v, 0.0F, 1.0F);
}

[[nodiscard]] std::uint8_t to_u8(float v) noexcept {
    const float s = clamp01(v) * 255.0F + 0.5F;
    return static_cast<std::uint8_t>(std::clamp(s, 0.0F, 255.0F));
}

[[nodiscard]] float hash_unit(std::uint32_t seed) noexcept {
    std::uint32_t x = (seed ^ 0x9E3779B9U) * 0x9E3779B1U;
    x ^= x >> 16U;
    x *= 0x85EBCA6BU;
    x ^= x >> 13U;
    return static_cast<float>(x & 0x00FFFFFFU) / static_cast<float>(0x01000000U);
}

[[nodiscard]] bool is_finite_vec(Vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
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

}

FoliageChunkGrid::FoliageChunkGrid(float chunk_world_size) noexcept
    : chunk_world_size_((std::isfinite(chunk_world_size) && chunk_world_size > 1.0e-2F)
                            ? chunk_world_size
                            : 32.0F) {}

void FoliageChunkGrid::clear() noexcept {
    chunks_.clear();
}

void FoliageChunkGrid::add_instance(FoliageGpuInstance instance) {
    if (!is_finite_vec(instance.position)) {
        return;
    }
    instance.scale =
        (std::isfinite(instance.scale) && instance.scale > 0.0F) ? instance.scale : 1.0F;
    instance.yaw_rad = std::isfinite(instance.yaw_rad) ? instance.yaw_rad : 0.0F;
    instance.wind_phase = std::isfinite(instance.wind_phase) ? instance.wind_phase : 0.0F;
    instance.fade = clamp01(instance.fade);
    if (!is_finite_vec(instance.parting_offset)) {
        instance.parting_offset = {0.0F, 0.0F, 0.0F};
    }

    const double px = instance.position.x;
    const double pz = instance.position.z;
    const double csize = chunk_world_size_;
    const auto cx_opt = floor_to_i32(px / csize);
    const auto cz_opt = floor_to_i32(pz / csize);
    if (!cx_opt.has_value() || !cz_opt.has_value()) {
        return;
    }
    const FoliageChunkCoord coord{.cx = *cx_opt, .cz = *cz_opt};
    const auto it = chunks_.find(coord);
    if (it == chunks_.end()) {
        FoliageChunk chunk;
        chunk.coord = coord;
        chunk.bounds_min = instance.position;
        chunk.bounds_max = instance.position;
        chunk.instances.push_back(instance);
        chunks_.emplace(coord, std::move(chunk));
    } else {
        FoliageChunk& chunk = it->second;
        chunk.bounds_min.x = std::min(chunk.bounds_min.x, instance.position.x);
        chunk.bounds_min.y = std::min(chunk.bounds_min.y, instance.position.y);
        chunk.bounds_min.z = std::min(chunk.bounds_min.z, instance.position.z);
        chunk.bounds_max.x = std::max(chunk.bounds_max.x, instance.position.x);
        chunk.bounds_max.y = std::max(chunk.bounds_max.y, instance.position.y);
        chunk.bounds_max.z = std::max(chunk.bounds_max.z, instance.position.z);
        chunk.instances.push_back(instance);
    }
}

std::size_t FoliageChunkGrid::remove_chunk(FoliageChunkCoord coord) {
    const auto it = chunks_.find(coord);
    if (it == chunks_.end()) {
        return 0U;
    }
    const std::size_t removed = it->second.instances.size();
    chunks_.erase(it);
    return removed;
}

std::size_t FoliageChunkGrid::total_instance_count() const noexcept {
    std::size_t total = 0U;
    for (const auto& [coord, chunk] : chunks_) {
        (void)coord;
        total += chunk.instances.size();
    }
    return total;
}

std::vector<FoliageDrawBatch>
FoliageChunkGrid::build_gpu_batches(const FoliageCullParams& params) const {
    std::vector<FoliageDrawBatch> out;
    if (!is_finite_vec(params.camera_position)) {
        return out;
    }
    const float density = clamp01(params.density_scale);
    if (density <= 0.0F) {
        return out;
    }
    const float far_d = (std::isfinite(params.far_cull_distance) && params.far_cull_distance > 0.0F)
                            ? params.far_cull_distance
                            : 120.0F;
    const float near_d = std::clamp(
        std::isfinite(params.near_fade_start) ? params.near_fade_start : far_d * 0.7F, 0.0F, far_d);
    const float imp_d =
        (std::isfinite(params.impostor_switch_distance) && params.impostor_switch_distance >= 0.0F)
            ? params.impostor_switch_distance
            : far_d;
    const float part_r =
        (std::isfinite(params.actor_parting_radius) && params.actor_parting_radius > 0.0F)
            ? params.actor_parting_radius
            : 0.0F;
    const float part_s =
        (std::isfinite(params.actor_parting_strength) && params.actor_parting_strength > 0.0F)
            ? params.actor_parting_strength
            : 0.0F;
    const double t_sec = std::isfinite(params.time_seconds) ? params.time_seconds : 0.0;
    const double wind_delta = std::fmod(t_sec * 1.5, 6.283185307179586);

    const double cam_x = params.camera_position.x;
    const double cam_y = params.camera_position.y;
    const double cam_z = params.camera_position.z;
    const double far_d_dbl = far_d;
    const double far_sq = far_d_dbl * far_d_dbl;
    const double act_x = params.actor_position.x;
    const double act_z = params.actor_position.z;
    const bool valid_actor = part_r > 0.0F && part_s > 0.0F && is_finite_vec(params.actor_position);

    std::map<std::uint32_t, FoliageDrawBatch> by_arch;
    for (const auto& [coord, chunk] : chunks_) {
        (void)coord;
        const double bmin_x = chunk.bounds_min.x;
        const double bmin_y = chunk.bounds_min.y;
        const double bmin_z = chunk.bounds_min.z;
        const double bmax_x = chunk.bounds_max.x;
        const double bmax_y = chunk.bounds_max.y;
        const double bmax_z = chunk.bounds_max.z;
        const double cx = std::clamp(cam_x, bmin_x, bmax_x);
        const double cy = std::clamp(cam_y, bmin_y, bmax_y);
        const double cz = std::clamp(cam_z, bmin_z, bmax_z);
        const double cdx = cam_x - cx;
        const double cdy = cam_y - cy;
        const double cdz = cam_z - cz;
        if (cdx * cdx + cdy * cdy + cdz * cdz > far_sq) {
            continue;
        }

        for (const FoliageGpuInstance& src : chunk.instances) {
            if (density < 1.0F && hash_unit(src.seed) >= density) {
                continue;
            }
            const double px = src.position.x;
            const double py = src.position.y;
            const double pz = src.position.z;
            const double dx = px - cam_x;
            const double dy = py - cam_y;
            const double dz = pz - cam_z;
            const double dist_d = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (!std::isfinite(dist_d) || dist_d > far_d_dbl) {
                continue;
            }
            const float dist = static_cast<float>(dist_d);

            FoliageGpuInstance inst = src;
            if (dist > near_d && far_d > near_d) {
                inst.fade = clamp01(1.0F - (dist - near_d) / (far_d - near_d));
            } else {
                inst.fade = 1.0F;
            }
            inst.wind_phase = src.wind_phase + static_cast<float>(wind_delta);

            if (valid_actor) {
                const double ax = px - act_x;
                const double az = pz - act_z;
                const double ad2 = ax * ax + az * az;
                const double part_r_d = part_r;
                if (ad2 < part_r_d * part_r_d && ad2 > 1.0e-8) {
                    const double ad = std::sqrt(ad2);
                    const double push = (1.0 - ad / part_r_d) * static_cast<double>(part_s);
                    inst.parting_offset = {static_cast<real_t>((ax / ad) * push), 0.0F,
                                           static_cast<real_t>((az / ad) * push)};
                }
            }

            FoliageDrawBatch& batch = by_arch[inst.archetype_id];
            batch.archetype_id = inst.archetype_id;
            if (dist >= imp_d) {
                batch.impostor_instances.push_back(inst);
            } else {
                batch.mesh_instances.push_back(inst);
            }
        }
    }

    out.reserve(by_arch.size());
    for (auto& [arch, batch] : by_arch) {
        (void)arch;
        out.push_back(std::move(batch));
    }
    return out;
}

Vec2f encode_octahedral_hemi(Vec3 dir) noexcept {
    if (!is_finite_vec(dir)) {
        return {0.5F, 0.5F};
    }
    const double dx = dir.x;
    const double dy = std::max(0.0, static_cast<double>(slash::to_float(dir.y)));
    const double dz = dir.z;
    const double sum = std::fabs(dx) + dy + std::fabs(dz);
    if (!std::isfinite(sum) || sum <= 1.0e-6) {
        return {0.5F, 0.5F};
    }
    const double ox = dx / sum;
    const double oz = dz / sum;
    const float u = static_cast<float>(0.5 * (ox + oz) + 0.5);
    const float v = static_cast<float>(0.5 * (ox - oz) + 0.5);
    return {clamp01(u), clamp01(v)};
}

Vec3 decode_octahedral_hemi(Vec2f oct) noexcept {
    const float u = clamp01(oct.x) * 2.0F - 1.0F;
    const float v = clamp01(oct.y) * 2.0F - 1.0F;
    const float x = 0.5F * (u + v);
    const float z = 0.5F * (u - v);
    const float y = std::max(0.0F, 1.0F - std::fabs(x) - std::fabs(z));
    const float len = std::sqrt(x * x + y * y + z * z);
    if (len <= 1.0e-6F) {
        return {0.0F, 1.0F, 0.0F};
    }
    return {x / len, y / len, z / len};
}

OctahedralImpostorAtlas bake_octahedral_impostor(const std::vector<Vec3>& mesh_positions,
                                                 const std::array<float, 3>& base_albedo,
                                                 std::uint32_t grid_size,
                                                 std::uint32_t cell_resolution) {
    OctahedralImpostorAtlas atlas;
    atlas.grid_size = std::clamp(grid_size, 2U, 16U);
    atlas.cell_resolution = std::clamp(cell_resolution, 4U, 64U);
    atlas.atlas_width = atlas.grid_size * atlas.cell_resolution;
    atlas.atlas_height = atlas.grid_size * atlas.cell_resolution;
    const std::size_t pixels =
        static_cast<std::size_t>(atlas.atlas_width) * static_cast<std::size_t>(atlas.atlas_height);
    atlas.rgba_albedo.assign(pixels * 4U, 0U);
    atlas.rgba_normal.assign(pixels * 4U, 0U);

    bool has_finite = false;
    double bmin_x = 0.0;
    double bmin_y = 0.0;
    double bmin_z = 0.0;
    double bmax_x = 0.0;
    double bmax_y = 0.0;
    double bmax_z = 0.0;
    for (const Vec3& p : mesh_positions) {
        if (!is_finite_vec(p)) {
            continue;
        }
        const double px = p.x;
        const double py = p.y;
        const double pz = p.z;
        if (!has_finite) {
            bmin_x = bmax_x = px;
            bmin_y = bmax_y = py;
            bmin_z = bmax_z = pz;
            has_finite = true;
        } else {
            bmin_x = std::min(bmin_x, px);
            bmin_y = std::min(bmin_y, py);
            bmin_z = std::min(bmin_z, pz);
            bmax_x = std::max(bmax_x, px);
            bmax_y = std::max(bmax_y, py);
            bmax_z = std::max(bmax_z, pz);
        }
    }
    if (!has_finite) {
        return atlas;
    }

    const double cx_m = 0.5 * (bmin_x + bmax_x);
    const double cy_m = 0.5 * (bmin_y + bmax_y);
    const double cz_m = 0.5 * (bmin_z + bmax_z);
    const double ex = bmax_x - bmin_x;
    const double ey = bmax_y - bmin_y;
    const double ez = bmax_z - bmin_z;
    const double radius = std::max(0.01, 0.5 * std::hypot(ex, std::hypot(ey, ez)));
    if (!std::isfinite(radius) || !std::isfinite(cx_m) || !std::isfinite(cy_m) ||
        !std::isfinite(cz_m)) {
        return atlas;
    }

    for (std::uint32_t gy = 0U; gy < atlas.grid_size; ++gy) {
        for (std::uint32_t gx = 0U; gx < atlas.grid_size; ++gx) {
            const Vec2f oct{
                static_cast<float>(gx) / static_cast<float>(atlas.grid_size - 1U),
                static_cast<float>(gy) / static_cast<float>(atlas.grid_size - 1U),
            };
            const Vec3 view_dir = decode_octahedral_hemi(oct);
            const double vdx = view_dir.x;
            const double vdy = view_dir.y;
            const double vdz = view_dir.z;
            const double rux = std::fabs(vdy) < 0.95 ? 0.0 : 1.0;
            const double ruy = std::fabs(vdy) < 0.95 ? 1.0 : 0.0;
            const double ruz = 0.0;
            double rx = ruy * vdz - ruz * vdy;
            double ry = ruz * vdx - rux * vdz;
            double rz = rux * vdy - ruy * vdx;
            const double rlen = std::sqrt(rx * rx + ry * ry + rz * rz);
            if (rlen > 1.0e-6) {
                rx /= rlen;
                ry /= rlen;
                rz /= rlen;
            }
            const double ux = vdy * rz - vdz * ry;
            const double uy = vdz * rx - vdx * rz;
            const double uz = vdx * ry - vdy * rx;

            for (const Vec3& p : mesh_positions) {
                if (!is_finite_vec(p)) {
                    continue;
                }
                const double rel_x = static_cast<double>(p.x) - cx_m;
                const double rel_y = static_cast<double>(p.y) - cy_m;
                const double rel_z = static_cast<double>(p.z) - cz_m;
                const double pu = (rel_x * rx + rel_y * ry + rel_z * rz) / (2.0 * radius) + 0.5;
                const double pv = (rel_x * ux + rel_y * uy + rel_z * uz) / (2.0 * radius) + 0.5;
                if (!std::isfinite(pu) || !std::isfinite(pv)) {
                    continue;
                }
                const auto px_u = static_cast<std::uint32_t>(
                    std::clamp(pu, 0.0, 0.999) * static_cast<double>(atlas.cell_resolution));
                const auto py_u = static_cast<std::uint32_t>(
                    std::clamp(pv, 0.0, 0.999) * static_cast<double>(atlas.cell_resolution));
                const std::uint32_t ax = gx * atlas.cell_resolution + px_u;
                const std::uint32_t ay = gy * atlas.cell_resolution + py_u;
                const std::size_t idx =
                    static_cast<std::size_t>(ay) * static_cast<std::size_t>(atlas.atlas_width) +
                    static_cast<std::size_t>(ax);
                const float shade = 0.7F + 0.3F * clamp01(slash::to_float(view_dir.y));
                atlas.rgba_albedo[idx * 4U + 0U] = to_u8(base_albedo[0] * shade);
                atlas.rgba_albedo[idx * 4U + 1U] = to_u8(base_albedo[1] * shade);
                atlas.rgba_albedo[idx * 4U + 2U] = to_u8(base_albedo[2] * shade);
                atlas.rgba_albedo[idx * 4U + 3U] = 255U;
                atlas.rgba_normal[idx * 4U + 0U] = to_u8(slash::to_float(view_dir.x) * 0.5F + 0.5F);
                atlas.rgba_normal[idx * 4U + 1U] = to_u8(slash::to_float(view_dir.y) * 0.5F + 0.5F);
                atlas.rgba_normal[idx * 4U + 2U] = to_u8(slash::to_float(view_dir.z) * 0.5F + 0.5F);
                atlas.rgba_normal[idx * 4U + 3U] = 255U;
            }
        }
    }
    return atlas;
}

}
