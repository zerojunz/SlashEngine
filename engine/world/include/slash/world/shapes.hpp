#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"

#include <string_view>
#include <vector>

namespace slash::world {

inline constexpr std::string_view kShapesSuffix = ".shapes.json";

[[nodiscard]] bool is_shapes_path(std::string_view path);

[[nodiscard]] const json::Value& shapes_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_shapes(const json::Value& doc);

}
