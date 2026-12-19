#pragma once


#include "slash/core/math.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace slash::npc {

inline constexpr std::size_t kCrowdAgentFloats = 11;

struct CrowdAgent {
    Vec3 position{};
    Vec3 velocity{};
    Vec3 goal{};
    Vec3 corner{};
};
[[nodiscard]] CrowdAgent crowd_agent(const std::vector<float>& agents, std::size_t index);

struct CrowdStats {
    int count = 0;
    std::array<int, 4> lod{};
    std::int64_t arrived = 0;
    float average_speed = 0.0F;
    int stopped = 0;
    Vec3 low{};
    Vec3 high{};
};
[[nodiscard]] CrowdStats crowd_stats(const world::World& world, entt::entity entity);

void install_crowds(world::World& world);

}
