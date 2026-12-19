// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/canvas/light.hpp"
#include "slash/core/math.hpp"
#include "slash/render/device.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace slash::canvas {

inline constexpr Vec4 kCollisionColor{0.0F, 0.6F, 0.7F, 0.42F};

struct CollisionShapes {
    std::vector<render::Vertex2D> vertices;
    std::size_t shapes = 0;
    std::size_t tiles = 0;
};

[[nodiscard]] CollisionShapes collision_shapes(const world::World& world,
                                               const TransformOf& transform_of = {},
                                               Vec4 color = kCollisionColor);

[[nodiscard]] std::vector<std::uint32_t> triangulate(std::span<const Vec2> points);

}
