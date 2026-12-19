#pragma once

#include "slash/core/jobs.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/model.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::scene3d {

enum class MeshMap : std::uint8_t {
    Ao,
    Curvature,
    Thickness,
    Sky,
    WorldNormal,
    Position,
    PartId,
    MaterialId,
    Height,
    Normal,
};

inline constexpr std::array<MeshMap, 10> kMeshMaps{
    MeshMap::Ao,          MeshMap::Curvature, MeshMap::Thickness, MeshMap::Sky,
    MeshMap::WorldNormal, MeshMap::Position,  MeshMap::PartId,    MeshMap::MaterialId,
    MeshMap::Height,      MeshMap::Normal};

[[nodiscard]] std::string_view mesh_map_name(MeshMap map);
[[nodiscard]] std::optional<MeshMap> mesh_map_named(std::string_view name);
[[nodiscard]] bool mesh_map_needs_high(MeshMap map);

struct MeshMapMesh {
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> parts;
    std::vector<std::uint32_t> materials;
    std::vector<std::string> part_names;
    std::vector<std::string> material_names;
};
[[nodiscard]] MeshMapMesh mesh_map_mesh(const Model& model);

struct MeshMapSettings {
    std::uint32_t width = 1024;
    std::uint32_t height = 1024;
    std::vector<MeshMap> maps;
    bool uv2 = false;
    std::uint32_t rays = 32;
    float occlusion_distance = 0.0F;
    float thickness_distance = 0.0F;
    float curvature_radius = 0.0F;
    float cage_distance = 0.0F;
    std::uint32_t padding = 4;
    render::RenderDevice* device = nullptr;
};

struct MeshMapImage {
    MeshMap map = MeshMap::Ao;
    render::Image image;
    std::array<float, 3> stats{};
};

struct MeshMapBake {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<MeshMapImage> maps;
    float coverage = 0.0F;
    float overlap = 0.0F;
    float missed = 0.0F;
    Vec3 min;
    Vec3 max;
    float height_range = 0.0F;
    bool traced_on_gpu = false;
};

[[nodiscard]] std::array<std::uint8_t, 3> mesh_map_id_color(std::uint32_t id);

[[nodiscard]] Result<MeshMapBake> bake_mesh_maps(const MeshMapMesh& low, const MeshMapMesh* high,
                                                 const MeshMapSettings& settings,
                                                 jobs::Pool* pool = nullptr);

struct MeshMapSurface {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> covered;
    std::vector<Vec3> position;
    std::vector<Vec3> normal;
    std::vector<std::int32_t> part;
    std::vector<std::int32_t> material;
    Vec3 min;
    Vec3 max;
    float coverage = 0.0F;
    float texel_density = 0.0F;
};

[[nodiscard]] Result<MeshMapSurface> mesh_map_surface(const MeshMapMesh& low, std::uint32_t width,
                                                      std::uint32_t height,
                                                      std::uint32_t padding = 4);

}
