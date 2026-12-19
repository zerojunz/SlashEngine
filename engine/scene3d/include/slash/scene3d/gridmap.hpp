// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/primitive.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/scene3d/surface.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <cstddef>
#include <cstdint>
#include <entt/entity/entity.hpp>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::scene3d {

inline constexpr std::string_view kMeshLibrarySuffix = ".blocks.json";

struct MeshLibraryItem {
    std::string mesh;
    std::optional<Primitive> primitive;
    std::optional<world::Surface3D> material;
    world::Affine3D mesh_transform;
    std::string mesh_cast_shadow = "on";
    std::vector<world::Collider3D> shapes;
    std::string navigation_mesh;
    world::Affine3D navigation_mesh_transform;
    std::uint32_t navigation_layers = 1;
};

struct MeshLibrary {
    std::map<std::string, MeshLibraryItem, std::less<>> items;
};

[[nodiscard]] json::Value mesh_library_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_mesh_library(const json::Value& given);

[[nodiscard]] Result<MeshLibrary> parse_mesh_library(const json::Value& given);

void add_mesh_library_type(asset::Assets& assets);


inline constexpr int kOrientations = 24;

[[nodiscard]] world::Affine3D orientation_basis(int orientation);

[[nodiscard]] int orientation_index(const world::Affine3D& basis);

struct GridItem {
    std::string item;
    int orientation = 0;

    friend bool operator==(const GridItem&, const GridItem&) = default;
};

struct GridCellOrder {
    bool operator()(Vec3i a, Vec3i b) const {
        return std::tie(a.y, a.z, a.x) < std::tie(b.y, b.z, b.x);
    }
};
using GridCells = std::map<Vec3i, GridItem, GridCellOrder>;

inline constexpr int kMinGridCell = -32768;
inline constexpr int kMaxGridCell = 32767;

[[nodiscard]] std::string grid_item_text(const GridItem& item);
[[nodiscard]] Result<GridItem> parse_grid_item(std::string_view text);

[[nodiscard]] Result<GridCells> decode_grid_cells(const world::BlockMap3D& map);

[[nodiscard]] std::vector<json::ValidationError> validate_grid_cells(const world::BlockMap3D& map);

void encode_grid_cells(const GridCells& cells, world::BlockMap3D& map);

[[nodiscard]] Vec3 map_to_local(const world::BlockMap3D& map, Vec3i cell);
[[nodiscard]] Vec3i local_to_map(const world::BlockMap3D& map, Vec3 local);

[[nodiscard]] world::Affine3D cell_transform(const world::BlockMap3D& map, Vec3i cell,
                                             int orientation);

[[nodiscard]] Vec3i octant_of(const world::BlockMap3D& map, Vec3i cell);


struct GridSurface {
    MeshSurface mesh;
    std::string cast_shadow = "on";
};

struct GridOctant {
    Vec3i key;
    std::uint64_t version = 0;
    std::vector<GridSurface> surfaces;
    std::size_t triangles = 0;
};

struct GridShape {
    Vec3i cell;
    world::Collider3D shape;
    world::Affine3D local;
};

struct GridRegion {
    Vec3i cell;
    std::string navigation_mesh;
    world::Affine3D local;
    std::uint32_t navigation_layers = 1;
};

struct GridMesh {
    std::vector<std::shared_ptr<const GridOctant>> octants;
    std::shared_ptr<const std::vector<GridShape>> shapes;
    std::vector<GridRegion> regions;
    std::size_t cells = 0;
    std::size_t triangles = 0;
    std::vector<Problem> problems;
};

[[nodiscard]] std::shared_ptr<const GridMesh> grid_mesh(const world::World& world,
                                                        entt::entity entity);

using MeshLibraryLoader =
    std::function<Result<std::shared_ptr<const MeshLibrary>>(const std::string& path)>;

void install_gridmap(world::World& world, ModelLoader models, MeshLibraryLoader libraries);

struct GridBody {
    entt::entity entity = entt::null;
    std::uint32_t layer = 1;
    std::uint32_t mask = 1;
    float friction = 1.0F;
    float bounce = 0.0F;
    std::shared_ptr<const std::vector<GridShape>> shapes;
};
[[nodiscard]] std::vector<GridBody> grid_bodies(const world::World& world);

[[nodiscard]] std::vector<Problem> check_gridmaps(const world::World& world);

}
