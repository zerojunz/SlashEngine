// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/render/material.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace slash::render {

enum class LightMode : std::uint8_t {
    Unshaded,
    Normal,
    LightOnly,
};

[[nodiscard]] std::string_view light_mode_name(LightMode mode);
[[nodiscard]] std::optional<LightMode> parse_light_mode(std::string_view name);

enum class LightKind : std::uint8_t {
    Point,
    Directional,
};

enum class ShadowFilter : std::uint8_t { None, Pcf5, Pcf13 };

[[nodiscard]] std::string_view shadow_filter_name(ShadowFilter filter);
[[nodiscard]] std::optional<ShadowFilter> parse_shadow_filter(std::string_view name);

inline constexpr std::size_t kMaxLights = 64;
inline constexpr std::uint32_t kShadowMapWidth = 2048;

struct Light {
    LightKind kind = LightKind::Point;
    BlendMode blend = BlendMode::Add;
    std::array<float, 4> color{1.0F, 1.0F, 1.0F, 1.0F};
    std::array<float, 2> position{};
    float height = 0.0F;
    std::array<float, 6> texture_transform{};
    std::array<float, 4> atlas_rect{0.0F, 0.0F, 1.0F, 1.0F};
    std::uint32_t item_cull_mask = 1;
    std::int32_t z_min = -1024;
    std::int32_t z_max = 1024;
    std::int32_t layer_min = 0;
    std::int32_t layer_max = 0;
    std::int32_t shadow_row = -1;
    ShadowFilter shadow_filter = ShadowFilter::None;
    float shadow_smooth = 0.0F;
    std::array<float, 4> shadow_color{0.0F, 0.0F, 0.0F, 0.0F};
    float shadow_far = 1.0F;
    std::array<float, 2> shadow_origin{};
    float shadow_span = 1.0F;
    float shadow_reach = 1.0F;

    bool operator==(const Light&) const = default;
};

struct ShadowCoord {
    float column = 0.0F;
    float depth = 0.0F;
};
[[nodiscard]] ShadowCoord shadow_coord(const Light& light, std::array<float, 2> position);

[[nodiscard]] std::array<std::uint8_t, 4> encode_shadow_depth(float depth);
inline constexpr std::array<std::uint8_t, 4> kNoShadow{0, 0, 0, 0};
[[nodiscard]] float decode_shadow_depth(const std::array<std::uint8_t, 4>& texel);

[[nodiscard]] std::array<float, 3> map_normal(const std::array<float, 4>& texel,
                                              std::array<float, 2> u_axis,
                                              std::array<float, 2> v_axis);

struct ShadeItem {
    LightMode mode = LightMode::Normal;
    std::uint32_t light_mask = 1;
    std::int32_t z_index = 0;
    std::int32_t layer = 0;
};

struct ShadePixel {
    std::array<float, 2> position{};
    std::array<float, 4> color{1.0F, 1.0F, 1.0F, 1.0F};
    std::optional<std::array<float, 3>> normal;
    std::optional<std::array<float, 4>> specular;
};

using AtlasSampler = std::function<std::array<float, 4>(float u, float v)>;
using ShadowTexel =
    std::function<std::array<std::uint8_t, 4>(std::uint32_t column, std::uint32_t row)>;

struct LightHit {
    std::size_t light = 0;
    std::array<float, 4> color{};
    float shadow = 0.0F;
};

[[nodiscard]] std::array<float, 4> shade(std::span<const Light> lights,
                                         const std::array<float, 4>& ambient, const ShadeItem& item,
                                         const ShadePixel& pixel, const AtlasSampler& atlas,
                                         const ShadowTexel& shadows,
                                         std::vector<LightHit>* hits = nullptr);

[[nodiscard]] std::array<float, 3> color_temperature(float kelvin);
[[nodiscard]] std::array<float, 3> tint_by_temperature(const std::array<float, 3>& color,
                                                       float kelvin);

[[nodiscard]] float directional_light_units(float lux);
[[nodiscard]] float omni_light_units(float lumens);
[[nodiscard]] float spot_light_units(float lumens);
[[nodiscard]] float exposure_normalization(float sensitivity);

}
