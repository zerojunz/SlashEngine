#pragma once

#include "slash/core/math.hpp"
#include "slash/render/device.hpp"

#include <cstdint>
#include <vector>

namespace slash::canvas {

[[nodiscard]] std::vector<std::vector<Vec2>>
opaque_to_polygons(const render::Image& image, float epsilon = 2.0F, std::uint8_t alpha = 128);

}
