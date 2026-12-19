#pragma once

#include "slash/render/device.hpp"

namespace slash::library {

[[nodiscard]] double seam_ratio(const render::Image& image);

inline constexpr double kSeamless = 1.5;

[[nodiscard]] render::Image make_seamless(const render::Image& image);

[[nodiscard]] render::Image normal_map(const render::Image& image);

[[nodiscard]] render::Image roughness_map(const render::Image& image);

}
