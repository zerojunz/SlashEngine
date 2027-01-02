#pragma once

#include "slash/core/math.hpp"
#include "slash/render/image.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace slash::jobs {
class Pool;
}

namespace slash::render {

struct RegionDifference {
    std::string region;
    double mean = 0.0;
    double p95 = 0.0;
    std::uint32_t pixels = 0;
};

[[nodiscard]] double pixels_per_degree(int width_px, double sensor_width_mm, double focal_mm);

[[nodiscard]] std::vector<RegionDifference>
perceptual_difference(const Image& a, const Image& b, const Image& regions,
                      std::span<const std::pair<std::string, Vec4>> region_colors,
                      double pixels_per_degree, jobs::Pool* pool = nullptr);

}
