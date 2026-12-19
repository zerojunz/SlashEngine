#pragma once

#include "slash/render/splats.hpp"
#include "slash/scene3d/scene3d.hpp"

#include <string_view>
#include <vector>

namespace slash::asset {
class Assets;
}

namespace slash::world {
class World;
}

namespace slash::scene3d {

inline constexpr std::string_view kSplatSuffix = ".ply";

void add_splat_type(asset::Assets& assets);

[[nodiscard]] std::vector<Problem> check_splats(const world::World& world);

}
