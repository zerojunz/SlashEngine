#pragma once

#include "slash/world/world.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace slash::scene3d {

// The entities with a component T, in the order they were made.
template <typename T>
std::vector<entt::entity> made_order(const world::World& world) {
    std::vector<entt::entity> out;
    for (const entt::entity entity : world.ecs().view<const T>()) {
        out.push_back(entity);
    }
    std::ranges::sort(out, {}, [](entt::entity entity) { return entt::to_entity(entity); });
    return out;
}

// A number from 0 to 1 as a byte, rounded to the nearest.
static inline std::uint8_t to_byte(float value) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

} // namespace slash::scene3d
