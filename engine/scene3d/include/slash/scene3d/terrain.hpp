#pragma once

#include "slash/asset/assets.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <entt/entity/entity.hpp>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::scene3d {

inline constexpr std::string_view kHeightmapSuffix = ".height.png";

void add_heightmap_type(asset::Assets& assets);

inline constexpr int kSeamLeft = 1;
inline constexpr int kSeamRight = 2;
inline constexpr int kSeamBottom = 4;
inline constexpr int kSeamTop = 8;

inline constexpr int kTerrainRangeBlock = 16;

struct TerrainData {
    int resolution = 0;
    std::vector<float> heights;
    std::shared_ptr<const render::Image> splatmap;
    std::shared_ptr<const render::Image> colormap;
    std::vector<std::array<float, 2>> ranges;
    int range_size = 0;
    float lowest = 0.0F;
    float highest = 0.0F;
    std::uint64_t version = 0;
    std::vector<Problem> problems;

    [[nodiscard]] bool empty() const noexcept { return heights.empty(); }
    [[nodiscard]] float height(int x, int z) const;
    [[nodiscard]] float interpolated_height(float x, float z) const;
    [[nodiscard]] bool hole(int x, int z) const;
    [[nodiscard]] std::array<float, 2> point_range(int x, int z) const;
};

inline constexpr float kCraterRimReach = 1.5F;
inline constexpr float kCraterRim = 0.2F;

void dig_crater(std::vector<float>& heights, int resolution, const world::TerrainCrater& crater);

void update_ranges(TerrainData& data);

[[nodiscard]] std::vector<float> decode_heights(const render::Gray16& values, Vec2 range);
[[nodiscard]] render::Gray16 encode_heights(const std::vector<float>& heights, int resolution,
                                            Vec2 range);

[[nodiscard]] std::shared_ptr<const TerrainData> terrain_data(const world::World& world,
                                                              entt::entity entity);

[[nodiscard]] world::Affine3D terrain_transform(const world::Terrain3D& terrain, int resolution,
                                                const world::Affine3D& global);

[[nodiscard]] int terrain_lod_count(int resolution, int chunk_size);

struct TerrainChunk {
    int x = 0;
    int z = 0;
    int lod = 0;
    int seams = 0;

    friend bool operator==(const TerrainChunk&, const TerrainChunk&) = default;
};

[[nodiscard]] std::vector<TerrainChunk> terrain_chunks(const TerrainData& data, int chunk_size,
                                                       float lod_scale, Vec3 viewer);

[[nodiscard]] std::vector<std::uint32_t> terrain_indices(int quads_x, int quads_z, int seams);

[[nodiscard]] std::vector<render::Vertex3D>
terrain_chunk_vertices(const TerrainData& data, int chunk_size, const TerrainChunk& chunk);

[[nodiscard]] render::Image terrain_normals(const TerrainData& data, Vec3 map_scale);

[[nodiscard]] Vec3 terrain_normal(const TerrainData& data, Vec3 map_scale, float x, float z);

[[nodiscard]] std::vector<Vec3> terrain_faces(const TerrainData& data);

using HeightmapLoader =
    std::function<Result<std::shared_ptr<const render::Gray16>>(const std::string& path)>;

void install_terrain(world::World& world, HeightmapLoader heightmaps, ImageLoader images);

struct TerrainBody {
    entt::entity entity = entt::null;
    std::uint32_t layer = 1;
    std::uint32_t mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::shared_ptr<const TerrainData> data;
    Vec3 map_scale{1.0F, 1.0F, 1.0F};
    bool centered = false;
};
[[nodiscard]] std::vector<TerrainBody> terrain_bodies(const world::World& world);

[[nodiscard]] std::vector<Problem> check_terrains(const world::World& world);


struct TerrainNoise {
    int seed = 0;
    Vec2 offset;
    float base_height = -50.0F;
    float height_range = 150.0F;
    float scale = 100.0F;
    float roughness = 0.4F;
    float curve = 1.0F;
    int octaves = 6;
    int erosion_steps = 0;
    float erosion_weight = 0.5F;
    float erosion_slope_factor = 0.0F;
    Vec2 erosion_slope_direction;
    bool erosion_slope_invert = false;
    float dilation = 0.0F;
    float island_weight = 0.0F;
    float island_sharpness = 0.0F;
    float island_height_ratio = -1.0F;
    float island_shape = 0.0F;
    std::vector<float> values;
};
[[nodiscard]] std::vector<float> generate_heights(const TerrainNoise& noise, int resolution,
                                                  const std::vector<float>* additive = nullptr);

enum class BrushMode : std::uint8_t {
    Raise,
    Lower,
    Smooth,
    Flatten,
    Level,
    Splat,
    Color,
    Hole,
    Unhole,
};

struct BrushDab {
    BrushMode mode = BrushMode::Raise;
    Vec2 center;
    float radius = 8.0F;
    float falloff = 0.5F;
    float opacity = 1.0F;
    float amount = 1.0F;
    float height = 0.0F;
    int texture = 0;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    float slope_min = 0.0F;
    float slope_max = 1.0F;
    Vec3 map_scale{1.0F, 1.0F, 1.0F};
};

struct TerrainMaps {
    int resolution = 0;
    std::vector<float> heights;
    std::vector<std::uint8_t> splat;
    std::vector<std::uint8_t> color;
};

[[nodiscard]] std::array<int, 4> brush_rect(const BrushDab& dab, int resolution);

std::size_t paint(TerrainMaps& maps, const BrushDab& dab);

}
