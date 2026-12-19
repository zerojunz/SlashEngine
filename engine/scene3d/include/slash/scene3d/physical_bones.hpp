#pragma once

#include "slash/scene3d/model.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/world/components.hpp"
#include "slash/world/physical_bones.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <utility>
#include <vector>

namespace slash::scene3d {

struct PhysicalBone {
    entt::entity entity{entt::null};
    int bone = -1;
    entt::entity parent{entt::null};
    bool simulating = false;
};

[[nodiscard]] std::vector<PhysicalBone> physical_bones(const world::World& world,
                                                       entt::entity entity, const Model* model);

[[nodiscard]] std::vector<std::pair<entt::entity, entt::entity>>
simulators(const world::World& world);

[[nodiscard]] world::Affine3D body_offset(const world::SimulatedBone3D& bone);

[[nodiscard]] world::PhysicalBoneLinks physical_bone_links(const world::World& world,
                                                           const ModelLoader& load);

void set_global_transform(world::World& world, const world::Tree3D& tree, entt::entity entity,
                          const world::Affine3D& global);
void set_top_level(world::World& world, const world::Tree3D& tree, entt::entity entity,
                   bool top_level);

}
