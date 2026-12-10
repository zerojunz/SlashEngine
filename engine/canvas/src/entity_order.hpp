#pragma once

#include <algorithm>
#include <entt/entt.hpp>
#include <vector>

namespace slash::canvas {

// The entities in the order they were made, so what is drawn from them comes out the same every
// run.
inline std::vector<entt::entity> in_creation_order(std::vector<entt::entity> entities) {
    std::ranges::sort(entities, {}, [](entt::entity e) { return entt::to_entity(e); });
    return entities;
}

} // namespace slash::canvas
