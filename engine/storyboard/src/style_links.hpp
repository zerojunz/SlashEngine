#pragma once

#include "slash/core/json.hpp"

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace slash::storyboard {

inline bool covers(std::string_view link, std::string_view path) {
    return path.starts_with(link) && (path.size() == link.size() || path[link.size()] == '/');
}

inline bool links(const json::Value& entry, std::string_view path) {
    const json::Value* list = entry.find("links");
    return list != nullptr && list->is_array() &&
           std::ranges::any_of(list->as_array(), [&](const json::Value& link) {
               return link.is_string() && covers(link.as_string(), path);
           });
}

inline std::int64_t integer(const json::Value& entry, std::string_view field) {
    const json::Value* value = entry.find(field);
    return value != nullptr && value->is_int() ? value->as_int() : std::int64_t{0};
}

}
