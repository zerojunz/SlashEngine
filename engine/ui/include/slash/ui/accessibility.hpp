#pragma once

#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::ui {

[[nodiscard]] bool accessibility_enabled(const world::World& world);

struct AccessElement {
    entt::entity entity = entt::null;
    bool menu = false;
    int item = -1;
    std::string role = "container";
    std::string name;
    std::string description;
    std::string value;
    std::string placeholder;
    std::string tooltip;
    std::string live = "off";
    std::string popup_type;
    std::optional<bool> checked;
    std::optional<std::array<double, 4>> range;
    std::optional<Vec4> color;
    std::optional<std::array<int, 2>> selection;
    Vec4 rect;
    bool selected = false;
    std::vector<std::string_view> flags;
    std::vector<std::string_view> actions;
    std::vector<std::size_t> children;
    std::vector<entt::entity> controls;
    std::vector<entt::entity> described_by;
    std::vector<entt::entity> labeled_by;
    std::vector<entt::entity> flow_to;
    std::vector<entt::entity> radio_group;
};

inline constexpr std::array<std::string_view, 5> kCommonActions{"focus", "blur", "show_tooltip",
                                                                "hide_tooltip", "scroll_into_view"};

struct AccessTree {
    std::vector<AccessElement> elements;
    std::vector<std::size_t> roots;
    std::optional<std::size_t> focus;
};

[[nodiscard]] AccessTree accessibility_tree(const world::World& world, const Layout& layout,
                                            bool hidden = false);

Result<void> accessibility_action(world::World& world, entt::entity entity, std::string_view action,
                                  const json::Value& data = {}, int item = -1);

[[nodiscard]] std::vector<Problem> accessibility_problems(const world::World& world,
                                                          const AccessTree& tree);

}
