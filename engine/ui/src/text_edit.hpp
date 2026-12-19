#pragma once

#include "slash/input/input.hpp"
#include "slash/text/text.hpp"
#include "slash/ui/ui.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::ui {

enum class SelectionMode : std::uint8_t { None, Shift, Pointer, Word, Line };
enum class EditAction : std::uint8_t { None, Typing, Backspace, Delete };

struct TextEditState {
    struct Selection {
        bool active = false;
        int origin_line = 0;
        int origin_column = 0;
        int origin_last_fit_x = 0;
        int word_begin_column = 0;
        int word_end_column = 0;
        friend bool operator==(const Selection&, const Selection&) = default;
    };
    struct Caret {
        Selection selection;
        int last_fit_x = 0;
        int line = 0;
        int column = 0;
        friend bool operator==(const Caret&, const Caret&) = default;
    };
    struct Operation {
        enum class Type : std::uint8_t { None, Insert, Remove };
        Type type = Type::None;
        int from_line = 0;
        int from_column = 0;
        int to_line = 0;
        int to_column = 0;
        std::u32string text;
        std::uint32_t prev_version = 0;
        std::uint32_t version = 0;
        bool chain_forward = false;
        bool chain_backward = false;
        Caret start_caret;
        Caret end_caret;
        friend bool operator==(const Operation&, const Operation&) = default;
    };

    std::vector<Operation> undo_stack;
    std::size_t undo_stack_max = 1024;
    Operation current_op;
    double idle_left = -1.0;
    int complex_operation_count = 0;
    int undo_stack_pos = -1;
    std::uint32_t version = 0;
    EditAction current_action = EditAction::None;
    bool pending_action_end = false;
    bool in_action = false;
    bool next_operation_is_complex = false;
    std::u32string cut_copy_line;
    std::u32string ime_text;
    int ime_selection_start = 0;
    int ime_selection_length = 0;
    double blink_timer = 0.0;
    double last_double_click = -1.0;
    double click_held = -1.0;
    Vec2 last_double_click_position;
    Vec2 mouse;
    Vec2 drag_accum;
    Vec2 drag_from;
    Caret caret;
    std::optional<Caret> drag_caret;
    SelectionMode selecting_mode = SelectionMode::None;
    text::Direction input_direction = text::Direction::Ltr;
    bool dragging_selection = false;
    bool overtype_mode = false;
    bool draw_caret = true;
    bool show_keyboard = false;
    bool touch_dragging_starting = false;
    bool touch_dragging_in_progress = false;
    bool selection_drag_attempt = false;
    bool drag_caret_force_displayed = false;
    bool known = false;
    std::string known_text;
    std::vector<std::string> deferred;

    friend bool operator==(const TextEditState&, const TextEditState&) = default;
};

struct SelectionRange {
    int from_line = 0;
    int from_column = 0;
    int to_line = 0;
    int to_column = 0;
};
[[nodiscard]] SelectionRange selection_range(const TextEditState::Caret& caret);

[[nodiscard]] const TextEditState* text_edit_state(const world::World& world, entt::entity entity);

[[nodiscard]] std::vector<std::u32string> split_lines(std::string_view text);
[[nodiscard]] std::string join_lines(const std::vector<std::u32string>& lines);

inline constexpr std::uint32_t kSearchMatchCase = 1U;
inline constexpr std::uint32_t kSearchWholeWords = 2U;
inline constexpr std::uint32_t kSearchBackwards = 4U;
[[nodiscard]] std::uint32_t search_flags(const std::vector<std::string>& names);
[[nodiscard]] int column_pos_of_word(std::u32string_view key, std::u32string_view search,
                                     std::uint32_t flags, int from_column);
[[nodiscard]] std::pair<int, int> search_lines(const std::vector<std::u32string>& lines,
                                               std::u32string_view key, std::uint32_t flags,
                                               int from_line, int from_column);

class EditArea {
public:
    EditArea(text::Fonts& fonts, const TextEditView& view, Vec2 size, const world::TextArea& edit,
             std::vector<std::u32string> lines);
    ~EditArea();
    EditArea(const EditArea&) = delete;
    EditArea& operator=(const EditArea&) = delete;
    EditArea(EditArea&&) noexcept;
    EditArea& operator=(EditArea&&) = delete;


    [[nodiscard]] int line_count() const { return static_cast<int>(lines_.size()); }
    [[nodiscard]] const std::u32string& line(int line) const;
    [[nodiscard]] int length(int line) const { return static_cast<int>(this->line(line).size()); }
    [[nodiscard]] const std::vector<std::u32string>& lines() const { return lines_; }
    std::pair<int, int> insert(int line, int column, std::u32string_view inserted);
    void set_lines(std::vector<std::u32string> lines);
    void mark_lines();
    [[nodiscard]] std::vector<int> moved_lines() const;
    void remove(int from_line, int from_column, int to_line, int to_column);
    [[nodiscard]] std::u32string get(int from_line, int from_column, int to_line,
                                     int to_column) const;
    void set_ime(int line, std::u32string shown);
    void set_ime_at(int line, int column, const std::u32string& composed);
    void clear_ime();
    [[nodiscard]] const std::u32string& shown(int line) const;
    [[nodiscard]] bool using_placeholder() const;


    [[nodiscard]] std::vector<int> word_breaks(int line) const;
    [[nodiscard]] int next_character(int line, int column) const;
    [[nodiscard]] int previous_character(int line, int column) const;
    [[nodiscard]] text::Direction dominant_direction(int line, int from, int to) const;


    [[nodiscard]] bool wrapping() const { return wrapping_; }
    [[nodiscard]] int wrap_count(int line) const;
    [[nodiscard]] int wrap_index_at_column(int line, int column) const;
    [[nodiscard]] const std::vector<std::pair<int, int>>& wrap_ranges(int line) const;
    [[nodiscard]] const text::ShapedLine& row(int line, int wrap_index) const;
    [[nodiscard]] int total_rows() const;


    [[nodiscard]] int line_height() const;
    [[nodiscard]] int visible_line_count() const;
    [[nodiscard]] int first_visible_line() const;
    [[nodiscard]] int first_visible_wrap() const { return first_visible_wrap_; }
    [[nodiscard]] double v_scroll() const { return v_.value; }
    [[nodiscard]] int h_scroll() const { return static_cast<int>(h_.value); }
    [[nodiscard]] bool v_scroll_visible() const { return v_.visible; }
    void set_v_scroll(double value);
    void set_h_scroll(double value);
    void refresh();
    [[nodiscard]] std::pair<int, int> next_visible_line_index_offset_from(int line_from,
                                                                          int wrap_index_from,
                                                                          int visible_amount) const;
    [[nodiscard]] double scroll_pos_for_line(int line, int wrap_index) const;
    [[nodiscard]] int visible_line_count_in_range(int from_line, int to_line) const;
    [[nodiscard]] int last_full_visible_line() const;
    [[nodiscard]] int last_full_visible_line_wrap_index() const;
    void set_line_as_first_visible(int line, int wrap_index);
    void set_line_as_last_visible(int line, int wrap_index);
    void adjust_viewport_to_caret(const TextEditState& state, bool maximize_selection = false);


    [[nodiscard]] int gutter_width(std::size_t gutter) const;
    [[nodiscard]] int gutters_room() const { return gutters_width_ + gutter_padding_; }
    [[nodiscard]] int text_start() const;
    [[nodiscard]] std::pair<int, int> gutter_at(Vec2 point) const;
    [[nodiscard]] int line_number_digits() const;


    [[nodiscard]] std::pair<int, int> line_column_at(Vec2 point, bool clamp_line, bool clamp_column,
                                                     bool mid_grapheme) const;
    [[nodiscard]] int column_x_offset(int line, int column, text::Direction input_direction) const;
    [[nodiscard]] int char_pos_for_line(int x, int line, int wrap_index, bool mid_grapheme) const;
    [[nodiscard]] const StyleBox& style() const;
    [[nodiscard]] Vec2 minimum_size() const;


    struct Draw {
        std::vector<Box> under;
        LabelText text;
        std::vector<Box> over;
    };
    struct Extras {
        const world::SyntaxColors* highlighter = nullptr;
        const world::CodeEditor* code = nullptr;
        bool hovered = false;
        bool shift = false;
    };
    void draw(const world::TextArea& edit, const TextEditState& state, bool focused,
              const Extras& extras, Draw& out, TextEditView& view) const;

    struct BarPlace {
        Vec2 position;
        Vec2 size;
        double max = 0.0;
        double page = 0.0;
        double value = 0.0;
        bool visible = false;
    };
    [[nodiscard]] BarPlace bar_place(bool vertical) const;

    [[nodiscard]] const std::string& error() const { return error_; }
    [[nodiscard]] Vec2 size() const { return size_; }
    [[nodiscard]] const TextEditView& view() const { return *view_; }

private:
    struct LineData;
    struct Bar {
        double value = 0.0;
        double max = 0.0;
        double page = 0.0;
        bool visible = false;
        void set_value(double to);
        void set_max(double to);
        void set_page(double to);
    };
    [[nodiscard]] const LineData& data(int line) const;
    [[nodiscard]] const LineData& placeholder_data() const;
    void shape(LineData& data, std::u32string_view source, bool placeholder) const;
    void invalidate(int line);
    void update_gutter_width();
    void draw_guidelines(const world::CodeEditor& code, const CodeEditView& look,
                         std::vector<Box>& out) const;
    struct GutterText {
        std::string utf8;
        text::TextLayout layout;
        Vec2 pen;
        Vec4 color;
    };
    [[nodiscard]] std::optional<GutterText> gutter_text(std::string utf8, Vec4 color) const;
    void draw_gutters(const world::TextArea& edit, const TextEditState& state, const Extras& extras,
                      int line, int ofs_y, int row_height, Draw& out,
                      std::vector<GutterText>& texts) const;
    void update_scrollbars();
    void scroll_moved();
    bool update_wrap_at_column();
    [[nodiscard]] int control_height() const;
    [[nodiscard]] double v_scroll_offset() const;
    [[nodiscard]] double visible_lines_offset() const;
    [[nodiscard]] int max_width() const;
    [[nodiscard]] int row_count(int line) const;
    [[nodiscard]] Vec2 v_scroll_min() const;
    [[nodiscard]] Vec2 h_scroll_min() const;

    text::Fonts* fonts_;
    const TextEditView* view_;
    Vec2 size_;
    bool editable_ = true;
    bool wrapping_ = false;
    text::Autowrap autowrap_ = text::Autowrap::WordSmart;
    text::Direction direction_ = text::Direction::Auto;
    std::string language_;
    std::u32string placeholder_;
    bool scroll_past_end_ = false;
    bool fit_content_height_ = false;
    bool fit_content_width_ = false;
    std::string font_;
    float font_height_ = 0.0F;
    float space_width_ = 0.0F;
    float m_width_ = 0.0F;
    float zero_width_ = 0.0F;
    int gutters_width_ = 0;
    int gutter_padding_ = 0;
    std::vector<int> origins_;
    int marked_ = 0;
    float wrap_at_ = 0.0F;
    std::vector<std::u32string> lines_;
    std::vector<std::u32string> ime_;
    mutable std::vector<std::unique_ptr<LineData>> data_;
    mutable std::unique_ptr<LineData> placeholder_data_;
    Bar v_;
    Bar h_;
    int first_visible_line_ = 0;
    int first_visible_wrap_ = 0;
    int first_visible_col_ = 0;
    Vec2 content_size_;
    mutable std::string error_;
};

[[nodiscard]] EditArea text_area_for(text::Fonts& fonts, const TextEditView& view, Vec2 size,
                                     const world::TextArea& edit, const TextEditState& state);
[[nodiscard]] const TextEditState& shown_state(const world::TextArea& edit,
                                               const TextEditState* state, const EditArea& area,
                                               TextEditState& fallback);


struct TextEditSignal {
    std::string kind;
    int from_line = 0;
    int to_line = 0;
    int line = 0;
    std::string gutter;
};

struct TextEditContext {
    world::World* world = nullptr;
    const input::Map* map = nullptr;
    double now = 0.0;
    bool focused = false;
    bool dragging = false;
    bool can_drop = false;
    std::vector<TextEditSignal>* signals = nullptr;
    world::CodeEditor* code = nullptr;
};


void sync_text_edit(const TextEditContext& context, world::TextArea& edit, TextEditState& state,
                    EditArea& area);
bool text_edit_input(const TextEditContext& context, world::TextArea& edit, TextEditState& state,
                     EditArea& area, const input::Event& event, Vec2 local, Vec2 relative);
void text_edit_scroll_to(const TextEditContext& context, world::TextArea& edit,
                         TextEditState& state, EditArea& area, bool vertical, double value);
bool text_edit_unhandled_key(const TextEditContext& context, world::TextArea& edit,
                             TextEditState& state, EditArea& area, const input::Event& event);
void text_edit_focus_enter(const world::TextArea& edit, TextEditState& state);
void text_edit_focus_exit(const TextEditContext& context, world::TextArea& edit,
                          TextEditState& state, EditArea* area);
void text_edit_ime_update(const TextEditContext& context, world::TextArea& edit,
                          TextEditState& state, EditArea& area, std::u32string text,
                          int selection_start, int selection_length);
void text_edit_click_held(const TextEditContext& context, world::TextArea& edit,
                          TextEditState& state, EditArea& area, Vec2 local);
bool text_edit_drop_text(const TextEditContext& context, world::TextArea& edit,
                         TextEditState& state, EditArea& area, Vec2 local, std::u32string_view text,
                         bool command);
void text_edit_drag_end(const TextEditContext& context, world::TextArea& edit, TextEditState& state,
                        EditArea& area, bool command);
bool text_edit_tick(const world::TextArea& edit, TextEditState& state, bool focused,
                    double tick_seconds, bool left_held);

}
