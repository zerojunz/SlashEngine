// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/lightmap.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/world/tree3d.hpp"

#include <array>
#include <cstdint>
#include <entt/entity/entity.hpp>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::asset {
class Assets;
}
namespace slash::jobs {
class Pool;
}
namespace slash::world {
class World;
struct VoxelLighting3D;
}

namespace slash::scene3d {

inline constexpr std::string_view kVoxelGISuffix = ".voxellight.json";

using VoxelGICell = std::array<std::uint32_t, 4>;

struct VoxelGIData {
    std::array<float, 3> bounds_position{0.0F, 0.0F, 0.0F};
    std::array<float, 3> bounds_size{0.0F, 0.0F, 0.0F};
    std::array<std::uint32_t, 3> octree_size{0, 0, 0};
    float baked_exposure = 1.0F;
    std::vector<std::uint32_t> level_counts;
    std::vector<VoxelGICell> cells;

    friend bool operator==(const VoxelGIData&, const VoxelGIData&) = default;
};

[[nodiscard]] json::Value voxel_gi_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_voxel_gi(const json::Value& doc);
[[nodiscard]] Result<VoxelGIData> parse_voxel_gi(const json::Value& doc);
[[nodiscard]] json::Value voxel_gi_json(const VoxelGIData& data);

void add_voxel_gi_types(asset::Assets& assets);

[[nodiscard]] std::array<std::uint32_t, 3> voxel_gi_octree_size(std::array<float, 3> size,
                                                                int subdiv);
[[nodiscard]] int voxel_gi_subdiv(std::string_view name);
[[nodiscard]] world::Affine3D voxel_gi_to_cell(const VoxelGIData& data);

inline constexpr std::uint32_t kVoxelGIMaterialSize = 128;
struct VoxelGIMaterial {
    std::vector<std::array<float, 3>> albedo;
    std::vector<std::array<float, 3>> emission;
    render::CullMode cull_mode = render::CullMode::Back;
};
[[nodiscard]] VoxelGIMaterial voxel_gi_material(const world::Surface3D& standard,
                                                const render::Image* albedo,
                                                const render::Image* emission, float exposure);

struct VoxelGIMesh {
    world::Affine3D transform;
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    struct Surface {
        std::uint32_t first_index = 0;
        std::shared_ptr<const VoxelGIMaterial> material;
    };
    std::vector<Surface> surfaces;
};

[[nodiscard]] VoxelGIData voxelize(std::span<const VoxelGIMesh> meshes, std::array<float, 3> size,
                                   int subdiv, float exposure = 1.0F);

inline constexpr std::uint32_t kVoxelGIEmpty = 0xFFFFFFFF;

struct VoxelGIOctree {
    std::vector<std::array<std::uint32_t, 8>> children;
    std::vector<std::uint32_t> level_offsets;
    std::vector<std::uint8_t> distance_field;
};
[[nodiscard]] VoxelGIOctree voxel_gi_octree(const VoxelGIData& data, jobs::Pool* pool = nullptr);

struct VoxelGILight {
    render::LightType type = render::LightType::Directional;
    float energy = 1.0F;
    float radius = 0.0F;
    float attenuation = 1.0F;
    std::array<float, 3> color{1.0F, 1.0F, 1.0F};
    float cos_spot_angle = 0.0F;
    float inv_spot_attenuation = 1.0F;
    std::array<float, 3> position{0.0F, 0.0F, 0.0F};
    std::array<float, 3> direction{0.0F, 0.0F, -1.0F};
    bool has_shadow = false;

    friend bool operator==(const VoxelGILight&, const VoxelGILight&) = default;
};

struct VoxelGISettings {
    float dynamic_range = 2.0F;
    float propagation = 0.5F;
    bool use_two_bounces = true;

    friend bool operator==(const VoxelGISettings&, const VoxelGISettings&) = default;
};

struct VoxelGITexture {
    std::vector<std::array<std::uint32_t, 3>> sizes;
    std::vector<std::vector<std::uint8_t>> levels;
};
[[nodiscard]] VoxelGITexture light_voxel_gi(const VoxelGIData& data, const VoxelGIOctree& octree,
                                            std::span<const VoxelGILight> lights,
                                            const VoxelGISettings& settings,
                                            jobs::Pool* pool = nullptr);

[[nodiscard]] std::vector<VoxelGIMesh>
voxel_gi_meshes(const world::World& world, entt::entity entity, const LightmapSources& sources,
                float exposure, std::vector<Problem>& problems);

void plot_voxel_gi_objects(VoxelGITexture& texture, const VoxelGIData& data,
                           const VoxelGIOctree& octree, std::span<const VoxelGIMesh> objects,
                           std::span<const VoxelGILight> lights, const VoxelGISettings& settings,
                           jobs::Pool* pool = nullptr);

struct VoxelGIAtlas {
    render::Image image;
    std::uint32_t levels = 0;
    std::array<std::array<std::uint32_t, 3>, render::kMaxVoxelGILevels> placement{};
};
[[nodiscard]] Result<VoxelGIAtlas> voxel_gi_atlas(const VoxelGITexture& texture);

[[nodiscard]] render::VoxelGIProbe voxel_gi_probe(const world::VoxelLighting3D& voxel_gi,
                                                  const VoxelGIData& data,
                                                  const VoxelGIAtlas& atlas,
                                                  const world::Affine3D& transform,
                                                  float exposure_normalization = 1.0F);

[[nodiscard]] VoxelGILight voxel_gi_light(const render::Light3D& light, float indirect_energy,
                                          const VoxelGIData& data,
                                          const world::Affine3D& transform);

struct VoxelGIBake {
    VoxelGIData data;
    std::size_t meshes = 0;
    std::vector<Problem> problems;
};

[[nodiscard]] Result<VoxelGIBake> bake_voxel_gi(const world::World& world, entt::entity entity,
                                                const LightmapSources& sources);

[[nodiscard]] std::vector<Problem> check_voxel_gis(const world::World& world);

}
