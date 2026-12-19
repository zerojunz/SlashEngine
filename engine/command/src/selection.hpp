#pragma once

#include "slash/command/command.hpp"
#include "slash/core/json.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace slash::command::detail {

inline constexpr std::int64_t kDefaultQueryLimit = 100;

struct Condition {
    const world::ComponentType* type = nullptr;
    std::vector<std::string> segments;
    std::string op;
    json::Value value;
};

struct Selection {
    std::vector<const world::ComponentType*> with;
    std::vector<const world::ComponentType*> without;
    std::vector<Condition> conditions;
    std::vector<const world::ComponentType*> included;
    bool with_components = false;
    bool omit_defaults = false;
    std::size_t limit = kDefaultQueryLimit;
};

[[nodiscard]] json::Object selection_properties();

[[nodiscard]] std::optional<Reply> parse_selection(const world::ComponentRegistry& components,
                                                   const json::Value& params, Selection& out);

[[nodiscard]] bool selects(const world::World& world, entt::entity entity,
                           const Selection& selection);
[[nodiscard]] bool any_selected(const world::World& world, const Selection& selection);

[[nodiscard]] json::Value select(const world::World& world, const Selection& selection);

}
