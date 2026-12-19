#pragma once

#include "slash/scene3d/ik.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <functional>
#include <vector>

namespace slash::scene3d {

[[nodiscard]] entt::entity attachment_skeleton(const world::World& world, const world::Tree3D& tree,
                                               entt::entity attachment);

void place_attachments(world::World& world, const ModelLoader& load);

[[nodiscard]] std::vector<ModifierProblem>
check_attachments(const world::World& world,
                  const std::function<const Model*(entt::entity)>& model_of);

}
