#pragma once

#include "slash/command/command.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <string>
#include <string_view>

// What every module that registers commands writes its params schemas and its errors with.
namespace slash::command {

using json::property;

// A command's params schema: an object that takes only these properties and must have those
// `required` names.
[[nodiscard]] json::Value params_schema(json::Object properties, json::Array required = {});

// A string property that can't be empty.
[[nodiscard]] json::Value text_property(std::string_view description);

// An integer property from `minimum` to `maximum`.
[[nodiscard]] json::Value integer_property(std::string_view description, std::int64_t minimum,
                                           std::int64_t maximum);

// A point as an array of numbers: two in 2D, three in 3D.
[[nodiscard]] json::Value point_property(std::string_view description);

// An array of strings.
[[nodiscard]] json::Value string_array(std::string_view description);

// A failure about one param: `path` is its JSON Pointer inside the params, which the message
// starts with and the reply's data holds as {"path": ...}.
[[nodiscard]] Reply param_error(int error_code, std::string_view path, const std::string& message);
// The same for an engine Error, with the code Reply::failure gives it.
[[nodiscard]] Reply param_error(const Error& error, std::string_view path);

// The failure for an `id` no entity has, with the closest ID that exists ("did you mean").
[[nodiscard]] Reply unknown_entity(const world::World& world, std::string_view id,
                                   std::string_view path);

} // namespace slash::command
