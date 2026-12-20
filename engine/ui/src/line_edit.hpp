#pragma once

#include "slash/text/text.hpp"
#include "slash/ui/ui.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace slash::ui {

inline constexpr float kClearIconSize = 16.0F;

struct EditState {
    struct Selection {
        int begin = 0;
        int end = 0;
        int start_column = 0;
        bool enabled = false;
        bool creating = false;
        bool double_click = false;
        friend bool operator==(const Selection&, const Selection&) = default;
    };
    struct Operation {
        std::string text;
        int caret_column = 0;
        float scroll_offset = 0.0F;
        friend bool operator==(const Operation&, const Operation&) = default;
    };

    bool editing = false;
    Selection selection;
    float scroll_offset = 0.0F;
    std::u32string ime_text;
    int ime_selection_start = 0;
    int ime_selection_length = 0;
    std::vector<Operation> undo;
    int undo_pos = -1;
    bool text_changed_dirty = false;
    bool pending_select_all = false;
    bool show_keyboard = false;
    text::Direction input_direction = text::Direction::Ltr;
    bool draw_caret = true;
    double blink_timer = 0.0;
    double last_double_click = -1.0;
    Vec2 last_double_click_position;
    bool clear_press_attempt = false;
    bool clear_pressing_inside = false;
    bool drag_attempt = false;
    bool drag_caret_force_displayed = false;
    std::string known_text;
    bool known = false;

    friend bool operator==(const EditState&, const EditState&) = default;
};

[[nodiscard]] const EditState* edit_state(const world::World& world, entt::entity entity);
[[nodiscard]] bool has_focus(const world::World& world, entt::entity entity);

class Field {
public:
    Field(text::Fonts& fonts, const LineEditView& view, Vec2 size);

    void shape(const world::TextField& edit, const EditState& state);

    [[nodiscard]] const text::ShapedLine& line() const { return line_; }
    [[nodiscard]] float text_height() const { return layout_.metrics.height(); }
    [[nodiscard]] float full_width() const { return line_.width(); }
    [[nodiscard]] const std::string& error() const { return error_; }
    void resize(Vec2 size) { size_ = size; }

    [[nodiscard]] bool clear_icon_shown(const world::TextField& edit) const;
    [[nodiscard]] bool icon_shown(const world::TextField& edit) const;
    [[nodiscard]] Vec2 icon_size(const world::TextField& edit, bool clear) const;
    [[nodiscard]] float x_ofs(const world::TextField& edit, const EditState& state,
                              bool draw = false) const;
    [[nodiscard]] float ofs_max(const world::TextField& edit) const;
    [[nodiscard]] Vec2 caret_pixel_pos(const world::TextField& edit, const EditState& state) const;
    void fit(const world::TextField& edit, EditState& state) const;
    [[nodiscard]] int column_at(const world::TextField& edit, const EditState& state,
                                float x) const;
    [[nodiscard]] bool over_clear_button(const world::TextField& edit, Vec2 point) const;
    [[nodiscard]] Vec2 minimum_size(const world::TextField& edit) const;

    void draw(const world::TextField& edit, const EditState& state, bool focused,
              std::vector<Box>& under, LabelText& text, std::vector<Box>& over,
              LineEditView& out) const;

private:
    text::Fonts* fonts_;
    const LineEditView* view_;
    Vec2 size_;
    std::string shown_;
    bool placeholder_ = true;
    text::TextLayout layout_;
    text::ShapedLine line_;
    float font_height_ = 0.0F;
    float em_ = 0.0F;
    std::string error_;
};

[[nodiscard]] std::u32string characters(const world::TextField& edit);
[[nodiscard]] bool clear_button_contains(Vec2 field_size, Vec2 icon, const StyleBox& style,
                                         bool rtl, Vec2 point);

}
