#pragma once

// Crowds of many agents, as Unreal's Mass: a Crowd3D holds its agents as numbers rather than
// entities, and the crowds system moves them in bulk. Each agent walks to a goal along the
// navigation map's paths (or straight, with none), steering apart from its neighbours found in a
// grid, and picks another goal when it arrives. How often an agent moves depends on how far it is
// from the viewer, as Mass's level of detail: near ones every tick, then every 4th, then every
// 16th, and those past the cull distance aren't drawn. A ModelInstances3D on the same entity draws
// one instance per agent shown, facing the way it walks.

#include "slash/core/math.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace slash::npc {

// Numbers an agent takes in Crowd3D::agents.
inline constexpr std::size_t kCrowdAgentFloats = 11;

// One agent, read from a Crowd3D.
struct CrowdAgent {
    Vec3 position{};
    Vec3 velocity{}; // y 0
    Vec3 goal{};
    Vec3 corner{}; // the next corner of its path
};
[[nodiscard]] CrowdAgent crowd_agent(const std::vector<float>& agents, std::size_t index);

// What a crowd is doing, as crowd.get reports it.
struct CrowdStats {
    int count = 0;
    std::array<int, 4> lod{}; // agents near, middle, far and culled
    std::int64_t arrived = 0;
    float average_speed = 0.0F;
    int stopped = 0; // agents moving at under a tenth of their speed
    Vec3 low{};      // the box round every agent
    Vec3 high{};
};
[[nodiscard]] CrowdStats crowd_stats(const world::World& world, entt::entity entity);

// Adds the "crowds" system (priority 963, after perception); npc::install calls it.
void install_crowds(world::World& world);

} // namespace slash::npc
