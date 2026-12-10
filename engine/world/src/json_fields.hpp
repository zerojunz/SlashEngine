#pragma once

// Readers for the fields of the JSON files that recipes and profiles are made of.

#include "slash/core/json.hpp"
#include "slash/core/math.hpp"

#include <string>
#include <string_view>

namespace slash::world::detail {

// Sets out to the string at key, if the document has one.
inline void read(const json::Value& doc, std::string_view key, std::string& out) {
    if (const json::Value* value = doc.find(key); value != nullptr) {
        out = value->as_string();
    }
}

// Sets out to the color at key (alpha 1 when it has three numbers), if the document has one.
inline void read(const json::Value& doc, std::string_view key, Vec4& out) {
    if (const json::Value* value = doc.find(key); value != nullptr) {
        const json::Array& items = value->as_array();
        out = {static_cast<float>(items[0].as_double()), static_cast<float>(items[1].as_double()),
               static_cast<float>(items[2].as_double()),
               items.size() > 3 ? static_cast<float>(items[3].as_double()) : 1.0F};
    }
}

// A number's value as a float, or the fallback where the value is missing or not a number.
inline float number(const json::Value* value, float fallback) {
    return value != nullptr && value->is_number() ? static_cast<float>(value->as_double())
                                                  : fallback;
}

// A color from an array of three or four numbers (alpha 1 with three), or the fallback.
inline Vec4 color_of(const json::Value* value, Vec4 fallback) {
    if (value == nullptr || !value->is_array()) {
        return fallback;
    }
    const json::Array& items = value->as_array();
    Vec4 out = fallback;
    out.x = static_cast<float>(items[0].as_double());
    out.y = static_cast<float>(items[1].as_double());
    out.z = static_cast<float>(items[2].as_double());
    out.w = items.size() > 3 ? static_cast<float>(items[3].as_double()) : 1.0F;
    return out;
}

// The object at key, or null where the document has none.
inline const json::Value* section(const json::Value& doc, std::string_view key) {
    const json::Value* value = doc.find(key);
    return value != nullptr && value->is_object() ? value : nullptr;
}

} // namespace slash::world::detail
