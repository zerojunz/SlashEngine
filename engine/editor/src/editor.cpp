#include "slash/editor/editor.hpp"

#include "colors.hpp"
#include "prompting.hpp"

#include "slash/core/assert.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/components.hpp"
#include "slash/world/scene.hpp"

#include <algorithm>
#include <array>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace slash::editor {
namespace {

// The panels: a toolbar along the top, the scene's entities on the left, the inspector on the
// right, the console and command bar along the bottom, and the viewport the game shows in
// between: 40 pixels, 240, 360 and 180 across, as kLayout places them.
constexpr float kFieldLabelWidth = 130.0F;
// While playing, the inspector shows the world as it runs this often, in ticks.
constexpr std::uint64_t kPlayRefreshTicks = 15;
// Console lines longer than this are cut, with an ellipsis.
constexpr std::size_t kConsoleLineLength = 240;

constexpr std::string_view kLayout =
    R"json({
  "format": 1,
  "entities": {
    "editor": {"components": {
      "Widget": {"children": ["toolbar", "scene_panel", "viewport", "code_panel",
                               "inspector_panel", "console_panel", "prompt_panel",
                               "palette_panel"],
                  "anchor_right": 1, "anchor_bottom": 1, "pointer_mode": "pass"},
      "ColorFill": {"color": [0.09, 0.1, 0.12, 1]}}},

    "toolbar": {"components": {
      "Widget": {"children": ["toolbar_row"], "anchor_right": 1, "offset_bottom": 40,
                  "theme_styles": {"panel": {"background_color": [0.13, 0.14, 0.17, 1],
                                             "content_margin": 6}}},
      "PanelBox": {}}},
    "toolbar_row": {"components": {
      "StackBox": {},
      "Widget": {"children": ["play", "pause", "step", "undo", "redo", "save", "tools_gap",
                               "tool_select", "tool_move", "tool_rotate", "tool_scale",
                               "view_reset", "code_toggle", "palette_toggle", "status"],
                  "theme_constants": {"separation": 6}}}},
    "play": {"components": {"Button": {"text": "Play"},
                             "Widget": {"focus_mode": "none",
                                         "tooltip_text": "Play from here (F5); Stop goes back"}}},
    "pause": {"components": {"Button": {"text": "Pause", "disabled": true},
                              "Widget": {"focus_mode": "none"}}},
    "step": {"components": {"Button": {"text": "Step"},
                             "Widget": {"focus_mode": "none",
                                         "tooltip_text": "Run one tick"}}},
    "undo": {"components": {"Button": {"text": "Undo"},
                             "Widget": {"focus_mode": "none", "tooltip_text": "Ctrl+Z"}}},
    "redo": {"components": {"Button": {"text": "Redo"},
                             "Widget": {"focus_mode": "none", "tooltip_text": "Ctrl+Shift+Z"}}},
    "save": {"components": {"Button": {"text": "Save"},
                             "Widget": {"focus_mode": "none",
                                         "tooltip_text": "Save the scene (Ctrl+S)"}}},
    "tools_gap": {"components": {"Widget": {"min_size": [12, 0]}}},
    "tool_select": {"components": {"Button": {"text": "Select"},
                                    "Widget": {"focus_mode": "none", "tooltip_text":
                                                "Select what you click (Q)"}}},
    "tool_move": {"components": {"Button": {"text": "Move"},
                                  "Widget": {"focus_mode": "none", "tooltip_text":
                                              "Drag the selection or its axes (W); Ctrl snaps"}}},
    "tool_rotate": {"components": {"Button": {"text": "Rotate"},
                                    "Widget": {"focus_mode": "none", "tooltip_text":
                                                "Turn the selection by its ring or axes (E)"}}},
    "tool_scale": {"components": {"Button": {"text": "Scale"},
                                   "Widget": {"focus_mode": "none", "tooltip_text":
                                               "Scale the selection by its axes or middle (R)"}}},
    "view_reset": {"components": {"Button": {"text": "Game view", "disabled": true},
                                   "Widget": {"focus_mode": "none", "tooltip_text":
                                               "See through the game's cameras again"}}},
    "code_toggle": {"components": {"Button": {"text": "Code", "toggles": true},
                                    "Widget": {"focus_mode": "none", "tooltip_text":
                                                "The game's C++ in the viewport's place"}}},
    "palette_toggle": {"components": {"Button": {"text": "Commands", "toggles": true},
                                       "Widget": {"focus_mode": "none", "tooltip_text":
                                                   "Run any command from a form (Ctrl+Shift+P)"}}},
    "status": {"components": {"Label": {"vertical_alignment": "center"},
                               "Widget": {"sizing_horizontal": "expand_fill"}}},

    "scene_panel": {"components": {
      "Widget": {"children": ["scene_column"], "anchor_bottom": 1, "offset_top": 40,
                  "offset_right": 240, "offset_bottom": -180,
                  "theme_styles": {"panel": {"background_color": [0.12, 0.13, 0.16, 1],
                                             "content_margin": 6}}},
      "PanelBox": {}}},
    "scene_column": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"children": ["scene_tabs", "scene_add", "scene_scroll", "asset_query",
                               "assets_scroll", "asset_bar", "scenes_scroll", "scenes_note", "history_bar",
                               "history_snapshot_row", "history_scroll", "history_more_row",
                               "history_note"],
                  "theme_constants": {"separation": 4}}}},
    "scene_tabs": {"components": {
      "StackBox": {},
      "Widget": {"children": ["scene_tab", "assets_tab", "scenes_tab", "history_tab"],
                  "theme_constants": {"separation": 2}}}},
    "scene_tab": {"components": {"Button": {"text": "Entities", "pressed": true},
                                  "Widget": {"focus_mode": "none",
                                              "sizing_horizontal": "expand_fill",
                                              "theme_font_sizes": {"font_size": 14},
                                              "tooltip_text": "The open scene's entities"}}},
    "assets_tab": {"components": {"Button": {"text": "Assets", "flat": true},
                                   "Widget": {"focus_mode": "none",
                                               "sizing_horizontal": "expand_fill",
                                               "theme_font_sizes": {"font_size": 14},
                                               "tooltip_text": "The asset library"}}},
    "scenes_tab": {"components": {"Button": {"text": "Scenes", "flat": true},
                                   "Widget": {"focus_mode": "none",
                                               "sizing_horizontal": "expand_fill",
                                               "theme_font_sizes": {"font_size": 14},
                                               "tooltip_text": "The project's scenes"}}},
    "scene_add": {"components": {"Button": {"text": "Add entity"},
                                  "Widget": {"focus_mode": "none"}}},
    "scene_scroll": {"components": {
      "ScrollBox": {"horizontal_scroll_mode": "disabled"},
      "Widget": {"children": ["scene_list"], "sizing_vertical": "expand_fill"}}},
    "scene_list": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"sizing_horizontal": "expand_fill", "theme_constants": {"separation": 1}}}},
    "asset_query": {"components": {
      "TextField": {"placeholder_text": "Find assets, such as red heart"},
      "Widget": {"visible": false}}},
    "assets_scroll": {"components": {
      "ScrollBox": {"horizontal_scroll_mode": "disabled"},
      "Widget": {"children": ["asset_list"], "sizing_vertical": "expand_fill",
                  "visible": false}}},
    "asset_list": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"sizing_horizontal": "expand_fill", "theme_constants": {"separation": 1}}}},
    "asset_bar": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"children": ["assets_note", "asset_place"], "visible": false,
                  "theme_constants": {"separation": 4}}}},
    "assets_note": {"components": {"Label": {"wrap": "word_smart"}}},
    "scenes_scroll": {"components": {
      "ScrollBox": {"horizontal_scroll_mode": "disabled"},
      "Widget": {"children": ["scenes_list"], "sizing_vertical": "expand_fill",
                  "visible": false}}},
    "scenes_list": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"sizing_horizontal": "expand_fill", "theme_constants": {"separation": 1}}}},
    "scenes_note": {"components": {"Label": {"wrap": "word_smart"}, "Widget": {"visible": false}}},
    "asset_place": {"components": {"Button": {"text": "Place in the middle", "disabled": true},
                                    "Widget": {"focus_mode": "none", "tooltip_text":
                                                "Or click in the viewport where it goes"}}},

    "viewport": {"components": {
      "Widget": {"children": ["viewport_picture"], "anchor_right": 1, "anchor_bottom": 1,
                  "offset_left": 240, "offset_top": 40, "offset_right": -360,
                  "offset_bottom": -180, "pointer_mode": "ignore"},
      "ColorFill": {"color": [0, 0, 0, 1]}}},
    "viewport_picture": {"components": {
      "Picture": {"texture": "target:viewport", "expand_mode": "ignore_size",
                  "stretch_mode": "scale"},
      "Widget": {"anchor_right": 1, "anchor_bottom": 1, "pointer_mode": "ignore"}}},

    "code_panel": {"components": {
      "Widget": {"children": ["code_row"], "anchor_right": 1, "anchor_bottom": 1,
                  "offset_left": 240, "offset_top": 40, "offset_right": -360,
                  "offset_bottom": -180, "visible": false,
                  "theme_styles": {"panel": {"background_color": [0.1, 0.11, 0.13, 1],
                                             "content_margin": 4}}},
      "PanelBox": {}}},
    "code_row": {"components": {
      "StackBox": {},
      "Widget": {"children": ["code_files_scroll", "code_column"],
                  "theme_constants": {"separation": 4}}}},
    "code_files_scroll": {"components": {
      "ScrollBox": {"horizontal_scroll_mode": "disabled"},
      "Widget": {"children": ["code_files"], "min_size": [150, 0]}}},
    "code_files": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"sizing_horizontal": "expand_fill", "theme_constants": {"separation": 1}}}},
    "code_column": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"children": ["code_bar", "code_text", "code_problems"],
                  "sizing_horizontal": "expand_fill", "theme_constants": {"separation": 4}}}},
    "code_bar": {"components": {
      "StackBox": {},
      "Widget": {"children": ["code_title", "code_save", "code_check"],
                  "theme_constants": {"separation": 4}}}},
    "code_title": {"components": {
      "Label": {"text": "No file open", "vertical_alignment": "center", "clip_text": true},
      "Widget": {"sizing_horizontal": "expand_fill"}}},
    "code_save": {"components": {"Button": {"text": "Save"},
                                  "Widget": {"focus_mode": "none", "tooltip_text":
                                              "Save, check and swap the code in (Ctrl+S)"}}},
    "code_check": {"components": {"Button": {"text": "Check"},
                                   "Widget": {"focus_mode": "none", "tooltip_text":
                                               "Compile what changed and list its errors"}}},
    "code_text": {"components": {
      "TextArea": {"placeholder_text": "Pick a file on the left", "highlight_current_line": true,
                    "wrap_mode": "none", "language": "cpp",
                    "gutters": [{"name": "problems", "width": 16}]},
      "CodeEditor": {"gutters_draw_line_numbers": true, "line_length_guidelines": [100]},
      "SyntaxColors": {
        "number_color": [0.7, 0.85, 0.6, 1], "symbol_color": [0.8, 0.82, 0.88, 1],
        "function_color": [0.55, 0.75, 1, 1], "member_variable_color": [0.85, 0.85, 0.9, 1],
        "keyword_colors": {
          "auto": [1, 0.45, 0.6, 1], "bool": [1, 0.45, 0.6, 1], "break": [1, 0.45, 0.6, 1],
          "case": [1, 0.45, 0.6, 1], "class": [1, 0.45, 0.6, 1], "const": [1, 0.45, 0.6, 1],
          "constexpr": [1, 0.45, 0.6, 1], "continue": [1, 0.45, 0.6, 1],
          "double": [1, 0.45, 0.6, 1], "else": [1, 0.45, 0.6, 1], "enum": [1, 0.45, 0.6, 1],
          "false": [1, 0.45, 0.6, 1], "float": [1, 0.45, 0.6, 1], "for": [1, 0.45, 0.6, 1],
          "if": [1, 0.45, 0.6, 1], "int": [1, 0.45, 0.6, 1], "namespace": [1, 0.45, 0.6, 1],
          "nullptr": [1, 0.45, 0.6, 1], "return": [1, 0.45, 0.6, 1],
          "static": [1, 0.45, 0.6, 1], "struct": [1, 0.45, 0.6, 1], "switch": [1, 0.45, 0.6, 1],
          "true": [1, 0.45, 0.6, 1], "using": [1, 0.45, 0.6, 1], "void": [1, 0.45, 0.6, 1],
          "while": [1, 0.45, 0.6, 1]},
        "color_regions": {"//": [0.5, 0.55, 0.6, 1], "/* */": [0.5, 0.55, 0.6, 1],
                          "\" \"": [1, 0.85, 0.5, 1], "#": [0.75, 0.6, 1, 1]}},
      "Widget": {"sizing_vertical": "expand_fill"}}},
    "code_problems": {"components": {
      "Label": {"wrap": "word_smart"},
      "Widget": {"theme_colors": {"font_color": [1, 0.45, 0.4, 1]}}}},

    "inspector_panel": {"components": {
      "Widget": {"children": ["inspector_column"], "anchor_left": 1, "anchor_right": 1,
                  "anchor_bottom": 1, "offset_left": -360, "offset_top": 40,
                  "offset_bottom": -180,
                  "theme_styles": {"panel": {"background_color": [0.12, 0.13, 0.16, 1],
                                             "content_margin": 6}}},
      "PanelBox": {}}},
    "inspector_column": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"children": ["inspector_title", "inspector_actions", "inspector_scroll",
                               "add_component", "history_details_scroll"],
                  "theme_constants": {"separation": 4}}}},
    "inspector_title": {"components": {"Label": {"text": "Nothing selected"}, "Widget": {}}},
    "inspector_actions": {"components": {
      "StackBox": {},
      "Widget": {"children": ["delete_entity"], "visible": false}}},
    "delete_entity": {"components": {"Button": {"text": "Delete"},
                                      "Widget": {"focus_mode": "none"}}},
    "inspector_scroll": {"components": {
      "ScrollBox": {"horizontal_scroll_mode": "disabled"},
      "Widget": {"children": ["inspector_list"], "sizing_vertical": "expand_fill"}}},
    "inspector_list": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"sizing_horizontal": "expand_fill", "theme_constants": {"separation": 2}}}},
    "add_component": {"components": {
      "TextField": {"placeholder_text": "Add a component, such as Sprite2D"},
      "Widget": {"visible": false}}},

    "console_panel": {"components": {
      "Widget": {"children": ["console_column"], "anchor_top": 1, "anchor_right": 1,
                  "anchor_bottom": 1, "offset_top": -180, "offset_right": -560,
                  "theme_styles": {"panel": {"background_color": [0.1, 0.11, 0.13, 1],
                                             "content_margin": 6}}},
      "PanelBox": {}}},
    "console_column": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"children": ["console_scroll", "command_bar"],
                  "theme_constants": {"separation": 4}}}},
    "console_scroll": {"components": {
      "ScrollBox": {"horizontal_scroll_mode": "disabled", "follow_focus": false},
      "Widget": {"children": ["console_list"], "sizing_vertical": "expand_fill"}}},
    "console_list": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"sizing_horizontal": "expand_fill", "theme_constants": {"separation": 0}}}},
    )json"
    // MSVC takes string literals of at most 16 KiB (C2026), so the layout is two of them.
    R"json(
    "prompt_panel": {"components": {
      "Widget": {"children": ["prompt_column"], "anchor_left": 1, "anchor_top": 1,
                  "anchor_right": 1, "anchor_bottom": 1, "offset_left": -560,
                  "offset_top": -180,
                  "theme_styles": {"panel": {"background_color": [0.11, 0.12, 0.15, 1],
                                             "content_margin": 6}}},
      "PanelBox": {}}},
    "prompt_column": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"children": ["prompt_scroll", "prompt_row"],
                  "theme_constants": {"separation": 4}}}},
    "prompt_scroll": {"components": {
      "ScrollBox": {"horizontal_scroll_mode": "disabled", "follow_focus": false},
      "Widget": {"children": ["prompt_list"], "sizing_vertical": "expand_fill"}}},
    "prompt_list": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"sizing_horizontal": "expand_fill", "theme_constants": {"separation": 2}}}},
    "prompt_row": {"components": {
      "StackBox": {},
      "Widget": {"children": ["prompt_field", "prompt_view", "prompt_send", "prompt_stop",
                               "prompt_new"],
                  "theme_constants": {"separation": 4}}}},
    "prompt_field": {"components": {
      "TextField": {"placeholder_text": "Ask for a change; @path.png sends an image"},
      "Widget": {"sizing_horizontal": "expand_fill"}}},
    "prompt_view": {"components": {
      "Button": {"text": "View", "toggles": true},
      "Widget": {"focus_mode": "none",
                  "tooltip_text": "Send a picture of the viewport with the prompt"}}},
    "prompt_send": {"components": {"Button": {"text": "Send"},
                                    "Widget": {"focus_mode": "none"}}},
    "prompt_stop": {"components": {"Button": {"text": "Stop", "disabled": true},
                                    "Widget": {"focus_mode": "none"}}},
    "prompt_new": {"components": {"Button": {"text": "New"},
                                   "Widget": {"focus_mode": "none",
                                               "tooltip_text": "Start a new conversation"}}},
    "palette_panel": {"components": {
      "Widget": {"children": ["palette_column"], "anchor_left": 0.5, "anchor_right": 0.5,
                  "offset_left": -340, "offset_right": 340, "offset_top": 56,
                  "offset_bottom": 476, "visible": false,
                  "theme_styles": {"panel": {"background_color": [0.15, 0.16, 0.2, 0.98],
                                             "border_width": 1,
                                             "border_color": [0.35, 0.4, 0.5, 1],
                                             "corner_radius": 6, "content_margin": 8}}},
      "PanelBox": {}}},
    "palette_column": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"children": ["palette_query", "palette_scroll", "palette_form"],
                  "theme_constants": {"separation": 6}}}},
    "palette_query": {"components": {
      "TextField": {"placeholder_text": "Find a command by its name or what it does"},
      "Widget": {}}},
    "palette_scroll": {"components": {
      "ScrollBox": {"horizontal_scroll_mode": "disabled"},
      "Widget": {"children": ["palette_list"], "sizing_vertical": "expand_fill"}}},
    "palette_list": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"sizing_horizontal": "expand_fill", "theme_constants": {"separation": 0}}}},
    "palette_form": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"children": ["palette_title", "palette_about", "palette_form_scroll",
                               "palette_bar", "palette_result"],
                  "sizing_vertical": "expand_fill", "visible": false,
                  "theme_constants": {"separation": 6}}}},
    "palette_title": {"components": {"Label": {},
                                      "Widget": {"theme_colors":
                                                  {"font_color": [0.55, 0.75, 1, 1]}}}},
    "palette_about": {"components": {"Label": {"wrap": "word_smart", "max_lines_visible": 3},
                                      "Widget": {"theme_colors":
                                                  {"font_color": [0.75, 0.78, 0.84, 1]}}}},
    "palette_form_scroll": {"components": {
      "ScrollBox": {"horizontal_scroll_mode": "disabled"},
      "Widget": {"children": ["palette_fields"], "sizing_vertical": "expand_fill"}}},
    "palette_fields": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"sizing_horizontal": "expand_fill", "theme_constants": {"separation": 4}}}},
    "palette_bar": {"components": {
      "StackBox": {},
      "Widget": {"children": ["palette_run", "palette_back", "palette_close"],
                  "theme_constants": {"separation": 6}}}},
    "palette_run": {"components": {"Button": {"text": "Run"},
                                    "Widget": {"focus_mode": "none", "tooltip_text":
                                                "Strings as typed, the rest as JSON"}}},
    "palette_back": {"components": {"Button": {"text": "Back"},
                                     "Widget": {"focus_mode": "none"}}},
    "palette_close": {"components": {"Button": {"text": "Close"},
                                      "Widget": {"focus_mode": "none", "tooltip_text": "Escape"}}},
    "palette_result": {"components": {"Label": {"wrap": "word_smart", "max_lines_visible": 4},
                                       "Widget": {}}},
    "history_tab": {"components": {"Button": {"text": "History", "flat": true},
                                    "Widget": {"focus_mode": "none",
                                                "sizing_horizontal": "expand_fill",
                                                "theme_font_sizes": {"font_size": 14},
                                                "tooltip_text": "Every change to the project"}}},
    "history_bar": {"components": {
      "StackBox": {},
      "Widget": {"children": ["history_changes_mode", "history_snapshots_mode"],
                  "visible": false, "theme_constants": {"separation": 2}}}},
    "history_changes_mode": {"components": {"Button": {"text": "Changes", "pressed": true},
                                             "Widget": {"focus_mode": "none",
                                                         "sizing_horizontal": "expand_fill"}}},
    "history_snapshots_mode": {"components": {"Button": {"text": "Snapshots", "flat": true},
                                               "Widget": {"focus_mode": "none",
                                                           "sizing_horizontal": "expand_fill"}}},
    "history_snapshot_row": {"components": {
      "StackBox": {},
      "Widget": {"children": ["history_label", "history_snapshot"], "visible": false,
                  "theme_constants": {"separation": 4}}}},
    "history_label": {"components": {"TextField": {"placeholder_text": "Snapshot label"},
                                      "Widget": {"sizing_horizontal": "expand_fill"}}},
    "history_snapshot": {"components": {"Button": {"text": "Snapshot"},
                                         "Widget": {"focus_mode": "none", "tooltip_text":
                                                     "Keep the project as it is now"}}},
    "history_scroll": {"components": {
      "ScrollBox": {"horizontal_scroll_mode": "disabled"},
      "Widget": {"children": ["history_list"], "sizing_vertical": "expand_fill",
                  "visible": false}}},
    "history_list": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"sizing_horizontal": "expand_fill", "theme_constants": {"separation": 1}}}},
    "history_more_row": {"components": {"Button": {"text": "More"},
                                         "Widget": {"focus_mode": "none", "visible": false,
                                                     "tooltip_text": "Older changes"}}},
    "history_note": {"components": {"Label": {"wrap": "word_smart"}, "Widget": {"visible": false}}},
    "history_details_scroll": {"components": {
      "ScrollBox": {"horizontal_scroll_mode": "disabled"},
      "Widget": {"children": ["history_details"], "sizing_vertical": "expand_fill",
                  "visible": false}}},
    "history_details": {"components": {
      "StackBox": {"vertical": true},
      "Widget": {"sizing_horizontal": "expand_fill", "theme_constants": {"separation": 2}}}},
    "command_bar": {"components": {
      "TextField": {"placeholder_text":
                    "Run a command, such as entity.create {\"id\": \"crate\"}"},
      "Widget": {}}}
  }
})json";

constexpr Vec4 kComponentColor{0.55F, 0.75F, 1.0F, 1.0F};

json::Value parse_or_die(std::string_view text) {
    auto parsed = json::parse(text);
    SLASH_ASSERT(parsed.ok(), "the editor's layout parses");
    return std::move(parsed).value();
}

std::string cut(std::string text) {
    if (text.size() > kConsoleLineLength) {
        text.resize(kConsoleLineLength);
        text += "...";
    }
    return text;
}

// A command's reply as one console line.
std::string describe(const command::Reply& reply) {
    if (!reply.ok) {
        return reply.message;
    }
    return json::write(reply.value, json::Style::Compact);
}

// The children an entity lists in the components that make trees: 2D and 3D transforms and
// controls.
std::vector<entt::entity> children_of(const world::World& world, entt::entity entity) {
    const auto& ecs = world.ecs();
    std::vector<entt::entity> out;
    if (const auto* placed = ecs.try_get<world::Transform2D>(entity); placed != nullptr) {
        out.insert(out.end(), placed->children.begin(), placed->children.end());
    }
    if (const auto* placed = ecs.try_get<world::Transform3D>(entity); placed != nullptr) {
        out.insert(out.end(), placed->children.begin(), placed->children.end());
    }
    if (const auto* control = ecs.try_get<world::Widget>(entity); control != nullptr) {
        out.insert(out.end(), control->children.begin(), control->children.end());
    }
    return out;
}

} // namespace

Editor::Editor(command::Session& session) : session_(&session), world_(components_) {
    world::register_builtin_components(components_);
    input::install(world_);
    // The editor's text is in the engine's own font, as the debug overlay's.
    ui::Settings settings;
    settings.allow_system_fallback = false;
    ui::install(world_, session.assets(), settings);
    const auto loaded = world::load_scene(world_, parse_or_die(kLayout));
    SLASH_ASSERT(loaded.ok(), "the editor's layout loads");
    // Edit mode: the world stays as authored until Play.
    session_->set_playing(false);
}

entt::entity Editor::make(std::string_view id, const json::Value& components) {
    entt::entity entity = world_.find(id);
    if (entity == entt::null) {
        auto made = world_.create(id);
        SLASH_ASSERT(made.ok(), "an editor control's ID is free");
        entity = made.value();
    }
    for (const auto& [name, values] : components.as_object()) {
        const world::ComponentType* type = components_.find(name);
        SLASH_ASSERT(type != nullptr, "an editor control's component exists");
        std::string path;
        const auto assigned = type->assign(world_, entity, values, path);
        SLASH_ASSERT(assigned.ok(), "an editor control's fields are valid");
    }
    return entity;
}

void Editor::set_children(entt::entity parent, const std::vector<entt::entity>& children) {
    world_.ecs().get<world::Widget>(parent).children = children;
}

void Editor::drop_from(std::string_view prefix, std::size_t from) {
    for (std::size_t i = from;; ++i) {
        const entt::entity gone = world_.find(std::string(prefix) + std::to_string(i));
        if (gone == entt::null) {
            break;
        }
        world_.destroy(gone);
    }
}

// ---- Input ----

bool Editor::editing_text() const {
    // A text field with focus takes the keys, as Godot's line edits do: even one that isn't
    // editing yet, so that Delete or a tool's key typed into it never reaches the shortcuts.
    const entt::entity focus = ui::focus_owner(world_);
    return focus != entt::null && world_.ecs().any_of<world::TextField, world::TextArea>(focus);
}

void Editor::drop_focus_outside(Vec2 at) {
    // A press away from the text field (or the code panel's text) with focus gives the keys back
    // to the shortcuts.
    const entt::entity focus = ui::focus_owner(world_);
    if (focus == entt::null || !world_.ecs().any_of<world::TextField, world::TextArea>(focus)) {
        return;
    }
    const ui::Layout placed = ui::layout(world_, *ui::fonts(world_), window_);
    const ui::Placed* field = placed.find(focus);
    if (field == nullptr) {
        return;
    }
    const Vec2 corner = field->transform.apply({0.0F, 0.0F});
    const bool inside = at.x >= corner.x && at.y >= corner.y && at.x < corner.x + field->size.x &&
                        at.y < corner.y + field->size.y;
    if (!inside) {
        ui::release_focus(world_);
    }
}

void Editor::push_game(const input::Event& event) const {
    input::Event moved = event;
    moved.position = event.position - viewport_.position;
    input::push(session_->world(), moved);
}

void Editor::shortcut(const input::Event& event) {
    if (event.type != input::EventType::Key || !event.pressed || event.echo) {
        return;
    }
    const input::Modifiers& held = event.modifiers;
    const bool command = held.ctrl || held.meta;
    switch (event.key) {
    case input::Key::F5:
        if (held.shift) {
            (void)stop();
        } else if (mode_ == Mode::Edit) {
            (void)play();
        }
        break;
    case input::Key::Z:
        if (command) {
            (void)undo_or_redo(held.shift ? "redo" : "undo");
        }
        break;
    case input::Key::Y:
        if (command) {
            (void)undo_or_redo("redo");
        }
        break;
    case input::Key::S:
        if (command && code_shown_) {
            (void)save_code();
        } else if (command) {
            (void)run("scene.save", json::Object{});
        }
        break;
    case input::Key::Escape:
        end_drag(false);
        if (!armed_asset_.empty()) {
            arm_asset({});
        }
        break;
    case input::Key::Q:
    case input::Key::W:
    case input::Key::E:
    case input::Key::R:
        if (!command && mode_ == Mode::Edit && drag_.kind == Drag::Kind::None) {
            // Q, W, E and R, in the toolbar's order.
            constexpr std::array<input::Key, 4> kKeys{input::Key::Q, input::Key::W, input::Key::E,
                                                      input::Key::R};
            constexpr std::array<Tool, 4> kTools{Tool::Select, Tool::Move, Tool::Rotate,
                                                 Tool::Scale};
            const auto index = static_cast<std::size_t>(
                std::find(kKeys.begin(), kKeys.end(), event.key) - kKeys.begin());
            set_tool(kTools.at(index));
        }
        break;
    case input::Key::F:
        if (!command && !selection_.empty() && mode_ == Mode::Edit) {
            (void)focus(selection_.front());
        }
        break;
    case input::Key::Delete:
    case input::Key::Backspace: // Mac keyboards' Delete
        if (mode_ == Mode::Edit) {
            delete_selection();
        }
        break;
    default:
        break;
    }
}

void Editor::delete_selection() {
    if (selection_.empty()) {
        return;
    }
    // Entities under another selected entity go with it.
    const world::World& game = session_->world();
    std::set<entt::entity> under;
    const auto visit = [&](auto&& self, entt::entity entity) -> void {
        for (const entt::entity child : children_of(game, entity)) {
            if (game.valid(child) && under.insert(child).second) {
                self(self, child);
            }
        }
    };
    for (const std::string& id : selection_) {
        if (const entt::entity entity = game.find(id); entity != entt::null) {
            visit(visit, entity);
        }
    }
    json::Array calls;
    for (const std::string& id : selection_) {
        const entt::entity entity = game.find(id);
        if (entity == entt::null || under.contains(entity)) {
            continue;
        }
        json::Value call;
        call["command"] = "entity.destroy";
        call["params"]["id"] = id;
        calls.push_back(std::move(call));
    }
    if (calls.size() == 1) {
        (void)run("entity.destroy", calls.front()["params"]);
    } else if (!calls.empty()) {
        // One undo step for them all.
        json::Value params;
        params["commands"] = std::move(calls);
        (void)run("batch", params);
    }
}

bool Editor::handle(const input::Event& event) {
    using input::EventType;
    const bool playing = mode_ == Mode::Play;
    // The viewport takes no input while the code panel is in its place or the palette over it.
    const bool viewport_free = !code_shown_ && !palette_open_;
    switch (event.type) {
    case EventType::Key:
        // Ctrl+Shift+P opens and closes the palette and Escape closes it, wherever focus is.
        if (event.pressed && !event.echo &&
            ((event.key == input::Key::P && event.modifiers.shift &&
              (event.modifiers.ctrl || event.modifiers.meta)) ||
             (event.key == input::Key::Escape && palette_open_))) {
            open_palette(!palette_open_);
            return true;
        }
        // Ctrl+S saves the code panel's file even while its text has focus.
        if (event.pressed && !event.echo && event.key == input::Key::S &&
            (event.modifiers.ctrl || event.modifiers.meta) && code_shown_ &&
            ui::focus_owner(world_) == world_.find("code_text")) {
            (void)save_code();
            return true;
        }
        // Keys go to a field being edited, then to the game while it plays, else to the
        // editor's shortcuts.
        if (editing_text()) {
            input::push(world_, event);
        } else if (playing && (event.key != input::Key::F5 || !event.modifiers.shift)) {
            input::push(session_->world(), event);
        } else {
            shortcut(event);
            input::push(world_, event);
        }
        return true;
    case EventType::MouseButton:
    case EventType::ScreenTouch: {
        if (event.pressed) {
            drop_focus_outside(event.position);
        }
        // In Edit mode the viewport's tools and camera take its presses and their releases.
        if (viewport_free && handle_viewport(event)) {
            if (event.pressed) {
                input::push(world_, event); // still ends editing a field
            }
            return true;
        }
        const unsigned bit =
            event.type == EventType::MouseButton
                ? 1U << static_cast<unsigned>(event.button)
                : 1U << (16U + static_cast<unsigned>(std::clamp(event.index, 0, 15)));
        // A press over the viewport while playing is the game's, and so is its release.
        if (event.pressed && playing && viewport_free && viewport_.contains(event.position)) {
            pressing_ |= bit;
            push_game(event);
            return true;
        }
        if (!event.pressed && (pressing_ & bit) != 0) {
            pressing_ &= ~bit;
            push_game(event);
            return true;
        }
        input::push(world_, event);
        return true;
    }
    case EventType::MouseMotion:
    case EventType::ScreenDrag:
        if (viewport_free && handle_viewport(event)) {
            return true;
        }
        input::push(world_, event);
        if (playing && ((viewport_free && viewport_.contains(event.position)) || pressing_ != 0)) {
            push_game(event);
        }
        return true;
    case EventType::Ime:
        // What an input method composes goes where the keys go.
        if (editing_text()) {
            input::push(world_, event);
        } else if (playing) {
            input::push(session_->world(), event);
        }
        return true;
    default:
        // Gamepads and actions are the game's.
        return false;
    }
}

// ---- Modes and selection ----

Result<void> Editor::begin_play() {
    end_drag(false);
    // Attached, the game and its history are the agent's session's: Play and Stop play and pause
    // it, and put nothing back.
    if (!attached_.empty()) {
        mode_ = Mode::Play;
        return {};
    }
    json::Value snapshot;
    snapshot["name"] = kPlaySnapshot;
    if (const command::Reply taken = run("world.snapshot", snapshot); !taken.ok) {
        return make_error(ErrorCode::InvalidArgument, taken.message);
    }
    // What is done while playing is undone by Stop, so it starts a history of its own; the
    // edits before Play come back with Stop.
    session_->set_aside_history();
    mode_ = Mode::Play;
    return {};
}

Result<void> Editor::play() {
    if (mode_ == Mode::Play) {
        return make_error(ErrorCode::InvalidArgument, "the editor is already playing");
    }
    if (prompting()) {
        return make_error(ErrorCode::InvalidArgument, "a prompt is running: wait or stop it");
    }
    if (auto begun = begin_play(); !begun) {
        return begun;
    }
    if (const command::Reply played = run("play", json::Object{}); !played.ok) {
        mode_ = Mode::Edit;
        if (attached_.empty()) {
            session_->bring_back_history();
        }
        return make_error(ErrorCode::InvalidArgument, played.message);
    }
    return {};
}

Result<void> Editor::stop() {
    if (mode_ == Mode::Edit) {
        return make_error(ErrorCode::InvalidArgument, "the editor isn't playing");
    }
    if (session_->playing()) {
        (void)run("pause", json::Object{});
    }
    if (!attached_.empty()) {
        mode_ = Mode::Edit;
        pressing_ = 0;
        return {};
    }
    json::Value snapshot;
    snapshot["name"] = kPlaySnapshot;
    const command::Reply restored = run("world.restore", snapshot);
    mode_ = Mode::Edit;
    pressing_ = 0;
    // Undo goes on from the last edit before Play, not into the game as it played.
    session_->bring_back_history();
    if (!restored.ok) {
        return make_error(ErrorCode::InvalidArgument, restored.message);
    }
    session_->world().reset_state();
    return {};
}

Result<void> Editor::select(std::vector<std::string> ids) {
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (session_->world().find(ids[i]) == entt::null) {
            return make_error(ErrorCode::NotFound, "/ids/" + std::to_string(i) +
                                                       ": no entity has the id \"" + ids[i] + "\"");
        }
    }
    // Each once, first time first.
    std::vector<std::string> unique;
    std::unordered_set<std::string> seen;
    for (std::string& id : ids) {
        if (seen.insert(id).second) {
            unique.push_back(std::move(id));
        }
    }
    selection_ = std::move(unique);
    // The inspector shows the new selection at once, for editor.state too.
    sync_inspector();
    return {};
}

// ---- Commands and the console ----

command::Reply Editor::undo_or_redo(std::string_view which) {
    // A prompt's changes become one step when it ends: undoing in the middle would split them.
    if (prompting()) {
        note("wait for the prompt to end, or stop it, before " + std::string(which), true);
        return command::Reply::failure(-32002, "a prompt is running");
    }
    return run(which, json::Object{});
}

void Editor::send_prompt() {
    auto& field = world_.ecs().get<world::TextField>(world_.find("prompt_field"));
    if (field.text.empty() || prompting()) {
        return;
    }
    const bool view = world_.ecs().get<world::Button>(world_.find("prompt_view")).pressed;
    if (auto sent = prompt(field.text, {.images = {}, .view = view}); !sent) {
        prompt_note(PromptLine::Kind::Error, sent.error().message);
        return;
    }
    field.text.clear();
}

void Editor::note(std::string text, bool error) {
    console_.push_back({.text = cut(std::move(text)), .error = error});
    ++console_serial_;
    while (console_.size() > kConsoleLines) {
        console_.pop_front();
    }
}

command::Reply Editor::run(std::string_view name, const json::Value& params) {
    // An undo, a load or a command from the bar in the middle of a drag drops the drag first,
    // so the drag's start never lands on the world the command leaves.
    if (drag_.kind == Drag::Kind::Handle) {
        end_drag(false);
    }
    // While a prompt runs, its edits are the only ones the editor makes, so they stay one step.
    if (prompting()) {
        const command::Command* command = session_->commands().find(name);
        if (command != nullptr && (command::changes_world(command->effect) ||
                                   command->effect == command::Effect::History)) {
            command::Reply refused = command::Reply::failure(
                command::code::kInvalidArgument, "a prompt is running: wait for it, or stop it");
            note("> " + std::string(name));
            note(refused.message, true);
            return refused;
        }
    }
    command::Reply reply = session_->call(name, params);
    if (reply.ok && (name == "scene.save" || name == "scene.open" || name == "scene.new")) {
        scenes_dirty_ = true; // the open scene's row stands out
    }
    std::string line = "> " + std::string(name);
    if (params.is_object() && params.size() > 0) {
        line += " " + json::write(params, json::Style::Compact);
    }
    note(std::move(line));
    note(describe(reply), !reply.ok);
    return reply;
}

command::Reply Editor::run_line(std::string_view line) {
    // The command's name, then its params.
    const auto begin = line.find_first_not_of(" \t");
    if (begin == std::string_view::npos) {
        return command::Reply::failure(-32602, "type a command's name, then its params as JSON");
    }
    line.remove_prefix(begin);
    const auto end = line.find_first_of(" \t{");
    const std::string_view name = line.substr(0, end);
    json::Value params = json::Object{};
    if (end != std::string_view::npos) {
        const std::string_view rest = line.substr(end);
        if (rest.find_first_not_of(" \t") != std::string_view::npos) {
            auto parsed = json::parse(rest);
            if (!parsed) {
                note("> " + std::string(line));
                note("the params aren't JSON: " + parsed.error().message, true);
                return command::Reply::failure(-32700,
                                               "the params aren't JSON: " + parsed.error().message);
            }
            params = std::move(parsed).value();
        }
    }
    return run(name, params);
}

json::Value Editor::state() const {
    json::Value out;
    out["mode"] = mode_ == Mode::Play ? "play" : "edit";
    out["playing"] = session_->playing();
    json::Array selected;
    for (const std::string& id : selection_) {
        selected.emplace_back(id);
    }
    out["selection"] = std::move(selected);
    out["viewport"]["position"] = json::Array{viewport_.position.x, viewport_.position.y};
    out["viewport"]["size"] = json::Array{viewport_.size.x, viewport_.size.y};
    out["entities"] = static_cast<std::int64_t>(rows_.size());
    out["tool"] = tool_name(tool_);
    if (!attached_.empty()) {
        out["attached"] = attached_;
    }
    if (camera_.active) {
        json::Value& camera = out["camera"];
        camera["center"] = json::Array{to_float(camera_.center.x), to_float(camera_.center.y)};
        camera["zoom"] = camera_.zoom;
        camera["target"] = json::Array{to_float(camera_.target.x), to_float(camera_.target.y),
                                       to_float(camera_.target.z)};
        camera["yaw"] = camera_.yaw;
        camera["pitch"] = camera_.pitch;
        camera["distance"] = camera_.distance;
    }
    if (!fields_.empty()) {
        json::Value inspected;
        for (const FieldRow& row : fields_) {
            json::Value* component = inspected.find(row.component);
            if (component == nullptr) {
                inspected[row.component] = json::Object{};
                component = inspected.find(row.component);
            }
            (*component)[row.field] = row.text;
        }
        out["inspector"] = std::move(inspected);
    }
    if (!console_.empty()) {
        out["console"] = console_.back().text;
    }
    if (code_shown_ || !code_path_.empty()) {
        json::Value& code = out["code"];
        code["shown"] = code_shown_;
        if (!code_path_.empty()) {
            code["path"] = code_path_;
            code["dirty"] = code_dirty();
        }
        std::int64_t errors = 0;
        for (const CodeProblem& problem : code_problems_) {
            errors += problem.error ? 1 : 0;
        }
        code["errors"] = errors;
        code["warnings"] = static_cast<std::int64_t>(code_problems_.size()) - errors;
    }
    if (palette_open_) {
        json::Value& palette = out["palette"];
        palette["query"] = palette_query_ == "\x01" ? std::string() : palette_query_;
        palette["matches"] = static_cast<std::int64_t>(palette_matches_.size());
        if (!palette_command_.empty()) {
            palette["command"] = palette_command_;
        }
        if (!palette_result_.empty()) {
            palette[palette_failed_ ? "error" : "result"] = palette_result_;
        }
    }
    if (assets_shown_ || !armed_asset_.empty()) {
        json::Value& assets = out["assets"];
        assets["shown"] = assets_shown_;
        assets["listed"] = static_cast<std::int64_t>(asset_rows_.size());
        if (!armed_asset_.empty()) {
            assets["armed"] = armed_asset_;
        }
    }
    if (prompting() || !prompt_log_.empty()) {
        json::Value& prompt = out["prompt"];
        prompt["running"] = prompting();
        if (!prompt_log_.empty()) {
            prompt["last"] = prompt_log_.back().text;
        }
    }
    return out;
}

// ---- Each tick ----

void Editor::layout_panels(Vec2 window) {
    window_ = window;
    ui::set_viewport(world_, window);
    const ui::Layout placed = ui::layout(world_, *ui::fonts(world_), window);
    if (const ui::Placed* view = placed.find(world_.find("viewport")); view != nullptr) {
        viewport_ = {.position = view->transform.apply({0.0F, 0.0F}), .size = view->size};
    }
    ui::set_viewport(session_->world(), viewport_.size);
}

void Editor::sync_toolbar() {
    auto& ecs = world_.ecs();
    const bool playing = mode_ == Mode::Play;
    ecs.get<world::Button>(world_.find("play")).text = playing ? "Stop" : "Play";
    auto& pause = ecs.get<world::Button>(world_.find("pause"));
    pause.disabled = !playing;
    pause.text = session_->playing() || !playing ? "Pause" : "Resume";
    ecs.get<world::Button>(world_.find("step")).disabled = session_->playing();
    for (const Tool tool : {Tool::Select, Tool::Move, Tool::Rotate, Tool::Scale}) {
        auto& button = ecs.get<world::Button>(world_.find("tool_" + std::string(tool_name(tool))));
        button.pressed = tool == tool_;
        button.flat = !button.pressed;
        button.disabled = playing;
    }
    ecs.get<world::Button>(world_.find("view_reset")).disabled = !camera_.active || playing;
    const world::World& game = session_->world();
    std::string status = "Editing";
    if (playing) {
        status = session_->playing() ? "Playing" : "Paused";
    }
    if (!attached_.empty()) {
        status += " · attached to " + attached_;
    }
    if (const std::string& scene = session_->scene_path(); !scene.empty()) {
        status += " · " + scene;
    }
    status += " · " + std::to_string(game.size()) + (game.size() == 1 ? " entity" : " entities");
    status += " · tick " + std::to_string(game.tick());
    ecs.get<world::Label>(world_.find("status")).text = std::move(status);
}

void Editor::sync_scene() {
    const world::World& game = session_->world();
    // Every entity with an ID, each under its parent, roots in ID order.
    std::vector<SceneRow> rows;
    std::set<entt::entity> placed;
    std::set<entt::entity> children;
    for (const std::string_view id : game.ids()) {
        for (const entt::entity child : children_of(game, game.find(id))) {
            children.insert(child);
        }
    }
    const auto visit = [&](auto&& self, entt::entity entity, int depth) -> void {
        if (!placed.insert(entity).second || game.id_of(entity).empty()) {
            return;
        }
        rows.push_back({.id = std::string(game.id_of(entity)), .depth = depth});
        for (const entt::entity child : children_of(game, entity)) {
            if (game.valid(child)) {
                self(self, child, depth + 1);
            }
        }
    };
    for (const std::string_view id : game.ids()) {
        const entt::entity entity = game.find(id);
        if (!children.contains(entity)) {
            visit(visit, entity, 0);
        }
    }
    // Entities in a loop of children have no root: list them at the top level.
    for (const std::string_view id : game.ids()) {
        visit(visit, game.find(id), 0);
    }
    // Selected entities that are gone are dropped.
    std::erase_if(selection_, [&](const std::string& id) { return game.find(id) == entt::null; });

    auto& ecs = world_.ecs();
    std::vector<entt::entity> shown;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::string id = "scene_row_" + std::to_string(i);
        json::Value components;
        components["Button"]["toggles"] = true;
        components["Button"]["alignment"] = "left";
        components["Widget"]["focus_mode"] = "none";
        const entt::entity row = make(id, components);
        auto& button = ecs.get<world::Button>(row);
        button.text = std::string(static_cast<std::size_t>(rows[i].depth) * 3, ' ') + rows[i].id;
        button.pressed =
            std::find(selection_.begin(), selection_.end(), rows[i].id) != selection_.end();
        // The selection stands out: only its rows draw their box.
        button.flat = !button.pressed;
        shown.push_back(row);
    }
    for (std::size_t i = rows.size(); i < rows_.size(); ++i) {
        world_.destroy(world_.find("scene_row_" + std::to_string(i)));
    }
    set_children(world_.find("scene_list"), shown);
    rows_ = std::move(rows);
}

bool Editor::sync_inspector() {
    auto& ecs = world_.ecs();
    const world::World& game = session_->world();
    const std::string inspected = selection_.empty() ? std::string() : selection_.front();
    const entt::entity entity = inspected.empty() ? entt::null : game.find(inspected);

    ecs.get<world::Label>(world_.find("inspector_title")).text =
        entity == entt::null ? "Nothing selected" : inspected;
    ecs.get<world::Widget>(world_.find("inspector_actions")).visible = entity != entt::null;
    ecs.get<world::Widget>(world_.find("add_component")).visible = entity != entt::null;

    // Each component the entity has, and each of its fields, as the registry reads them.
    std::vector<FieldRow> fields;
    std::vector<std::string> component_names;
    if (entity != entt::null) {
        for (const auto& type : game.components().types()) {
            if (!type->has(game, entity)) {
                continue;
            }
            component_names.push_back(type->name());
            const json::Value values = type->get(game, entity);
            if (!values.is_object()) {
                continue;
            }
            for (const auto& [field, value] : values.as_object()) {
                fields.push_back({.control = "field_" + std::to_string(fields.size()),
                                  .component = type->name(),
                                  .field = field,
                                  .text = value.is_string()
                                              ? value.as_string()
                                              : json::write(value, json::Style::Compact)});
            }
        }
    }

    // A field being typed in keeps its rows until it is done, though the entity changed.
    if (inspected == inspected_) {
        const entt::entity focus = ui::focus_owner(world_);
        const bool typing = std::any_of(fields_.begin(), fields_.end(), [&](const FieldRow& row) {
            return focus != entt::null && world_.id_of(focus) == row.control &&
                   ui::is_editing(world_, focus);
        });
        if (typing && fields.size() != fields_.size()) {
            return false;
        }
    }

    // The same rows as before only change their text, and not while being edited; any other
    // change makes them again.
    const bool same_rows = inspected == inspected_ && fields.size() == fields_.size() &&
                           std::equal(fields.begin(), fields.end(), fields_.begin(),
                                      [](const FieldRow& a, const FieldRow& b) {
                                          return a.component == b.component && a.field == b.field;
                                      });
    if (same_rows) {
        for (const FieldRow& row : fields) {
            const entt::entity control = world_.find(row.control);
            if (control != entt::null && !ui::is_editing(world_, control)) {
                ecs.get<world::TextField>(control).text = row.text;
            }
        }
        fields_ = std::move(fields);
        return true;
    }

    // Made again: a header per component with a Remove button, then a row per field.
    const entt::entity list = world_.find("inspector_list");
    for (const entt::entity old :
         std::vector<entt::entity>(ecs.get<world::Widget>(list).children)) {
        for (const entt::entity part : std::vector<entt::entity>(children_of(world_, old))) {
            for (const entt::entity inner : children_of(world_, part)) {
                world_.destroy(inner);
            }
            world_.destroy(part);
        }
        world_.destroy(old);
    }
    std::vector<entt::entity> shown;
    std::size_t field = 0;
    for (std::size_t c = 0; c < component_names.size(); ++c) {
        const std::string& name = component_names[c];
        json::Value header_label;
        header_label["Label"]["text"] = name;
        header_label["Widget"]["sizing_horizontal"] = "expand_fill";
        header_label["Widget"]["theme_colors"]["font_color"] =
            json::Array{kComponentColor.x, kComponentColor.y, kComponentColor.z, 1.0};
        const entt::entity label = make("component_label_" + std::to_string(c), header_label);
        json::Value remove;
        remove["Button"]["text"] = "Remove";
        remove["Button"]["flat"] = true;
        remove["Widget"]["focus_mode"] = "none";
        std::string tooltip = "Remove " + name;
        tooltip += " from ";
        tooltip += inspected;
        remove["Widget"]["tooltip_text"] = std::move(tooltip);
        const entt::entity remove_button = make("component_remove_" + std::to_string(c), remove);
        json::Value header;
        header["StackBox"] = json::Object{};
        header["Widget"] = json::Object{};
        const entt::entity row = make("component_" + std::to_string(c), header);
        set_children(row, {label, remove_button});
        shown.push_back(row);
        for (; field < fields.size() && fields[field].component == name; ++field) {
            const FieldRow& item = fields[field];
            json::Value name_label;
            name_label["Label"]["text"] = item.field;
            name_label["Label"]["clip_text"] = true;
            name_label["Widget"]["min_size"] = json::Array{kFieldLabelWidth, 0.0};
            name_label["Widget"]["tooltip_text"] = name + "." + item.field;
            const entt::entity name_control =
                make("field_label_" + std::to_string(field), name_label);
            json::Value edit;
            edit["TextField"]["text"] = item.text;
            edit["TextField"]["select_all_on_focus"] = true;
            edit["Widget"]["sizing_horizontal"] = "expand_fill";
            const entt::entity edit_control = make(item.control, edit);
            json::Value line;
            line["StackBox"] = json::Object{};
            line["Widget"] = json::Object{};
            const entt::entity field_row = make("field_row_" + std::to_string(field), line);
            set_children(field_row, {name_control, edit_control});
            shown.push_back(field_row);
        }
    }
    set_children(list, shown);
    fields_ = std::move(fields);
    inspected_ = inspected;
    return true;
}

void Editor::sync_console() {
    if (console_shown_ == console_serial_) {
        return;
    }
    console_shown_ = console_serial_;
    auto& ecs = world_.ecs();
    std::vector<entt::entity> shown;
    for (std::size_t i = 0; i < console_.size(); ++i) {
        json::Value line;
        line["Label"]["text"] = console_[i].text;
        line["Label"]["clip_text"] = true;
        const Vec4 color = console_[i].error ? kErrorColor : kNoteColor;
        line["Widget"]["theme_colors"]["font_color"] = json::Array{color.x, color.y, color.z, 1.0};
        shown.push_back(make("console_line_" + std::to_string(i), line));
    }
    set_children(world_.find("console_list"), shown);
    // The newest line in view.
    const entt::entity scroll = world_.find("console_scroll");
    ecs.get<world::ScrollBox>(scroll).scroll_vertical = 1 << 30;
}

void Editor::submit_field(const FieldRow& row, const std::string& text) {
    const world::World& game = session_->world();
    const entt::entity entity = game.find(inspected_);
    if (entity == entt::null) {
        return;
    }
    // A field is JSON, or a string's text as it is.
    json::Value value;
    const world::ComponentType* type = game.components().find(row.component);
    json::Value current;
    if (type != nullptr && type->has(game, entity)) {
        const json::Value values = type->get(game, entity);
        if (const json::Value* found = values.find(row.field); found != nullptr) {
            current = *found;
        }
    }
    // Enter on a field left as it was changes nothing.
    if (text == row.text) {
        return;
    }
    auto parsed = json::parse(text);
    if (current.is_string() || (current.is_null() && !parsed)) {
        // A string, or an unset field (null) given text that isn't JSON: the text as it is.
        value = text;
    } else if (parsed) {
        value = std::move(parsed).value();
    } else {
        note(row.component + "." + row.field + " needs JSON: " + parsed.error().message, true);
        return;
    }
    json::Value params;
    params["id"] = inspected_;
    params["components"][row.component][row.field] = std::move(value);
    (void)run("component.set", params);
}

void Editor::apply_events() {
    const auto pressed = [&](std::string_view id) {
        return ui::was_pressed(world_, world_.find(id));
    };
    if (pressed("play")) {
        if (mode_ == Mode::Play) {
            (void)stop();
        } else {
            (void)play();
        }
    }
    if (pressed("pause") && mode_ == Mode::Play) {
        (void)run(session_->playing() ? "pause" : "play", json::Object{});
    }
    if (pressed("step")) {
        json::Value params;
        params["ticks"] = 1;
        (void)run("step", params);
    }
    if (pressed("undo")) {
        (void)undo_or_redo("undo");
    }
    if (pressed("redo")) {
        (void)undo_or_redo("redo");
    }
    if (pressed("code_toggle")) {
        show_code(!code_shown_);
    }
    if (pressed("code_save")) {
        (void)save_code();
    }
    if (pressed("code_check")) {
        check_code();
    }
    if (!code_dirty()) {
        code_asked_.clear();
    }
    for (std::size_t i = 0; i < code_files_.size(); ++i) {
        if (pressed("code_file_" + std::to_string(i))) {
            const std::string path = code_files_[i];
            // A second click on the same file drops the open one's unsaved changes.
            const bool again = code_asked_ == path;
            if (auto opened = open_code(path, again); !opened) {
                code_asked_ = path;
                note(opened.error().message, true);
            }
            break;
        }
    }
    if (pressed("prompt_send")) {
        send_prompt();
    }
    apply_palette_events();
    if (pressed("prompt_stop")) {
        stop_prompt();
    }
    if (pressed("prompt_new")) {
        new_chat();
    }
    if (pressed("save")) {
        (void)run("scene.save", json::Object{});
    }
    for (const Tool tool : {Tool::Select, Tool::Move, Tool::Rotate, Tool::Scale}) {
        if (pressed("tool_" + std::string(tool_name(tool)))) {
            set_tool(tool);
        }
    }
    if (pressed("view_reset")) {
        reset_camera();
    }
    if (pressed("scene_add")) {
        const command::Reply made = run("entity.create", json::Object{});
        if (made.ok) {
            if (const json::Value* id = made.value.find("id"); id != nullptr && id->is_string()) {
                (void)select({id->as_string()});
            }
        }
    }
    if (pressed("delete_entity")) {
        delete_selection();
    }
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (pressed("scene_row_" + std::to_string(i))) {
            (void)select({rows_[i].id});
        }
    }
    for (std::size_t c = 0;; ++c) {
        const entt::entity remove = world_.find("component_remove_" + std::to_string(c));
        if (remove == entt::null) {
            break;
        }
        if (ui::was_pressed(world_, remove)) {
            const entt::entity label = world_.find("component_label_" + std::to_string(c));
            json::Value params;
            params["id"] = inspected_;
            params["components"] = json::Array{world_.ecs().get<world::Label>(label).text};
            (void)run("component.remove", params);
        }
    }
    for (const ui::UiEvent& event : ui::events(world_)) {
        if (event.kind != "text_submitted") {
            continue;
        }
        if (event.id == "command_bar") {
            if (!event.text.empty()) {
                (void)run_line(event.text);
            }
            world_.ecs().get<world::TextField>(world_.find("command_bar")).text.clear();
        } else if (event.id == "prompt_field") {
            send_prompt();
        } else if (event.id == "palette_query") {
            if (!palette_matches_.empty()) {
                const std::string first = palette_matches_.front();
                (void)palette_pick(first);
            }
        } else if (event.id.starts_with("palette_field_")) {
            (void)palette_run();
        } else if (event.id == "history_label") {
            // Enter takes the snapshot, as the Snapshot button does, which history off disables.
            if (!history_off_) {
                (void)take_snapshot(event.text);
            }
        } else if (event.id == "add_component") {
            if (!event.text.empty() && !inspected_.empty()) {
                json::Value params;
                params["id"] = inspected_;
                params["components"][event.text] = json::Object{};
                (void)run("component.set", params);
            }
            world_.ecs().get<world::TextField>(world_.find("add_component")).text.clear();
        } else {
            for (const FieldRow& row : fields_) {
                if (row.control == event.id) {
                    submit_field(row, event.text);
                    break;
                }
            }
        }
    }
}

void Editor::update(Vec2 window, double tick_seconds) {
    if (history_shown_) {
        ++history_poll_;
        ++history_since_edit_;
    }
    layout_panels(window);
    sync_toolbar();
    world_.step(tick_seconds);
    apply_events();

    // The panels show the world as it is now: again after each change, and every few ticks
    // while it plays.
    // An agent's play (over --serve) plays as the Play button does, from a snapshot taken
    // before the game's first tick.
    if (mode_ == Mode::Edit && session_->playing()) {
        if (auto begun = begin_play(); !begun) {
            note(begun.error().message, true);
        }
    }
    const std::uint64_t revision = session_->revision();
    const std::uint64_t tick = session_->world().tick();
    const bool running = mode_ == Mode::Play && session_->playing() &&
                         (tick < refreshed_tick_ || tick - refreshed_tick_ >= kPlayRefreshTicks);
    if (running) {
        refreshed_tick_ = tick;
    }
    if (revision != scene_revision_ || running) {
        sync_scene();
        scene_revision_ = revision;
    } else {
        // The selection's buttons follow it.
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            auto& button =
                world_.ecs().get<world::Button>(world_.find("scene_row_" + std::to_string(i)));
            button.pressed =
                std::find(selection_.begin(), selection_.end(), rows_[i].id) != selection_.end();
            button.flat = !button.pressed;
        }
    }
    const std::string inspected = selection_.empty() ? std::string() : selection_.front();
    if ((revision != inspector_revision_ || inspected != inspected_ || running) &&
        sync_inspector()) {
        inspector_revision_ = revision;
    }
    advance_prompt();
    sync_toolbar();
    sync_console();
    sync_prompt();
    sync_code();
    sync_palette();
    sync_assets();
}

} // namespace slash::editor
