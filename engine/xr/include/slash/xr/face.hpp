// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace slash::xr {

inline constexpr std::size_t kFaceShapeCount = 143;
inline constexpr std::string_view kFaceTracker = "/user/face_tracker";

[[nodiscard]] std::string_view face_shape_name(std::size_t shape);

[[nodiscard]] std::optional<std::size_t> face_shape_named(std::string_view name);

[[nodiscard]] std::span<const std::size_t> face_shape_parts(std::size_t shape);

[[nodiscard]] std::map<std::string, std::size_t>
face_blend_mapping(std::span<const std::string> names);

void fill_blended_shapes(std::span<float, kFaceShapeCount> weights,
                         std::span<bool, kFaceShapeCount> given);

}
