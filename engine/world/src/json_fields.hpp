#pragma once


#include "slash/core/json.hpp"
#include "slash/core/math.hpp"

#include <string>
#include <string_view>

namespace slash::world::detail {

inline void read(const json::Value& doc, std::string_view key, std::string& out) {
    if (const json::Value* value = doc.find(key); value != nullptr) {
        out = value->as_string();
    }
}

inline void read(const json::Value& doc, std::string_view key, Vec4& out) {
    if (const json::Value* value = doc.find(key); value != nullptr) {
        const json::Array& items = value->as_array();
        out = {static_cast<float>(items[0].as_double()), static_cast<float>(items[1].as_double()),
               static_cast<float>(items[2].as_double()),
               items.size() > 3 ? static_cast<float>(items[3].as_double()) : 1.0F};
    }
}

inline float number(const json::Value* value, float fallback) {
    return value != nullptr && value->is_number() ? static_cast<float>(value->as_double())
                                                  : fallback;
}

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

inline const json::Value* section(const json::Value& doc, std::string_view key) {
    const json::Value* value = doc.find(key);
    return value != nullptr && value->is_object() ? value : nullptr;
}

}
