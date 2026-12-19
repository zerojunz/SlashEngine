#pragma once

#include "slash/core/math.hpp"
#include "slash/render/device.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace slash::canvas {

enum class DistortionMode : std::uint8_t { Heat, Shockwave, Ripple, Lens };

struct Distortion {
    Vec2f center;
    float radius = 0.0F;
    DistortionMode mode = DistortionMode::Heat;
    float strength = 0.0F;
    float progress = 0.5F;
    float width = 0.25F;
    float frequency = 3.0F;
    float speed = 1.0F;
    std::uint32_t seed = 0;
};

[[nodiscard]] std::vector<Distortion> distortions(const world::World& world, Vec2f size,
                                                  bool with_3d);

[[nodiscard]] Vec2f distortion_offset(std::span<const Distortion> distortions, Vec2f point,
                                      double time);

[[nodiscard]] std::vector<render::Vertex2D> distortion_mesh(std::span<const Distortion> distortions,
                                                            Vec2f size, double time,
                                                            std::uint32_t columns = 96);

}
