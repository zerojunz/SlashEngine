#pragma once


#include "slash/scene3d/gridmap.hpp"

#include <vector>

namespace slash::world {
class World;
}

namespace slash::scene3d {

void install_foliage_collision(world::World& world);

[[nodiscard]] std::vector<GridBody> foliage_bodies(const world::World& world);

}
