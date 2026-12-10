#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"

#include <string_view>
#include <utility>

// Params schemas several commands share.
namespace slash::command {

// A property that holds any JSON value.
inline json::Value any_property(std::string_view description) {
    json::Value schema;
    schema["description"] = description;
    return schema;
}

// A property that is one of `values`.
inline json::Value enum_property(json::Array values, std::string_view description) {
    json::Value schema;
    schema["enum"] = std::move(values);
    schema["description"] = description;
    return schema;
}

// An object whose values are objects: components keyed by type name.
inline json::Value components_property(std::string_view description) {
    json::Value schema = json::property("object", description);
    schema["additionalProperties"]["type"] = "object";
    return schema;
}

} // namespace slash::command
