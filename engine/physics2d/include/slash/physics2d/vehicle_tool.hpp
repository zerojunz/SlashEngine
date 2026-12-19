#pragma once


#include "slash/core/result.hpp"
#include "slash/world/vehicle.hpp"
#include "slash/world/world.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace slash::physics2d {

void add_vehicle_system(world::World& world);

[[nodiscard]] Result<std::shared_ptr<const world::VehicleRecipe>>
vehicle_recipe(const world::World& world, entt::entity vehicle);

[[nodiscard]] Result<std::string> enter_vehicle(world::World& world, entt::entity rider,
                                                entt::entity vehicle, std::string_view seat = {});

[[nodiscard]] Result<void> exit_vehicle(world::World& world, entt::entity rider);

}
