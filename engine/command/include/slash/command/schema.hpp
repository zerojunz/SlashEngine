#pragma once

#include "slash/command/command.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace slash::command {

using json::property;

[[nodiscard]] json::Value params_schema(json::Object properties, json::Array required = {});

[[nodiscard]] json::Value text_property(std::string_view description);

[[nodiscard]] json::Value integer_property(std::string_view description, std::int64_t minimum,
                                           std::int64_t maximum);

[[nodiscard]] json::Value point_property(std::string_view description);

[[nodiscard]] json::Value string_array(std::string_view description);

[[nodiscard]] Reply param_error(int error_code, std::string_view path, const std::string& message);
[[nodiscard]] Reply param_error(const Error& error, std::string_view path);

[[nodiscard]] Reply unknown_entity(const world::World& world, std::string_view id,
                                   std::string_view path);

}
