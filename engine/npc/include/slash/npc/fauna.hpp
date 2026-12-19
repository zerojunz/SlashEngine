#pragma once


#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <string_view>

namespace slash::world {
struct CreatureRecipe;
}

namespace slash::npc {

void add_fauna(world::World& world);

void pose_creature_cutout(world::World& world, entt::entity creature,
                          const world::CreatureRecipe& recipe, std::string_view animation,
                          double time);

[[nodiscard]] world::CreatureMind* creature_mind(world::World& world, entt::entity creature);

struct Feeding {
    bool tamed = false;
};

[[nodiscard]] Result<Feeding> feed(world::World& world, entt::entity creature, entt::entity person,
                                   std::string_view food);
[[nodiscard]] Result<void> ride(world::World& world, entt::entity creature, entt::entity rider);
[[nodiscard]] Result<void> dismount(world::World& world, entt::entity creature);
[[nodiscard]] Result<void> steer(world::World& world, entt::entity creature, Vec3 direction);
[[nodiscard]] Result<void> release(world::World& world, entt::entity creature);
[[nodiscard]] Result<void> scare(world::World& world, entt::entity creature, entt::entity from);

}
