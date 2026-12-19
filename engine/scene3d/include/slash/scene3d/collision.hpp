#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <entt/entity/entity.hpp>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace slash::scene3d {

[[nodiscard]] ModelCollision convex_hull(std::span<const Vec3> points, std::size_t max_points = 0);

struct DecomposeOptions {
    std::size_t max_hulls = 16;
    std::size_t max_points = 32;
    std::uint32_t resolution = 10000;
};

[[nodiscard]] std::vector<ModelCollision> convex_decompose(std::span<const Vec3> points,
                                                           std::span<const std::uint32_t> indices,
                                                           const DecomposeOptions& options = {});

[[nodiscard]] Result<std::size_t> generate_collision(Model& model, std::string_view kind,
                                                     const DecomposeOptions& options = {});

[[nodiscard]] std::vector<world::Collider3D> collision_shapes(const Model& model);

[[nodiscard]] std::shared_ptr<const std::vector<world::Collider3D>>
model_shapes(const world::World& world, entt::entity entity);

void install_model_collision(world::World& world, ModelLoader models);

struct ModelBody {
    entt::entity entity = entt::null;
    std::shared_ptr<const std::vector<world::Collider3D>> shapes;
};
[[nodiscard]] std::vector<ModelBody> model_bodies(const world::World& world);

}
