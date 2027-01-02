#include "slash/scene3d/foliage_hism.hpp"

#include <algorithm>
#include <cmath>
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
    std::uint32_t x = seed * 0x9E3779B1U;
    x ^= x >> 16U;
    x *= 0x85EBCA6BU;
    x ^= x >> 13U;
    return static_cast<float>(x & 0x00FFFFFFU) / static_cast<float>(0x01000000U);
}

[[nodiscard]] bool is_finite_vec(Vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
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

    const float inv = 1.0F / chunk_world_size_;
    const FoliageChunkCoord coord{
        .cx = static_cast<std::int32_t>(std::floor(instance.position.x * inv)),
        .cz = static_cast<std::int32_t>(std::floor(instance.position.z * inv)),
    };
    auto it = chunks_.find(coord);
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
    const float far_d = (std::isfinite(params.far_cull_distance) && params.far_cull_distance > 0.0F)
                            ? params.far_cull_distance
                            : 120.0F;
    const float near_d = std::clamp(
        std::isfinite(params.near_fade_start) ? params.near_fade_start : far_d * 0.7F, 0.0F, far_d);
    const float imp_d =
        (std::isfinite(params.impostor_switch_distance) && params.impostor_switch_distance > 0.0F)
            ? params.impostor_switch_distance
            : far_d;
    const float density = clamp01(params.density_scale);
    const float part_r =
        (std::isfinite(params.actor_parting_radius) && params.actor_parting_radius > 0.0F)
            ? params.actor_parting_radius
            : 0.0F;
    const float part_s =
        (std::isfinite(params.actor_parting_strength) && params.actor_parting_strength > 0.0F)
            ? params.actor_parting_strength
            : 0.0F;
    const float t_sec = std::isfinite(params.time_seconds) ? params.time_seconds : 0.0F;

    std::map<std::uint32_t, FoliageDrawBatch> by_arch;
    for (const auto& [coord, chunk] : chunks_) {
        (void)coord;
        const double cx = static_cast<double>(
            std::clamp(params.camera_position.x, chunk.bounds_min.x, chunk.bounds_max.x));
        const double cy = static_cast<double>(
            std::clamp(params.camera_position.y, chunk.bounds_min.y, chunk.bounds_max.y));
        const double cz = static_cast<double>(
            std::clamp(params.camera_position.z, chunk.bounds_min.z, chunk.bounds_max.z));
        const double cdx = static_cast<double>(params.camera_position.x) - cx;
        const double cdy = static_cast<double>(params.camera_position.y) - cy;
        const double cdz = static_cast<double>(params.camera_position.z) - cz;
        const double far_sq = static_cast<double>(far_d) * static_cast<double>(far_d);
        if (cdx * cdx + cdy * cdy + cdz * cdz > far_sq) {
            continue;
        }

        for (const FoliageGpuInstance& src : chunk.instances) {
            if (density < 1.0F && hash_unit(src.seed) > density) {
                continue;
            }
            const double dx =
                static_cast<double>(src.position.x) - static_cast<double>(params.camera_position.x);
            const double dy =
                static_cast<double>(src.position.y) - static_cast<double>(params.camera_position.y);
            const double dz =
                static_cast<double>(src.position.z) - static_cast<double>(params.camera_position.z);
            const float dist = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));
            if (!std::isfinite(dist) || dist > far_d) {
                continue;
            }

            FoliageGpuInstance inst = src;
            if (dist > near_d && far_d > near_d) {
                inst.fade = clamp01(1.0F - (dist - near_d) / (far_d - near_d));
            } else {
                inst.fade = 1.0F;
            }
            inst.wind_phase = src.wind_phase + t_sec * 1.5F;

            if (part_r > 0.0F && part_s > 0.0F && is_finite_vec(params.actor_position)) {
                const double ax = static_cast<double>(src.position.x) -
                                  static_cast<double>(params.actor_position.x);
                const double az = static_cast<double>(src.position.z) -
                                  static_cast<double>(params.actor_position.z);
                const double ad2 = ax * ax + az * az;
                const double part_r_d = static_cast<double>(part_r);
                if (ad2 < part_r_d * part_r_d && ad2 > 1.0e-8) {
                    const double ad = std::sqrt(ad2);
                    const double push = (1.0 - ad / part_r_d) * static_cast<double>(part_s);
                    inst.parting_offset = {static_cast<real_t>((ax / ad) * push),
                                           static_cast<real_t>(0.0),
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
    const float y = std::max(0.0F, static_cast<float>(dir.y));
    const float sum =
        std::fabs(static_cast<float>(dir.x)) + y + std::fabs(static_cast<float>(dir.z));
    if (sum <= 1.0e-6F) {
        return {0.5F, 0.5F};
    }
    const float ox = static_cast<float>(dir.x) / sum;
    const float oz = static_cast<float>(dir.z) / sum;
    const float u = 0.5F * (ox + oz) + 0.5F;
    const float v = 0.5F * (ox - oz) + 0.5F;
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

    if (mesh_positions.empty()) {
        return atlas;
    }

    Vec3 bmin{mesh_positions[0]};
    Vec3 bmax{mesh_positions[0]};
    for (const Vec3& p : mesh_positions) {
        if (!is_finite_vec(p)) {
            continue;
        }
        bmin.x = std::min(bmin.x, p.x);
        bmin.y = std::min(bmin.y, p.y);
        bmin.z = std::min(bmin.z, p.z);
        bmax.x = std::max(bmax.x, p.x);
        bmax.y = std::max(bmax.y, p.y);
        bmax.z = std::max(bmax.z, p.z);
    }
    const Vec3 center{(bmin.x + bmax.x) * 0.5F, (bmin.y + bmax.y) * 0.5F, (bmin.z + bmax.z) * 0.5F};
    const float radius = std::max(
        0.01F, 0.5F * std::sqrt(static_cast<float>((bmax.x - bmin.x) * (bmax.x - bmin.x) +
                                                   (bmax.y - bmin.y) * (bmax.y - bmin.y) +
                                                   (bmax.z - bmin.z) * (bmax.z - bmin.z))));

    for (std::uint32_t gy = 0U; gy < atlas.grid_size; ++gy) {
        for (std::uint32_t gx = 0U; gx < atlas.grid_size; ++gx) {
            const Vec2f oct{
                static_cast<float>(gx) / static_cast<float>(atlas.grid_size - 1U),
                static_cast<float>(gy) / static_cast<float>(atlas.grid_size - 1U),
            };
            const Vec3 view_dir = decode_octahedral_hemi(oct);
            const Vec3 ref_up = std::fabs(static_cast<float>(view_dir.y)) < 0.95F
                                    ? Vec3{0.0F, 1.0F, 0.0F}
                                    : Vec3{1.0F, 0.0F, 0.0F};
            Vec3 right{ref_up.y * view_dir.z - ref_up.z * view_dir.y,
                       ref_up.z * view_dir.x - ref_up.x * view_dir.z,
                       ref_up.x * view_dir.y - ref_up.y * view_dir.x};
            const float rlen = std::sqrt(
                static_cast<float>(right.x * right.x + right.y * right.y + right.z * right.z));
            if (rlen > 1.0e-6F) {
                right = {right.x / rlen, right.y / rlen, right.z / rlen};
            }
            const Vec3 up{view_dir.y * right.z - view_dir.z * right.y,
                          view_dir.z * right.x - view_dir.x * right.z,
                          view_dir.x * right.y - view_dir.y * right.x};

            for (const Vec3& p : mesh_positions) {
                if (!is_finite_vec(p)) {
                    continue;
                }
                const Vec3 rel{p.x - center.x, p.y - center.y, p.z - center.z};
                const float pu =
                    static_cast<float>(rel.x * right.x + rel.y * right.y + rel.z * right.z) /
                        (2.0F * radius) +
                    0.5F;
                const float pv = static_cast<float>(rel.x * up.x + rel.y * up.y + rel.z * up.z) /
                                     (2.0F * radius) +
                                 0.5F;
                const auto cx = static_cast<std::uint32_t>(
                    std::clamp(pu, 0.0F, 0.999F) * static_cast<float>(atlas.cell_resolution));
                const auto cy = static_cast<std::uint32_t>(
                    std::clamp(pv, 0.0F, 0.999F) * static_cast<float>(atlas.cell_resolution));
                const std::uint32_t ax = gx * atlas.cell_resolution + cx;
                const std::uint32_t ay = gy * atlas.cell_resolution + cy;
                const std::size_t idx =
                    static_cast<std::size_t>(ay) * static_cast<std::size_t>(atlas.atlas_width) +
                    static_cast<std::size_t>(ax);
                const float shade = 0.7F + 0.3F * clamp01(static_cast<float>(view_dir.y));
                atlas.rgba_albedo[idx * 4U + 0U] = to_u8(base_albedo[0] * shade);
                atlas.rgba_albedo[idx * 4U + 1U] = to_u8(base_albedo[1] * shade);
                atlas.rgba_albedo[idx * 4U + 2U] = to_u8(base_albedo[2] * shade);
                atlas.rgba_albedo[idx * 4U + 3U] = 255U;
                atlas.rgba_normal[idx * 4U + 0U] =
                    to_u8(static_cast<float>(view_dir.x) * 0.5F + 0.5F);
                atlas.rgba_normal[idx * 4U + 1U] =
                    to_u8(static_cast<float>(view_dir.y) * 0.5F + 0.5F);
                atlas.rgba_normal[idx * 4U + 2U] =
                    to_u8(static_cast<float>(view_dir.z) * 0.5F + 0.5F);
                atlas.rgba_normal[idx * 4U + 3U] = 255U;
            }
        }
    }
    return atlas;
}

}
