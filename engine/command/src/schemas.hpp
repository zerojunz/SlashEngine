#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"

#include <string_view>
#include <utility>

namespace slash::command {

inline json::Value any_property(std::string_view description) {
    json::Value schema;
    schema["description"] = description;
    return schema;
}

inline json::Value enum_property(json::Array values, std::string_view description) {
    json::Value schema;
    schema["enum"] = std::move(values);
    schema["description"] = description;
    return schema;
}

inline json::Value components_property(std::string_view description) {
    json::Value schema = json::property("object", description);
    schema["additionalProperties"]["type"] = "object";
    return schema;
}

}
