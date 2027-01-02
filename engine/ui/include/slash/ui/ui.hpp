#pragma once

#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/input/input.hpp"
#include "slash/render/device.hpp"
#include "slash/text/text.hpp"
#include "slash/ui/scaling.hpp"
#include "slash/world/canvas_layer.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace slash::ui {

inline constexpr std::string_view kThemeSuffix = ".theme.json";

struct Settings {
    Vec2 viewport{1280.0F, 720.0F};
    std::string theme;
    bool allow_system_fallback = true;
    double tooltip_delay_sec = 0.5;
    Vec2 tooltip_position_offset{10.0F, 10.0F};
    int drag_threshold = 10;
    double text_edit_idle_detect_sec = 3.0;
    int text_edit_undo_stack_max_size = 1024;
    int incremental_search_max_interval_msec = 2000;
    double button_shortcut_feedback_highlight_time = 0.2;
    std::string accessibility_support = "auto";
    bool screen_reader_active = false;
    CanvasScaling scaling{}; // NOLINT(readability-redundant-member-init)
    bool operator==(const Settings&) const = default;
};

void read_settings(const json::Value& gui, Settings& settings);

void add_asset_types(asset::Assets& assets);

void install(world::World& world, asset::Assets& assets, const Settings& settings = {});
void set_settings(world::World& world, const Settings& settings);
void set_viewport(world::World& world, Vec2 viewport);
[[nodiscard]] Settings settings(const world::World& world);
[[nodiscard]] text::Fonts* fonts(const world::World& world);

[[nodiscard]] bool is_control(const world::World& world, entt::entity entity);
[[nodiscard]] std::string_view control_class(const world::World& world, entt::entity entity);

struct StyleBox {
    enum class Type : std::uint8_t { Flat, Texture, Empty, Line };
    enum class Stretch : std::uint8_t { Stretch, Tile, TileFit };
    Type type = Type::Flat;
    std::array<float, 4> content_margin{-1.0F, -1.0F, -1.0F, -1.0F};
    std::array<float, 4> expand_margin{};
    bool draw_center = true;
    Vec4 bg_color{0.6F, 0.6F, 0.6F, 1.0F};
    Vec4 border_color{0.8F, 0.8F, 0.8F, 1.0F};
    Vec4 shadow_color{0.0F, 0.0F, 0.0F, 0.6F};
    std::array<int, 4> border_width{};
    std::array<int, 4> corner_radius{};
    Vec2 shadow_offset;
    Vec2 skew;
    int corner_detail = 8;
    int shadow_size = 0;
    float anti_aliasing_size = 1.0F;
    bool border_blend = false;
    bool anti_aliasing = true;
    std::string texture;
    Vec4 region_rect;
    std::array<float, 4> texture_margin{};
    Vec4 modulate_color{1.0F, 1.0F, 1.0F, 1.0F};
    Stretch axis_stretch_horizontal = Stretch::Stretch;
    Stretch axis_stretch_vertical = Stretch::Stretch;
    bool flip_h = false;
    bool flip_v = false;
    Vec4 color{0.0F, 0.0F, 0.0F, 1.0F};
    float grow_begin = 1.0F;
    float grow_end = 1.0F;
    int thickness = 1;
    bool vertical = false;

    [[nodiscard]] float margin(std::size_t side) const;
    [[nodiscard]] Vec2 minimum_size() const;
    bool operator==(const StyleBox&) const = default;
};

[[nodiscard]] json::Value style_box_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_style_box(const json::Value& given);
[[nodiscard]] Result<StyleBox> parse_style_box(const json::Value& given);

struct StyleBoxAlias {
    std::string_view old_name;
    std::string_view name;
};
[[nodiscard]] std::span<const StyleBoxAlias> style_box_aliases();
bool upgrade_style_box(json::Value& doc);
[[nodiscard]] const json::Value& current_style_box(const json::Value& doc, json::Value& copy);
[[nodiscard]] json::Value style_box_json(const StyleBox& style);

struct Transform {
    float a = 1.0F;
    float b = 0.0F;
    float c = 0.0F;
    float d = 1.0F;
    float tx = 0.0F;
    float ty = 0.0F;

    [[nodiscard]] Vec2 apply(Vec2 p) const {
        return {(a * p.x) + (c * p.y) + tx, (b * p.x) + (d * p.y) + ty};
    }
    [[nodiscard]] bool translation_only() const {
        return a == 1.0F && b == 0.0F && c == 0.0F && d == 1.0F;
    }
    [[nodiscard]] Transform operator*(const Transform& o) const;
};

struct LabelText {
    std::string source;
    text::TextLayout text;
    std::vector<std::size_t> trimmed;
    std::string ellipsis;
    std::size_t first = 0;
    std::size_t last = 0;
    std::size_t gutters_from = static_cast<std::size_t>(-1);
    std::vector<Vec2> pens;
    std::vector<float> stretch;
    std::size_t visible_bytes = static_cast<std::size_t>(-1);
    std::size_t selected_start = 0;
    std::size_t selected_end = 0;
    Vec4 selected_color;
    std::vector<std::pair<std::size_t, Vec4>> colors;
    bool overflow = false;
    bool clip = false;
    std::string error;
    std::string font;
    int font_size = text::kDefaultFontSize;
    Vec4 font_color;
    Vec4 outline_color;
    Vec4 shadow_color;
    int outline_size = 0;
    int shadow_outline_size = 0;
    Vec2 shadow_offset;
};

struct Placed {
    entt::entity entity = entt::null;
    entt::entity parent = entt::null;
    std::size_t canvas = 0;
    Vec2 position;
    Vec2 size;
    Vec2 minimum_size;
    Transform transform;
    bool visible = true;
    Vec4 modulate{1.0F, 1.0F, 1.0F, 1.0F};
    int z = 0;
    std::string texture_filter = "inherit";
    std::optional<Vec4> clip;
    bool clips = false;
    bool translate = true;
};

struct Box {
    StyleBox style;
    Vec2 position;
    Vec2 size;
    Vec2 texture_size;
};

enum class DrawMode : std::uint8_t { Normal, Pressed, Hover, Disabled, HoverPressed };
[[nodiscard]] std::string_view draw_mode_name(DrawMode mode);

struct ButtonState {
    DrawMode mode = DrawMode::Normal;
    float click_margin = 0.0F;
};

struct SliderState {
    double value = 0.0;
    double ratio = 0.0;
    Vec2 grabber;
    bool center_grabber = false;
    bool highlighted = false;
    bool rtl = false;
};

struct ScrollBarView {
    Vec2 position;
    Vec2 size;
    bool vertical = false;
    bool visible = false;
    double min_value = 0.0;
    double max_value = 0.0;
    double page = 0.0;
    double step = 0.0;
    double value = 0.0;
    double ratio = 0.0;
    double custom_step = -1.0;
    float decrement = 0.0F;
    float increment = 0.0F;
    float begin = 0.0F;
    double area = 0.0;
    double grabber_offset = 0.0;
    double grabber_size = 0.0;
};

struct ScrollView {
    ScrollBarView h;
    ScrollBarView v;
    Vec2 scroll;
    Vec2 scroll_max;
    Vec2 visible_position;
    Vec2 visible_size;
};

struct LineEditView {
    StyleBox normal;
    StyleBox read_only;
    StyleBox focus;
    std::string font;
    int font_size = text::kDefaultFontSize;
    Vec4 font_color;
    Vec4 font_selected_color;
    Vec4 font_uneditable_color;
    Vec4 font_placeholder_color;
    Vec4 font_outline_color;
    Vec4 caret_color;
    Vec4 selection_color;
    Vec4 clear_button_color;
    Vec4 clear_button_color_pressed;
    int minimum_character_width = 0;
    int outline_size = 0;
    int caret_width = 1;
    std::optional<Vec2> right_icon;
    bool rtl = false;
    std::string error;
    std::string language;
    float scroll_offset = 0.0F;
    std::uint32_t visible_start = 0;
    std::uint32_t visible_end = 0;
    float caret_x = 0.0F;
};

struct TextEditGutterView {
    enum class Kind : std::uint8_t { Main, LineNumbers, String, Icon };
    std::string name;
    Kind kind = Kind::String;
    bool draw = true;
    int width = 0;
    float x = 0.0F;
};

struct CodeEditView {
    std::string breakpoint_icon;
    std::string bookmark_icon;
    std::string executing_line_icon;
    Vec4 breakpoint_color;
    Vec4 bookmark_color;
    Vec4 executing_line_color;
    Vec4 line_number_color;
    Vec4 line_length_guideline_color;
    bool draw_breakpoints = false;
    bool draw_bookmarks = false;
    bool draw_executing_lines = false;
    bool zero_pad_line_numbers = false;
    int line_numbers_min_digits = 3;
};

struct TextEditView {
    std::optional<std::string> placeholder_text;
    std::optional<std::string> language;
    StyleBox normal;
    StyleBox read_only;
    StyleBox focus;
    std::string font;
    int font_size = text::kDefaultFontSize;
    Vec4 font_color;
    Vec4 font_selected_color;
    Vec4 font_readonly_color;
    Vec4 font_placeholder_color;
    Vec4 font_outline_color;
    Vec4 caret_color;
    Vec4 caret_background_color;
    Vec4 selection_color;
    Vec4 current_line_color;
    Vec4 background_color;
    Vec4 word_highlighted_color;
    Vec4 search_result_color;
    Vec4 search_result_border_color;
    int line_spacing = 4;
    int outline_size = 0;
    int caret_width = 1;
    int wrap_offset = 10;
    Vec2 v_bar_minimum;
    Vec2 h_bar_minimum;
    std::vector<TextEditGutterView> gutters;
    std::optional<CodeEditView> code;
    std::map<std::string, Vec2, std::less<>> icon_sizes;
    bool rtl = false;
    std::string error;
    int first_visible_line = 0;
    int last_visible_line = 0;
    int total_rows = 1;
    double scroll_vertical = 0.0;
    int scroll_horizontal = 0;
    ScrollBarView v_bar;
    ScrollBarView h_bar;
    std::vector<std::array<int, 2>> search_results;
    int line_height = 0;
    float rows_top = 0.0F;
    float rows_height = 0.0F;
    Vec2 caret_position;
    bool caret_visible = false;
    float font_height = 0.0F;
    int caret_line = 0;
    int caret_column = 0;
    std::optional<std::array<int, 4>> selection;
    std::string ime;
    bool placeholder = false;
};

struct PopupItemView {
    float y = 0.0F;
    float height = 0.0F;
    std::string text;
    bool selectable = false;
};

struct PopupView {
    entt::entity owner = entt::null;
    Vec2 position;
    Vec2 size;
    std::array<float, 4> margins{};
    float bar_width = 0.0F;
    Vec2 list_position;
    Vec2 list_size;
    float scroll = 0.0F;
    float scroll_max = 0.0F;
    int focused = -1;
    int v_separation = 0;
    bool rtl = false;
    std::vector<PopupItemView> items;
    std::vector<Box> panel;
    std::vector<Box> boxes;
    std::vector<LabelText> labels;
    std::vector<Box> bar;
};

struct TooltipView {
    entt::entity owner = entt::null;
    std::string text;
    Vec2 position;
    Vec2 size;
    std::vector<Box> panel;
    LabelText label;
};

struct DragView {
    entt::entity from = entt::null;
    json::Value data;
    entt::entity over = entt::null;
    Vec2 position;
    entt::entity preview = entt::null;
    std::optional<LabelText> text;
};

struct Problem {
    std::string id;
    std::string path;
    std::string message;
};

struct Layout {
    Vec2 viewport;
    ScaledViewport scaled_viewport;
    std::vector<world::Canvas> canvases;
    std::vector<Placed> controls;
    std::unordered_map<entt::entity, std::size_t> index;
    std::vector<entt::entity> tree;
    std::vector<Problem> problems;
    std::map<entt::entity, LabelText> labels;
    std::map<entt::entity, std::vector<Box>> boxes;
    std::map<entt::entity, LabelText> percentages;
    std::map<entt::entity, ButtonState> buttons;
    std::map<entt::entity, SliderState> sliders;
    std::map<entt::entity, ScrollBarView> scroll_bars;
    std::map<entt::entity, ScrollView> scrolls;
    std::map<entt::entity, LineEditView> line_edits;
    std::map<entt::entity, TextEditView> text_edits;
    std::map<entt::entity, std::vector<Box>> overlays;
    std::map<entt::entity, std::vector<Box>> over_children;
    std::vector<PopupView> popups;
    std::optional<TooltipView> tooltip;
    std::optional<DragView> drag;

    [[nodiscard]] const Placed* find(entt::entity entity) const;
    [[nodiscard]] const LabelText* label(entt::entity entity) const;
};

[[nodiscard]] Layout layout(const world::World& world, text::Fonts& fonts, Vec2 viewport);
[[nodiscard]] std::shared_ptr<const Layout> cached_layout(const world::World& world,
                                                          text::Fonts& fonts, Vec2 viewport);
[[nodiscard]] std::uint64_t layout_rebuilds(const world::World& world);

struct ThemeItems {
    std::map<std::string, Vec4, std::less<>> colors;
    std::map<std::string, int, std::less<>> constants;
    std::map<std::string, std::string, std::less<>> fonts;
    std::map<std::string, int, std::less<>> font_sizes;
    std::map<std::string, std::string, std::less<>> icons;
    std::map<std::string, StyleBox, std::less<>> styles;
};
[[nodiscard]] const ThemeItems& default_theme(std::string_view type);
[[nodiscard]] std::vector<std::string_view> base_types(std::string_view type);
[[nodiscard]] const std::vector<std::string_view>& control_types();

struct Theme {
    struct Type {
        std::string base_type;
        ThemeItems items;
    };
    std::optional<std::string> default_font;
    int default_font_size = 0;
    std::map<std::string, Type, std::less<>> types;
};

[[nodiscard]] json::Value theme_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_theme(const json::Value& given);
[[nodiscard]] Result<Theme> parse_theme(const json::Value& given);

struct ThemeItem {
    std::string kind;
    std::string name;
    json::Value value;
    std::string from;
};
[[nodiscard]] std::vector<ThemeItem> theme_items(const world::World& world, text::Fonts& fonts,
                                                 entt::entity entity);

inline constexpr std::string_view kBuiltinPrefix = "builtin:";
inline constexpr std::string_view kTargetPrefix = "target:";
void set_target_size(world::World& world, std::string_view name, Vec2 size);
[[nodiscard]] std::optional<Vec2> target_size(const world::World& world, std::string_view name);
[[nodiscard]] const render::Image* builtin_icon(std::string_view path);
[[nodiscard]] const std::vector<std::string_view>& builtin_icon_names();

[[nodiscard]] std::vector<Problem> check(const world::World& world, text::Fonts& fonts);

[[nodiscard]] std::vector<json::ValidationError>
check_scene(const world::ComponentRegistry& components, const json::Value& scene,
            const world::FileReader& reader);

struct DrawCall {
    enum class Source : std::uint8_t { None, Texture, Atlas };
    Source source = Source::None;
    std::string texture;
    std::string filter = "inherit";
    std::uint32_t page = 0;
    std::uint64_t incarnation = 0;
    render::DistanceField field;
    std::vector<render::Vertex2D> vertices;
    std::size_t canvas = 0;
    int z_index = 0;
    std::optional<Vec4> clip;
};

struct DrawSpan {
    entt::entity entity = entt::null;
    std::size_t call = 0;
    std::size_t first = 0;
    std::size_t count = 0;
    bool popup = false;
    bool tooltip = false;
};

struct UncutDraw {
    entt::entity entity = entt::null;
    DrawCall call;
    bool popup = false;
};

struct DrawList {
    std::vector<DrawCall> calls;
    std::vector<DrawSpan> spans;
    std::vector<UncutDraw> uncut;
    std::size_t controls = 0;
    std::size_t glyphs = 0;
    std::size_t boxes = 0;
};
[[nodiscard]] DrawList draw_calls(const Layout& layout, const world::World& world,
                                  text::Fonts& fonts, bool cpu_clip = true,
                                  Vec2 overlap_pad = {0.0, 0.0});

struct UiEvent {
    std::string kind;
    std::string id;
    bool toggled_on = false;
    std::string text;
    int from_line = 0;
    int to_line = 0;
    int line = 0;
    std::string gutter;
    double value = 0.0;
    bool value_changed = false;
    int index = -1;
    int item_id = -1;
    json::Value data;
    std::string from;
    Vec2 position;
    bool successful = false;
};

[[nodiscard]] std::span<const UiEvent> events(const world::World& world);
[[nodiscard]] bool was_pressed(const world::World& world, entt::entity button);
void press(world::World& world, entt::entity button);
[[nodiscard]] DrawMode draw_mode(const world::World& world, entt::entity button);

[[nodiscard]] entt::entity focus_owner(const world::World& world);
bool grab_focus(world::World& world, entt::entity control);
void release_focus(world::World& world);
[[nodiscard]] entt::entity hovered(const world::World& world);

[[nodiscard]] std::vector<world::PopupMenuItem> popup_items(const world::World& world,
                                                            entt::entity owner);
[[nodiscard]] int item_id(const world::PopupMenuItem& item, std::size_t index);
bool open_popup(world::World& world, entt::entity owner);
bool close_popup(world::World& world, entt::entity owner);
[[nodiscard]] std::vector<entt::entity> open_popups(const world::World& world);
bool select_item(world::World& world, entt::entity owner, int index);

void show_tooltip(world::World& world, entt::entity control);
void cancel_tooltip(world::World& world);
struct Tooltip {
    entt::entity owner = entt::null;
    std::string text;
    Vec2 position;
};
[[nodiscard]] Tooltip tooltip(const world::World& world);

struct DragForwarding {
    std::function<json::Value(Vec2 at)> get_drag_data;
    std::function<bool(Vec2 at, const json::Value& data)> can_drop_data;
    std::function<void(Vec2 at, const json::Value& data)> drop_data;
};
void set_drag_forwarding(world::World& world, entt::entity control, DragForwarding forwarding);
void set_drag_preview(world::World& world, entt::entity preview);
void force_drag(world::World& world, entt::entity from, json::Value data,
                entt::entity preview = entt::null);
bool drag_and_drop(world::World& world, entt::entity from, entt::entity to);
[[nodiscard]] bool is_dragging(const world::World& world);
[[nodiscard]] json::Value drag_data(const world::World& world);
[[nodiscard]] bool is_drag_successful(const world::World& world);
struct Drag {
    entt::entity from = entt::null;
    json::Value data;
    entt::entity over = entt::null;
    Vec2 position;
    entt::entity preview = entt::null;
    std::string preview_text;
};
[[nodiscard]] std::optional<Drag> drag(const world::World& world);

[[nodiscard]] bool is_editing(const world::World& world, entt::entity line_edit);
[[nodiscard]] std::optional<std::pair<int, int>> selection(const world::World& world,
                                                           entt::entity line_edit);
[[nodiscard]] std::string ime_text(const world::World& world, entt::entity line_edit);

struct SearchOptions {
    bool match_case = false;
    bool whole_words = false;
    bool backwards = false;
};
[[nodiscard]] std::optional<std::array<int, 2>> text_edit_search(std::string_view text,
                                                                 std::string_view key,
                                                                 const SearchOptions& options,
                                                                 int from_line, int from_column);
[[nodiscard]] std::vector<std::array<int, 2>>
text_edit_search_all(std::string_view text, std::string_view key, const SearchOptions& options);

[[nodiscard]] input::TextInput text_input(const world::World& world);

struct ClipboardBackend {
    std::function<std::string()> get;
    std::function<void(const std::string&)> set;
};
void set_clipboard_backend(world::World& world, ClipboardBackend backend);
[[nodiscard]] std::string clipboard(const world::World& world);
void set_clipboard(world::World& world, const std::string& text);

struct Snapshot {
    std::shared_ptr<const void> data;
};
[[nodiscard]] Snapshot save(const world::World& world);
void restore(world::World& world, const Snapshot& snapshot);

}
