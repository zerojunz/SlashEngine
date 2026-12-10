#pragma once

#include "slash/world/world.hpp"

#include <algorithm>
#include <cstddef>
#include <unordered_map>
#include <vector>

namespace slash::world {

// The entities with a Transform in the order they were made.
template <typename Transform>
std::vector<entt::entity> made_order(const World& world) {
    std::vector<entt::entity> entities;
    for (const entt::entity entity : world.ecs().view<const Transform>()) {
        entities.push_back(entity);
    }
    std::ranges::sort(entities, {}, [](entt::entity entity) { return entt::to_entity(entity); });
    return entities;
}

// Each child's parent among the entities with a Transform, listed in the order they were made.
// A cycle is broken at its first entity in that order, which becomes a root.
template <typename Transform>
std::unordered_map<entt::entity, entt::entity>
link_parents(const World& world, const std::vector<entt::entity>& entities) {
    const auto& ecs = world.ecs();
    std::unordered_map<entt::entity, entt::entity> parents;
    for (const entt::entity entity : entities) {
        for (const entt::entity child : ecs.get<Transform>(entity).children) {
            if (child == entity || !world.valid(child) || !ecs.all_of<Transform>(child)) {
                continue;
            }
            parents.try_emplace(child, entity);
        }
    }
    const auto parent_of = [&](entt::entity entity) {
        const auto found = parents.find(entity);
        return found != parents.end() ? found->second : entt::entity{entt::null};
    };
    for (const entt::entity entity : entities) {
        const auto link = parents.find(entity);
        if (link == parents.end()) {
            continue;
        }
        entt::entity up = link->second;
        for (std::size_t steps = 0; steps <= parents.size() && up != entt::null; ++steps) {
            if (up == entity) {
                parents.erase(link);
                break;
            }
            up = parent_of(up);
        }
    }
    return parents;
}

} // namespace slash::world
