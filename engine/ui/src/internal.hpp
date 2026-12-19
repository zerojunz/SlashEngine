#pragma once

#include "slash/ui/accessibility.hpp"
#include "slash/ui/ui.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::ui {

[[nodiscard]] const std::map<std::string, ThemeItems, std::less<>>& own_defaults();
[[nodiscard]] const ThemeItems& optional_items(std::string_view type);

[[nodiscard]] std::string icon_path_error(const std::string& path);

[[nodiscard]] std::vector<std::string_view> control_classes(const world::World& world,
                                                            entt::entity entity);

[[nodiscard]] const world::Button* button_of(const world::World& world, entt::entity entity);
[[nodiscard]] world::Button* button_of(world::World& world, entt::entity entity);
[[nodiscard]] std::string_view button_type(const world::World& world, entt::entity entity);

[[nodiscard]] std::string_view mouse_filter_name(const world::World& world, entt::entity entity);
[[nodiscard]] std::string_view focus_mode_name(const world::World& world, entt::entity entity);

bool scroll_into_view(world::World& world, entt::entity control);
bool scroll_container_to(world::World& world, entt::entity container,
                         std::array<std::optional<double>, 2> to);

struct Range {
    double min = 0.0;
    double max = 100.0;
    double step = 1.0;
    double page = 0.0;
    double value = 0.0;
    bool rounded = false;
    bool allow_greater = false;
    bool allow_lesser = false;
};
[[nodiscard]] Range range_of(const world::Slider& slider);
[[nodiscard]] Range range_of(const world::ScrollBar& bar);
[[nodiscard]] double range_value(const Range& range, double value);
[[nodiscard]] double range_ratio(const Range& range);
[[nodiscard]] double range_from_ratio(const Range& range, double ratio);

struct BarLook {
    int highlight = 0;
    bool decrement_pressed = false;
    bool increment_pressed = false;
    bool dragging = false;
};
enum class Bar : std::uint8_t { Own, Horizontal, Vertical };
[[nodiscard]] BarLook bar_look(const world::World& world, entt::entity control, Bar bar);
[[nodiscard]] std::array<double, 2> wanted_scroll(const world::World& world,
                                                  entt::entity container);

struct PopupState {
    entt::entity owner = entt::null;
    int focused = -1;
    float scroll = 0.0F;
    int scroll_to = -1;
};
[[nodiscard]] std::vector<PopupState> popup_states(const world::World& world);

void install_gui(world::World& world);
[[nodiscard]] bool shows_focus(const world::World& world, entt::entity control);
[[nodiscard]] bool is_pressed(const world::World& world, entt::entity button);
[[nodiscard]] bool is_hovered(const world::World& world, entt::entity control);
void check_buttons(const world::World& world, std::vector<Problem>& problems);

}
