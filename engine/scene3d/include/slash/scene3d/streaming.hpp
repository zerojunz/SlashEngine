#pragma once

#include "slash/core/math.hpp"
#include "slash/scene3d/scene3d.hpp"

#include <entt/entity/entity.hpp>
#include <optional>
#include <string>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::scene3d {

void add_streaming_system(world::World& world);

[[nodiscard]] std::string streamed_root_id(std::string_view id);

struct StreamedCell {
    entt::entity entity = entt::null;
    bool loaded = false;
    std::optional<float> distance;
};

[[nodiscard]] std::vector<StreamedCell> streamed_cells(const world::World& world);

[[nodiscard]] std::vector<Problem> check_streaming(const world::World& world);

}
