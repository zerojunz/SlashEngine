#pragma once

// Spline meshes, as Unreal's SplineMeshComponent: a SplineMesh3D's model bent along a Spline3D's
// curve, in copies end to end or one stretched copy (see SplineMesh3D).

#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/surface.hpp"
#include "slash/world/components.hpp"
#include "slash/world/path.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <entt/entity/entity.hpp>
#include <memory>
#include <string>
#include <vector>

namespace slash::scene3d {

// The most copies a SplineMesh3D lays along its curve.
inline constexpr std::uint32_t kMaxSplineMeshCopies = 4096;

// A model bent along a curve: its surfaces in the path's space, each copy's after the last's,
// with the model's materials; and where along the curve it goes.
struct BentMesh {
    std::vector<MeshSurface> surfaces;
    std::uint32_t copies = 0;
    float start = 0.0F; // meters along the curve
    float end = 0.0F;
    float model_length = 0.0F; // the model's length along forward_axis
    Vec3 min;                  // its bounds, in the path's space
    Vec3 max;
};

// Bends model, loaded from path, along curve as spline says; entity names the model in its
// materials. Fails on a model with no extent along forward_axis, an empty stretch of the curve or
// more than kMaxSplineMeshCopies copies.
[[nodiscard]] Result<BentMesh> bend_mesh(const std::shared_ptr<const Model>& model,
                                         const std::string& path, const world::Curve3D& curve,
                                         const world::SplineMesh3D& spline, entt::entity entity);

// The entity whose Spline3D a SplineMesh3D bends along: its path, else itself if it has a
// Spline3D, else its parent if that has one; null if none does.
[[nodiscard]] entt::entity spline_mesh_path(const world::World& world, entt::entity entity);

} // namespace slash::scene3d
