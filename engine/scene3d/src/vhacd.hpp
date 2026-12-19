#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace slash::scene3d::detail {

struct VhacdHull {
    std::vector<double> points;
    std::vector<std::uint32_t> triangles;
};

[[nodiscard]] VhacdHull vhacd_hull(std::span<const float> points, std::uint32_t max_points);

struct VhacdSettings {
    std::uint32_t max_hulls = 16;
    std::uint32_t resolution = 10000;
    std::uint32_t max_points = 32;
    double volume_error_percent = 1.0;
    std::uint32_t max_depth = 10;
    bool shrink_wrap = true;
};

[[nodiscard]] std::vector<VhacdHull> vhacd_decompose(std::span<const float> points,
                                                     std::span<const std::uint32_t> triangles,
                                                     const VhacdSettings& settings);

}
