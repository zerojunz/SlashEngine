#pragma once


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

inline constexpr std::uint32_t kMaxSplineMeshCopies = 4096;

struct BentMesh {
    std::vector<MeshSurface> surfaces;
    std::uint32_t copies = 0;
    float start = 0.0F;
    float end = 0.0F;
    float model_length = 0.0F;
    Vec3 min;
    Vec3 max;
};

[[nodiscard]] Result<BentMesh> bend_mesh(const std::shared_ptr<const Model>& model,
                                         const std::string& path, const world::Curve3D& curve,
                                         const world::SplineMesh3D& spline, entt::entity entity);

[[nodiscard]] entt::entity spline_mesh_path(const world::World& world, entt::entity entity);

}
