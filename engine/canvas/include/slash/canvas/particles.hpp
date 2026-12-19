// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/math.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace slash::canvas {

struct Particle {
    Vec2 position;
    Vec2 previous;
    Vec2 velocity;
    Vec2 axis{1.0F, 0.0F};
    float rotation = 0.0F;
    float scale = 1.0F;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
    float age = 0.0F;
    float lifetime = 1.0F;
    float frame = 0.0F;
    std::uint32_t index = 0;
};

void add_particles_system(world::World& world);

[[nodiscard]] std::uint32_t particle_seed(std::string_view id, int seed);

[[nodiscard]] std::vector<Particle> particles(const world::World& world, entt::entity entity);

[[nodiscard]] std::vector<Particle> simulate(const world::Emitter2D& settings,
                                             const world::Transform2D& transform,
                                             std::uint32_t seed, double seconds,
                                             double tick_seconds);

[[nodiscard]] Vec2 world_position(const world::Emitter2D& settings,
                                  const world::Transform2D& transform, Vec2 position);

using slash::cos_sin;

}
