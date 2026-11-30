#pragma once

// Properties: "Component/field[/part...]" on an entity, read and written through reflection, for
// synchronizers (multiplayer.cpp) and prediction (prediction.cpp).

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/world/aliases.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <charconv>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::net::detail {

[[nodiscard]] inline std::vector<std::string_view> split_path(std::string_view path) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t end = std::min(path.find('/', start), path.size());
        parts.push_back(path.substr(start, end - start));
        start = end + 1;
    }
    return parts;
}

[[nodiscard]] inline std::optional<std::size_t> element_index(std::string_view token) {
    constexpr std::string_view kXyzw = "xyzw";
    constexpr std::string_view kRgba = "rgba";
    if (token.size() == 1) {
        if (const std::size_t at = kXyzw.find(token.front()); at != std::string_view::npos) {
            return at;
        }
        if (const std::size_t at = kRgba.find(token.front()); at != std::string_view::npos) {
            return at;
        }
    }
    std::size_t index = 0;
    const auto [end, error] = std::from_chars(token.data(), token.data() + token.size(), index);
    if (error != std::errc{} || end != token.data() + token.size()) {
        return std::nullopt;
    }
    return index;
}

// The value a path's parts after the first two name inside a field's value.
[[nodiscard]] inline json::Value* inside(json::Value& value,
                                         std::span<const std::string_view> parts) {
    json::Value* at = &value;
    for (const std::string_view part : parts) {
        if (at->is_object()) {
            at = at->find(part);
        } else if (at->is_array()) {
            const auto index = element_index(part);
            if (!index || *index >= at->as_array().size()) {
                return nullptr;
            }
            at = &at->as_array()[*index];
        } else {
            return nullptr;
        }
        if (at == nullptr) {
            return nullptr;
        }
    }
    return at;
}

inline Result<json::Value> get_property(const world::World& world, entt::entity entity,
                                        std::string_view path) {
    std::vector<std::string_view> parts = split_path(path);
    const world::ComponentType* type = world.components().find(parts[0]);
    if (type == nullptr || !type->has(world, entity)) {
        return make_error(ErrorCode::NotFound,
                          "no component for property \"" + std::string(path) + "\"");
    }
    // A property may name its field by its old name.
    if (parts.size() > 1) {
        parts[1] = world::current_field_name(type->name(), parts[1]);
    }
    json::Value fields = type->get(world, entity);
    json::Value* value = inside(fields, std::span(parts).subspan(1));
    if (value == nullptr) {
        return make_error(ErrorCode::NotFound, "property \"" + std::string(path) + "\" not found");
    }
    return *value;
}

inline Result<void> set_property(world::World& world, entt::entity entity, std::string_view path,
                                 const json::Value& value) {
    std::vector<std::string_view> parts = split_path(path);
    const world::ComponentType* type = world.components().find(parts[0]);
    if (type == nullptr) {
        return make_error(ErrorCode::NotFound,
                          "no component for property \"" + std::string(path) + "\"");
    }
    std::string at;
    if (parts.size() == 1) {
        return type->assign(world, entity, value, at);
    }
    parts[1] = world::current_field_name(type->name(), parts[1]);
    json::Value fields = type->has(world, entity) ? type->get(world, entity) : type->defaults();
    json::Value* field = fields.find(parts[1]);
    if (field == nullptr) {
        return make_error(ErrorCode::NotFound, "property \"" + std::string(path) + "\" not found");
    }
    json::Value* target = inside(*field, std::span(parts).subspan(2));
    if (target == nullptr) {
        return make_error(ErrorCode::NotFound, "property \"" + std::string(path) + "\" not found");
    }
    *target = value;
    return type->assign(world, entity, json::Object{{std::string(parts[1]), *field}}, at);
}

} // namespace slash::net::detail
