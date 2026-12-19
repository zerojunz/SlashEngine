#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <cstddef>
#include <span>
#include <vector>

namespace slash::physics2d::detail {

using Polygon = std::vector<Vec2>;

[[nodiscard]] Polygon convex_hull(std::span<const Vec2> points);

[[nodiscard]] std::vector<Polygon> split_convex(std::span<const Vec2> hull, std::size_t max_points);

[[nodiscard]] Result<std::vector<Polygon>> decompose(std::span<const Vec2> points,
                                                     std::size_t max_points);

}
