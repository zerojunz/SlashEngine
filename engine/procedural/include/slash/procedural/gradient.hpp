#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace slash::procedural {

enum class GradientInterpolation : std::uint8_t { Linear, Constant, Cubic };
enum class GradientColorSpace : std::uint8_t { Srgb, LinearSrgb, Oklab };

struct GradientStop {
    float offset = 0.0F;
    Vec4 color{0.0F, 0.0F, 0.0F, 1.0F};
};

struct Gradient {
    std::vector<GradientStop> points{{0.0F, {0.0F, 0.0F, 0.0F, 1.0F}},
                                     {1.0F, {1.0F, 1.0F, 1.0F, 1.0F}}};
    GradientInterpolation interpolation_mode = GradientInterpolation::Linear;
    GradientColorSpace interpolation_color_space = GradientColorSpace::Srgb;

    [[nodiscard]] Vec4 color_at(float offset) const;
};

[[nodiscard]] json::Value gradient_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_gradient(const json::Value& doc,
                                                                   const std::string& at = "");

[[nodiscard]] Result<Gradient> parse_gradient(const json::Value& doc);

[[nodiscard]] json::Value gradient_to_json(const Gradient& gradient);

[[nodiscard]] Vec4 srgb_to_linear(Vec4 color);
[[nodiscard]] Vec4 linear_to_srgb(Vec4 color);
[[nodiscard]] Vec4 linear_to_oklab(Vec4 color);
[[nodiscard]] Vec4 oklab_to_linear(Vec4 color);

}
