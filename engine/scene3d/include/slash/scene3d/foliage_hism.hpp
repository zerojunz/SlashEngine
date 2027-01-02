#pragma once

#include "slash/core/math.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace slash::scene3d {

struct FoliageChunkCoord {
    std::int32_t cx = 0;
    std::int32_t cz = 0;

    bool operator==(const FoliageChunkCoord&) const = default;
    auto operator<=>(const FoliageChunkCoord&) const = default;
};

struct FoliageGpuInstance {
    Vec3 position{0.0F, 0.0F, 0.0F};
    float yaw_rad = 0.0F;
    float scale = 1.0F;
    float wind_phase = 0.0F;
    float fade = 1.0F;
    Vec3 parting_offset{0.0F, 0.0F, 0.0F};
    std::uint32_t archetype_id = 0U;
    std::uint32_t seed = 0U;
};

struct FoliageCullParams {
    Vec3 camera_position{0.0F, 0.0F, 0.0F};
    float near_fade_start = 80.0F;
    float far_cull_distance = 120.0F;
    float impostor_switch_distance = 50.0F;
    float density_scale = 1.0F;
    Vec3 actor_position{0.0F, 0.0F, 0.0F};
    float actor_parting_radius = 0.0F;
    float actor_parting_strength = 0.0F;
    float time_seconds = 0.0F;
};

struct FoliageDrawBatch {
    std::uint32_t archetype_id = 0U;
    std::vector<FoliageGpuInstance> mesh_instances;
    std::vector<FoliageGpuInstance> impostor_instances;
};

struct FoliageChunk {
    FoliageChunkCoord coord{}; // NOLINT(readability-redundant-member-init)
    Vec3 bounds_min{0.0F, 0.0F, 0.0F};
    Vec3 bounds_max{0.0F, 0.0F, 0.0F};
    std::vector<FoliageGpuInstance> instances;
};

class FoliageChunkGrid {
public:
    explicit FoliageChunkGrid(float chunk_world_size = 32.0F) noexcept;

    [[nodiscard]] float chunk_world_size() const noexcept { return chunk_world_size_; }

    void clear() noexcept;
    void add_instance(FoliageGpuInstance instance);
    std::size_t remove_chunk(FoliageChunkCoord coord);

    [[nodiscard]] std::size_t chunk_count() const noexcept { return chunks_.size(); }
    [[nodiscard]] std::size_t total_instance_count() const noexcept;

    [[nodiscard]] std::vector<FoliageDrawBatch>
    build_gpu_batches(const FoliageCullParams& params) const;

private:
    float chunk_world_size_ = 32.0F;
    std::map<FoliageChunkCoord, FoliageChunk> chunks_;
};

struct OctahedralImpostorAtlas {
    std::uint32_t grid_size = 8U;
    std::uint32_t cell_resolution = 16U;
    std::uint32_t atlas_width = 0U;
    std::uint32_t atlas_height = 0U;
    std::vector<std::uint8_t> rgba_albedo;
    std::vector<std::uint8_t> rgba_normal;
};

[[nodiscard]] Vec2f encode_octahedral_hemi(Vec3 dir) noexcept;
[[nodiscard]] Vec3 decode_octahedral_hemi(Vec2f oct) noexcept;

[[nodiscard]] OctahedralImpostorAtlas
bake_octahedral_impostor(const std::vector<Vec3>& mesh_positions,
                         const std::array<float, 3>& base_albedo, std::uint32_t grid_size = 8U,
                         std::uint32_t cell_resolution = 16U);

}
