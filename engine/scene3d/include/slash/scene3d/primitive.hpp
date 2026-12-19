// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/result.hpp"
#include "slash/render/mesh.hpp"
#include "slash/world/components.hpp"

#include <array>
#include <cstdint>
#include <entt/entity/entity.hpp>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::scene3d {

struct MeshData {
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
};

[[nodiscard]] MeshData box_mesh(const world::BoxGeometry& box);
[[nodiscard]] MeshData sphere_mesh(const world::SphereGeometry& sphere);
[[nodiscard]] MeshData cylinder_mesh(const world::CylinderGeometry& cylinder);
[[nodiscard]] MeshData capsule_mesh(const world::CapsuleGeometry& capsule);
[[nodiscard]] MeshData plane_mesh(const world::PlaneGeometry& plane);
[[nodiscard]] MeshData quad_mesh(const world::QuadGeometry& quad);
[[nodiscard]] MeshData prism_mesh(const world::PrismGeometry& prism);
[[nodiscard]] MeshData torus_mesh(const world::TorusGeometry& torus);

using Primitive = std::variant<world::BoxGeometry, world::SphereGeometry, world::CylinderGeometry,
                               world::CapsuleGeometry, world::PlaneGeometry, world::QuadGeometry,
                               world::PrismGeometry, world::TorusGeometry>;

inline constexpr std::array<std::string_view, 8> kPrimitiveNames = {
    "BoxGeometry",   "SphereGeometry", "CylinderGeometry", "CapsuleGeometry",
    "PlaneGeometry", "QuadGeometry",   "PrismGeometry",    "TorusGeometry"};

[[nodiscard]] Result<std::optional<Primitive>> primitive_of(const world::World& world,
                                                            entt::entity entity);

[[nodiscard]] Result<void> check_primitive(const Primitive& primitive);

[[nodiscard]] Result<MeshData> make_mesh(const Primitive& primitive);

}
