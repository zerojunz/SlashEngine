#pragma once

#include <algorithm>
#include <entt/entt.hpp>
#include <vector>

namespace slash::canvas {

inline std::vector<entt::entity> in_creation_order(std::vector<entt::entity> entities) {
    std::ranges::sort(entities, {}, [](entt::entity e) { return entt::to_entity(e); });
    return entities;
}

}
