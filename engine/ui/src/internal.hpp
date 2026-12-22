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

struct GuiLayoutKey {
    struct ButtonKey {
        bool hovering = false;
        bool press_attempt = false;
        bool pressing_inside = false;
        bool pressed_down_with_focus = false;
        bool disabled = false;
        int touch_index = -1;
        bool feedback = false;
        bool operator==(const ButtonKey&) const = default;
    };
    struct BarKey {
        int highlight = 0;
        bool decrement_pressed = false;
        bool increment_pressed = false;
        bool dragging = false;
        bool operator==(const BarKey&) const = default;
    };
    struct ScrollKey {
        BarKey h;
        BarKey v;
        std::array<double, 2> value{};
        bool operator==(const ScrollKey&) const = default;
    };
    struct EditKey {
        bool editing = false;
        int sel_begin = 0;
        int sel_end = 0;
        int sel_start = 0;
        bool sel_enabled = false;
        bool sel_creating = false;
        bool sel_double_click = false;
        float scroll_offset = 0.0F;
        std::u32string ime_text;
        int ime_selection_start = 0;
        int ime_selection_length = 0;
        bool show_keyboard = false;
        text::Direction input_direction = text::Direction::Ltr;
        bool draw_caret = true;
        bool clear_press_attempt = false;
        bool clear_pressing_inside = false;
        bool drag_caret_force_displayed = false;
        std::string known_text;
        bool known = false;
        bool operator==(const EditKey&) const = default;
    };
    struct CaretKey {
        bool sel_active = false;
        int sel_origin_line = 0;
        int sel_origin_column = 0;
        int sel_origin_last_fit_x = 0;
        int sel_word_begin = 0;
        int sel_word_end = 0;
        int last_fit_x = 0;
        int line = 0;
        int column = 0;
        bool operator==(const CaretKey&) const = default;
    };
    struct TextEditKey {
        CaretKey caret;
        std::optional<CaretKey> drag_caret;
        std::u32string ime_text;
        int ime_selection_start = 0;
        int ime_selection_length = 0;
        text::Direction input_direction = text::Direction::Ltr;
        Vec2 mouse;
        bool dragging_selection = false;
        bool overtype_mode = false;
        bool draw_caret = true;
        bool show_keyboard = false;
        bool drag_caret_force_displayed = false;
        bool known = false;
        std::string known_text;
        std::uint32_t version = 0;
        bool operator==(const TextEditKey&) const = default;
    };
    struct PopupKey {
        std::string owner;
        int focused = -1;
        double scroll = 0.0;
        int scroll_to = -1;
        bool closing = false;
        bool operator==(const PopupKey&) const = default;
    };
    struct TooltipKey {
        std::string control;
        std::string owner;
        std::string text;
        Vec2 pos;
        bool timing = false;
        bool popup = false;
        bool operator==(const TooltipKey&) const = default;
    };
    struct DragKey {
        std::string from;
        std::string preview;
        std::string preview_text;
        std::string over;
        Vec2 at;
        bool dragging = false;
        json::Value data;
        bool operator==(const DragKey&) const = default;
    };
    std::string key_focus;
    std::string mouse_over;
    std::vector<std::string> mouse_over_hierarchy;
    bool hide_focus = false;
    bool focus_by_arrow = false;
    std::map<std::string, ButtonKey, std::less<>> buttons;
    std::map<std::string, EditKey, std::less<>> edits;
    std::map<std::string, TextEditKey, std::less<>> text_edits;
    std::map<std::string, std::pair<bool, double>, std::less<>> sliders;
    std::map<std::string, BarKey, std::less<>> scroll_bars;
    std::map<std::string, ScrollKey, std::less<>> scrolls;
    std::map<std::string, std::pair<BarKey, BarKey>, std::less<>> text_edit_bars;
    std::vector<PopupKey> popups;
    TooltipKey tooltip;
    DragKey drag;

    bool operator==(const GuiLayoutKey&) const = default;
};

[[nodiscard]] GuiLayoutKey gui_layout_key(const world::World& world);
[[nodiscard]] bool gui_layout_matches(const world::World& world, const GuiLayoutKey& cached);
void invalidate_layout(const world::World& world);

}
