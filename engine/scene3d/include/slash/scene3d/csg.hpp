#pragma once

#include "slash/core/math.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/primitive.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/scene3d/surface.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <entt/entity/entity.hpp>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::scene3d {

using CsgShape = std::variant<world::SolidGroup3D, world::SolidBox3D, world::SolidSphere3D,
                              world::SolidCylinder3D, world::SolidTorus3D, world::SolidExtrusion3D,
                              world::SolidMesh3D>;

inline constexpr std::array<std::string_view, 7> kCsgNames = {
    "SolidGroup3D", "SolidBox3D",       "SolidSphere3D", "SolidCylinder3D",
    "SolidTorus3D", "SolidExtrusion3D", "SolidMesh3D"};

struct CsgSettings {
    std::string operation = "union";
    bool calculate_tangents = true;
    bool use_collision = false;
    std::uint32_t collision_layer = 1;
    std::uint32_t collision_mask = 1;
    std::uint32_t layers = 1;
    std::string cast_shadow = "on";
};
[[nodiscard]] CsgSettings csg_settings(const CsgShape& shape);

[[nodiscard]] std::optional<CsgShape> csg_shape_of(const world::World& world, entt::entity entity);

[[nodiscard]] bool is_csg_root(const world::World& world, const world::Tree3D& tree,
                               entt::entity entity);

[[nodiscard]] std::vector<entt::entity> csg_roots(const world::World& world,
                                                  const world::Tree3D& tree);

struct CsgMesh {
    std::uint64_t version = 0;
    std::vector<MeshSurface> surfaces;
    std::shared_ptr<const std::vector<Vec3>> collision;
    std::size_t triangles = 0;
    Vec3 min;
    Vec3 max;
    std::vector<Problem> problems;
};

[[nodiscard]] std::shared_ptr<const CsgMesh> csg_mesh(const world::World& world,
                                                      const world::Tree3D& tree, entt::entity root);

struct CsgTree {
    CsgShape shape;
    world::Affine3D local;
    std::optional<world::Surface3D> material;
    std::shared_ptr<const Model> model;
    std::optional<Primitive> primitive;
    std::optional<world::Spline3D> path;
    std::string where;
    std::vector<CsgTree> children;
};

[[nodiscard]] std::shared_ptr<const CsgMesh> csg_mesh(const CsgTree& root);

void install_csg(world::World& world, ModelLoader load);

struct CsgBody {
    entt::entity entity = entt::null;
    std::uint32_t layer = 1;
    std::uint32_t mask = 1;
    std::shared_ptr<const std::vector<Vec3>> faces;
};
[[nodiscard]] std::vector<CsgBody> csg_bodies(const world::World& world, const world::Tree3D& tree);

[[nodiscard]] std::vector<Problem> check_csg(const world::World& world);

[[nodiscard]] std::vector<int> triangulate(const std::vector<Vec2>& contour);

}
