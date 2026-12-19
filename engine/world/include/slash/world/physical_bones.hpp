#pragma once

#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <entt/entity/entity.hpp>
#include <functional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slash::world {

enum class PhysicalBoneMode : std::uint8_t {
    Static,
    Off,
    Follow,
    Simulate,
};

struct PhysicalBoneLink {
    PhysicalBoneMode mode = PhysicalBoneMode::Static;
    entt::entity parent{entt::null};
    std::vector<entt::entity> exceptions{}; // NOLINT(readability-redundant-member-init)

    friend bool operator==(const PhysicalBoneLink&, const PhysicalBoneLink&) = default;
};

using PhysicalBoneLinks = std::vector<std::pair<entt::entity, PhysicalBoneLink>>;
using PhysicalBoneLinker = std::function<PhysicalBoneLinks(const World& world)>;

void set_physical_bone_linker(World& world, PhysicalBoneLinker linker);
[[nodiscard]] PhysicalBoneLinks physical_bone_links(const World& world);

using PhysicalBoneTargets = std::unordered_map<entt::entity, Affine3D>;
void set_physical_bone_targets(World& world, PhysicalBoneTargets targets);
[[nodiscard]] const PhysicalBoneTargets* physical_bone_targets(const World& world);

}
