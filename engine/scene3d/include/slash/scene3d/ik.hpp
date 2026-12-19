// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/scene3d/model.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <functional>
#include <string>
#include <vector>

namespace slash::scene3d {

using Placer = std::function<world::Affine3D(entt::entity)>;

[[nodiscard]] bool has_modifiers(const world::World& world, entt::entity entity);

void apply_modifiers(const world::World& world, entt::entity entity, const Model& model,
                     const world::Affine3D& place, const Placer& global,
                     std::vector<NodePose>& pose);

void add_modifier_system(world::World& world, ModelLoader load);

struct ModifierProblem {
    entt::entity entity{entt::null};
    std::string path;
    std::string message;
};
[[nodiscard]] std::vector<ModifierProblem> check_modifiers(const world::World& world,
                                                           entt::entity entity, const Model* model);
[[nodiscard]] std::vector<ModifierProblem> check_stray_modifiers(const world::World& world);

}
