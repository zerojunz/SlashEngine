// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#include "slash/ui/ui.hpp"

#include "internal.hpp"
#include "syntax_highlighter.hpp"

#include "slash/core/text.hpp"
#include "slash/input/input.hpp"
#include "slash/l10n/l10n.hpp"
#include "slash/render/image.hpp"
#include "slash/video/video.hpp"
#include "slash/world/aliases.hpp"
#include "slash/world/scene.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace slash::ui {
namespace {

struct TargetSizes {
    std::map<std::string, Vec2, std::less<>> sizes;
};

struct SettingsKey {
    Vec2 viewport;
    std::string theme;
    bool allow_system_fallback = true;
    double tooltip_delay_sec = 0.5;
    Vec2 tooltip_position_offset;
    int drag_threshold = 10;
    double text_edit_idle_detect_sec = 3.0;
    int text_edit_undo_stack_max_size = 1024;
    int incremental_search_max_interval_msec = 2000;
    double button_shortcut_feedback_highlight_time = 0.2;
    std::string accessibility_support;
    bool screen_reader_active = false;
    bool operator==(const SettingsKey&) const = default;
};

struct PseudoKey {
    bool use_pseudolocalization = false;
    bool replace_with_accents = true;
    bool double_vowels = false;
    bool fake_bidi = false;
    bool override = false;
    double expansion_ratio = 0.0;
    std::string prefix;
    std::string suffix;
    bool skip_placeholders = true;
    bool operator==(const PseudoKey&) const = default;
};

struct L10nKey {
    std::string locale;
    std::string system_locale;
    std::vector<std::string> loaded_locales;
    std::vector<std::string> translations;
    std::string fallback;
    std::string test;
    PseudoKey pseudo;
    l10n::RootDirection root_direction = l10n::RootDirection::ApplicationLocale;
    bool force_rtl = false;
    bool operator==(const L10nKey&) const = default;
};

struct CanvasKey {
    entt::entity layer = entt::null;
    int order = 0;
    bool visible = true;
    Vec2 x;
    Vec2 y;
    Vec2 origin;
    bool operator==(const CanvasKey&) const = default;
};

struct AssetVersionKey {
    std::string path;
    std::string type;
    std::uint64_t version = 0;
    bool operator==(const AssetVersionKey&) const = default;
};

struct ControlMetaKey {
    entt::entity entity = entt::null;
    std::string id;
    std::size_t canvas = 0;
    bool video_shown = false;
    bool operator==(const ControlMetaKey&) const = default;
};

template <typename Component>
using ComponentList = std::vector<std::pair<entt::entity, Component>>;

struct LayoutKey {
    std::uintptr_t fonts_ptr = 0;
    std::uint64_t fonts_generation = 0;
    Vec2 viewport;
    SettingsKey settings;
    std::map<std::string, Vec2, std::less<>> targets;
    L10nKey l10n;
    std::vector<AssetVersionKey> assets;
    std::vector<CanvasKey> canvases;
    GuiLayoutKey gui;
    std::vector<ControlMetaKey> controls;
    std::vector<entt::entity> panels;
    std::vector<entt::entity> margin_boxes;
    std::vector<entt::entity> panel_boxes;
    ComponentList<world::Widget> widgets;
    ComponentList<world::Label> labels;
    ComponentList<world::ColorFill> color_fills;
    ComponentList<world::Picture> pictures;
    ComponentList<world::NineSlice> nine_slices;
    ComponentList<world::Video> videos;
    ComponentList<world::ProgressBar> progress_bars;
    ComponentList<world::Slider> sliders;
    ComponentList<world::ScrollBar> scroll_bars;
    ComponentList<world::Button> buttons;
    ComponentList<world::CheckBox> check_boxes;
    ComponentList<world::ToggleSwitch> toggle_switches;
    ComponentList<world::Dropdown> dropdowns;
    ComponentList<world::MenuButton> menu_buttons;
    ComponentList<world::ImageButton> image_buttons;
    ComponentList<world::TextField> text_fields;
    ComponentList<world::TextArea> text_areas;
    ComponentList<world::CodeEditor> code_editors;
    ComponentList<world::SyntaxColors> syntax_colors;
    ComponentList<world::StackBox> stack_boxes;
    ComponentList<world::GridBox> grid_boxes;
    ComponentList<world::CenterBox> center_boxes;
    ComponentList<world::FlowBox> flow_boxes;
    ComponentList<world::ScrollBox> scroll_boxes;
    ComponentList<world::PopupList> popup_lists;

    bool operator==(const LayoutKey&) const = default;
};

struct State {
    std::unique_ptr<text::Fonts> fonts;
    Settings settings;
    std::optional<LayoutKey> cached_key;
    std::shared_ptr<const Layout> cached_layout;
    std::uint64_t layout_rebuilds = 0;
};

template <typename Component>
void capture_component(const world::World& world, entt::entity entity,
                       ComponentList<Component>& out) {
    if (const auto* component = world.ecs().try_get<Component>(entity); component != nullptr) {
        out.emplace_back(entity, *component);
    }
}

LayoutKey make_layout_key(const world::World& world, const text::Fonts& fonts,
                          const Settings& settings, Vec2 viewport) {
    LayoutKey key;
    key.fonts_ptr = reinterpret_cast<std::uintptr_t>(&fonts);
    key.fonts_generation = fonts.generation();
    key.viewport = viewport;
    key.settings = {
        .viewport = settings.viewport,
        .theme = settings.theme,
        .allow_system_fallback = settings.allow_system_fallback,
        .tooltip_delay_sec = settings.tooltip_delay_sec,
        .tooltip_position_offset = settings.tooltip_position_offset,
        .drag_threshold = settings.drag_threshold,
        .text_edit_idle_detect_sec = settings.text_edit_idle_detect_sec,
        .text_edit_undo_stack_max_size = settings.text_edit_undo_stack_max_size,
        .incremental_search_max_interval_msec = settings.incremental_search_max_interval_msec,
        .button_shortcut_feedback_highlight_time = settings.button_shortcut_feedback_highlight_time,
        .accessibility_support = settings.accessibility_support,
        .screen_reader_active = settings.screen_reader_active,
    };
    if (const auto* targets = world.ecs().ctx().find<TargetSizes>(); targets != nullptr) {
        key.targets = targets->sizes;
    }
    const l10n::Settings ls = l10n::settings(world);
    key.l10n = {
        .locale = l10n::locale(world),
        .system_locale = l10n::system_locale(world),
        .loaded_locales = l10n::loaded_locales(world),
        .translations = ls.translations,
        .fallback = ls.fallback,
        .test = ls.test,
        .pseudo =
            {
                .use_pseudolocalization = ls.pseudolocalization.use_pseudolocalization,
                .replace_with_accents = ls.pseudolocalization.replace_with_accents,
                .double_vowels = ls.pseudolocalization.double_vowels,
                .fake_bidi = ls.pseudolocalization.fake_bidi,
                .override = ls.pseudolocalization.override,
                .expansion_ratio = ls.pseudolocalization.expansion_ratio,
                .prefix = ls.pseudolocalization.prefix,
                .suffix = ls.pseudolocalization.suffix,
                .skip_placeholders = ls.pseudolocalization.skip_placeholders,
            },
        .root_direction = ls.root_node_layout_direction,
        .force_rtl = ls.force_right_to_left_layout_direction,
    };
    for (const asset::Assets::Info& info : fonts.assets().list()) {
        key.assets.push_back({.path = info.path, .type = info.type, .version = info.version});
    }
    const world::Tree2D tree(world);
    const world::Canvases canvases = world::canvases(world, tree, viewport);
    key.canvases.reserve(canvases.all().size());
    for (const world::Canvas& canvas : canvases.all()) {
        key.canvases.push_back({.layer = canvas.layer,
                                .order = canvas.order,
                                .visible = canvas.visible,
                                .x = canvas.transform.x,
                                .y = canvas.transform.y,
                                .origin = canvas.transform.origin});
    }
    key.gui = gui_layout_key(world);
    std::vector<entt::entity> entities;
    for (const auto [entity] : world.ecs().storage<entt::entity>()->each()) {
        if (is_control(world, entity)) {
            entities.push_back(entity);
        }
    }
    std::ranges::sort(entities, [](entt::entity a, entt::entity b) {
        return entt::to_entity(a) < entt::to_entity(b);
    });
    key.controls.reserve(entities.size());
    for (const entt::entity entity : entities) {
        const std::string id(world.id_of(entity));
        const bool has_video = world.ecs().all_of<world::Video>(entity);
        key.controls.push_back(
            {.entity = entity,
             .id = id,
             .canvas = canvases.of(entity),
             .video_shown = has_video && video::shown(world, id).image != nullptr});
        if (world.ecs().all_of<world::Panel>(entity)) {
            key.panels.push_back(entity);
        }
        if (world.ecs().all_of<world::MarginBox>(entity)) {
            key.margin_boxes.push_back(entity);
        }
        if (world.ecs().all_of<world::PanelBox>(entity)) {
            key.panel_boxes.push_back(entity);
        }
        capture_component(world, entity, key.widgets);
        capture_component(world, entity, key.labels);
        capture_component(world, entity, key.color_fills);
        capture_component(world, entity, key.pictures);
        capture_component(world, entity, key.nine_slices);
        capture_component(world, entity, key.videos);
        capture_component(world, entity, key.progress_bars);
        capture_component(world, entity, key.sliders);
        capture_component(world, entity, key.scroll_bars);
        capture_component(world, entity, key.buttons);
        capture_component(world, entity, key.check_boxes);
        capture_component(world, entity, key.toggle_switches);
        capture_component(world, entity, key.dropdowns);
        capture_component(world, entity, key.menu_buttons);
        capture_component(world, entity, key.image_buttons);
        capture_component(world, entity, key.text_fields);
        capture_component(world, entity, key.text_areas);
        capture_component(world, entity, key.code_editors);
        capture_component(world, entity, key.syntax_colors);
        capture_component(world, entity, key.stack_boxes);
        capture_component(world, entity, key.grid_boxes);
        capture_component(world, entity, key.center_boxes);
        capture_component(world, entity, key.flow_boxes);
        capture_component(world, entity, key.scroll_boxes);
    }
    for (const auto [entity, popup] : world.ecs().view<world::PopupList>().each()) {
        key.popup_lists.emplace_back(entity, popup);
    }
    std::ranges::sort(key.popup_lists, [](const auto& a, const auto& b) {
        return entt::to_entity(a.first) < entt::to_entity(b.first);
    });
    return key;
}

const State* state_of(const world::World& world) {
    const auto* found = world.ecs().ctx().find<std::shared_ptr<State>>();
    return found != nullptr ? found->get() : nullptr;
}

State* mutable_state_of(const world::World& world) {
    const auto* found = world.ecs().ctx().find<std::shared_ptr<State>>();
    return found != nullptr ? found->get() : nullptr;
}

struct Known {
    ThemeItems items;
    std::string subject;
};

Known known_items(const std::vector<std::string_view>& classes) {
    Known known;
    for (std::size_t i = 0; i < classes.size(); ++i) {
        for (const ThemeItems* items : {&default_theme(classes[i]), &optional_items(classes[i])}) {
            known.items.colors.insert(items->colors.begin(), items->colors.end());
            known.items.constants.insert(items->constants.begin(), items->constants.end());
            known.items.fonts.insert(items->fonts.begin(), items->fonts.end());
            known.items.font_sizes.insert(items->font_sizes.begin(), items->font_sizes.end());
            known.items.icons.insert(items->icons.begin(), items->icons.end());
            known.items.styles.insert(items->styles.begin(), items->styles.end());
        }
        if (i > 0) {
            known.subject += i + 1 == classes.size() ? " and " : ", ";
        }
        known.subject += classes[i];
    }
    known.subject += classes.size() > 1 ? " have" : " has";
    return known;
}

template <typename Map>
void check_names(std::vector<Problem>& problems, const std::string& id, std::string_view field,
                 const Map& overrides, const Known& known_items, const auto& names_of) {
    const auto& known = names_of(known_items.items);
    std::vector<std::string_view> names;
    names.reserve(known.size());
    for (const auto& [name, value] : known) {
        names.emplace_back(name);
    }
    for (const auto& [name, value] : overrides) {
        if (known.contains(name)) {
            continue;
        }
        std::string message = known_items.subject + " no ";
        message += field.substr(std::string_view("theme_").size());
        message += " item \"" + name + "\"";
        if (const std::string_view hint = closest_match(name, names); !hint.empty()) {
            message += "; did you mean \"" + std::string(hint) + "\"?";
        } else if (names.empty()) {
            message += "; it has none";
        }
        problems.push_back(
            {.id = id,
             .path = "/components/Widget/" + std::string(field) + "/" + json::pointer_escape(name),
             .message = std::move(message)});
    }
}

void check_code_edits(const world::World& world, std::vector<Problem>& problems) {
    std::vector<std::pair<std::string, entt::entity>> found;
    for (const auto [entity] : world.ecs().storage<entt::entity>()->each()) {
        if (!world.id_of(entity).empty() &&
            world.ecs().any_of<world::CodeEditor, world::TextArea>(entity)) {
            found.emplace_back(world.id_of(entity), entity);
        }
    }
    std::ranges::sort(found);
    for (const auto& [id, entity] : found) {
        const auto* edit = world.ecs().try_get<world::TextArea>(entity);
        const auto* code = world.ecs().try_get<world::CodeEditor>(entity);
        if (edit == nullptr) {
            problems.push_back({.id = id,
                                .path = "/components/CodeEditor",
                                .message = "a CodeEditor makes the TextArea on its entity a code "
                                           "editor, and this one has none"});
            continue;
        }
        const int last = static_cast<int>(std::ranges::count(edit->text, '\n'));
        const auto past = [&](const std::string& path, int line) {
            if (line > last) {
                problems.push_back({.id = id,
                                    .path = path,
                                    .message = "line " + std::to_string(line) +
                                               " is past the text's last line, " +
                                               std::to_string(last)});
            }
        };
        if (code != nullptr) {
            for (const auto& [field, lines] :
                 {std::pair{"breakpointed_lines", &code->breakpointed_lines},
                  std::pair{"bookmarked_lines", &code->bookmarked_lines},
                  std::pair{"executing_lines", &code->executing_lines}}) {
                for (std::size_t i = 0; i < lines->size(); ++i) {
                    past("/components/CodeEditor/" + std::string(field) + "/" + std::to_string(i),
                         (*lines)[i]);
                }
            }
        }
        for (std::size_t g = 0; g < edit->gutters.size(); ++g) {
            const world::TextEditGutter& gutter = edit->gutters[g];
            const std::string at = "/components/TextArea/gutters/" + std::to_string(g);
            if (gutter.type != "string" && gutter.type != "icon") {
                std::string message =
                    R"(a gutter shows "string" or "icon", not ")" + gutter.type + "\"";
                const std::array<std::string_view, 2> types{"string", "icon"};
                if (const std::string_view hint = closest_match(gutter.type, types);
                    !hint.empty()) {
                    message += "; did you mean \"" + std::string(hint) + "\"?";
                }
                problems.push_back({.id = id, .path = at + "/type", .message = message});
            }
            if (gutter.width < 0) {
                problems.push_back({.id = id,
                                    .path = at + "/width",
                                    .message = "a gutter's width can't be less "
                                               "than 0"});
            }
            for (std::size_t i = 0; i < gutter.lines.size(); ++i) {
                const std::string entry = at + "/lines/" + std::to_string(i);
                if (gutter.lines[i].line < 0) {
                    problems.push_back(
                        {.id = id, .path = entry + "/line", .message = "lines count from 0"});
                }
                past(entry + "/line", gutter.lines[i].line);
            }
        }
    }
}

}

Transform Transform::operator*(const Transform& o) const {
    return {.a = (a * o.a) + (c * o.b),
            .b = (b * o.a) + (d * o.b),
            .c = (a * o.c) + (c * o.d),
            .d = (b * o.c) + (d * o.d),
            .tx = (a * o.tx) + (c * o.ty) + tx,
            .ty = (b * o.tx) + (d * o.ty) + ty};
}

void install(world::World& world, asset::Assets& assets, const Settings& settings) {
    if (auto* found = world.ecs().ctx().find<std::shared_ptr<State>>(); found != nullptr) {
        (*found)->settings = settings;
        (*found)->fonts->set_system_fallback(settings.allow_system_fallback);
        (*found)->cached_key.reset();
        (*found)->cached_layout.reset();
        return;
    }
    add_asset_types(assets);
    auto state = std::make_shared<State>();
    state->fonts = std::make_unique<text::Fonts>(assets);
    state->fonts->set_system_fallback(settings.allow_system_fallback);
    state->settings = settings;
    world.add_memory_source("text", [state](const world::World& /*world*/) {
        world::MemoryPart part{"text", 0, {}, {}};
        for (const text::AtlasPage& page : state->fonts->pages()) {
            part.bytes += page.pixels.capacity();
        }
        part.counts = {{"pages", state->fonts->pages().size()}};
        return part;
    });
    world.ecs().ctx().emplace<std::shared_ptr<State>>(std::move(state));
    install_gui(world);
}

void set_settings(world::World& world, const Settings& settings) {
    if (auto* found = world.ecs().ctx().find<std::shared_ptr<State>>(); found != nullptr) {
        (*found)->settings = settings;
        (*found)->fonts->set_system_fallback(settings.allow_system_fallback);
        (*found)->cached_key.reset();
        (*found)->cached_layout.reset();
    }
}

void set_viewport(world::World& world, Vec2 viewport) {
    if (auto* found = world.ecs().ctx().find<std::shared_ptr<State>>(); found != nullptr) {
        (*found)->settings.viewport = viewport;
        (*found)->cached_key.reset();
        (*found)->cached_layout.reset();
    }
}

void set_target_size(world::World& world, std::string_view name, Vec2 size) {
    auto& targets = world.ecs().ctx().contains<TargetSizes>()
                        ? world.ecs().ctx().get<TargetSizes>()
                        : world.ecs().ctx().emplace<TargetSizes>();
    if (size.x <= 0.0F || size.y <= 0.0F) {
        if (const auto found = targets.sizes.find(name); found != targets.sizes.end()) {
            targets.sizes.erase(found);
        }
        invalidate_layout(world);
        return;
    }
    if (const auto found = targets.sizes.find(name); found != targets.sizes.end()) {
        found->second = size;
    } else {
        targets.sizes.emplace(std::string(name), size);
    }
    invalidate_layout(world);
}

void invalidate_layout(const world::World& world) {
    if (State* state = mutable_state_of(world); state != nullptr) {
        state->cached_key.reset();
        state->cached_layout.reset();
    }
}

std::shared_ptr<const Layout> cached_layout(const world::World& world, text::Fonts& fonts,
                                            Vec2 viewport) {
    State* state = mutable_state_of(world);
    if (state == nullptr || state->fonts.get() != &fonts) {
        return std::make_shared<const Layout>(layout(world, fonts, viewport));
    }
    LayoutKey key = make_layout_key(world, fonts, state->settings, viewport);
    if (state->cached_layout != nullptr && state->cached_key && *state->cached_key == key) {
        return state->cached_layout;
    }
    Layout built = layout(world, fonts, viewport);
    ++state->layout_rebuilds;
    key.fonts_generation = fonts.generation();
    key.assets.clear();
    for (const asset::Assets::Info& info : fonts.assets().list()) {
        key.assets.push_back({.path = info.path, .type = info.type, .version = info.version});
    }
    state->cached_key = std::move(key);
    state->cached_layout = std::make_shared<const Layout>(std::move(built));
    return state->cached_layout;
}

std::uint64_t layout_rebuilds(const world::World& world) {
    const State* state = state_of(world);
    return state != nullptr ? state->layout_rebuilds : 0;
}

std::optional<Vec2> target_size(const world::World& world, std::string_view name) {
    const auto* targets = world.ecs().ctx().find<TargetSizes>();
    if (targets == nullptr) {
        return std::nullopt;
    }
    const auto found = targets->sizes.find(name);
    return found != targets->sizes.end() ? std::optional<Vec2>(found->second) : std::nullopt;
}

Settings settings(const world::World& world) {
    const State* state = state_of(world);
    return state != nullptr ? state->settings : Settings{};
}

void read_settings(const json::Value& gui, Settings& settings) {
    if (!gui.is_object()) {
        return;
    }
    if (const json::Value* theme = gui.find("theme"); theme != nullptr && theme->is_string()) {
        settings.theme = theme->as_string();
    }
    if (const json::Value* system = gui.find("system_font_fallback");
        system != nullptr && system->is_bool()) {
        settings.allow_system_fallback = system->as_bool();
    }
    if (const json::Value* delay = gui.find("tooltip_delay_seconds");
        delay != nullptr && delay->is_number()) {
        settings.tooltip_delay_sec = delay->as_double();
    }
    if (const json::Value* offset = gui.find("tooltip_offset");
        offset != nullptr && offset->is_array() && offset->size() == 2 &&
        offset->as_array()[0].is_number() && offset->as_array()[1].is_number()) {
        settings.tooltip_position_offset = {static_cast<float>(offset->as_array()[0].as_double()),
                                            static_cast<float>(offset->as_array()[1].as_double())};
    }
    if (const json::Value* threshold = gui.find("drag_threshold");
        threshold != nullptr && threshold->is_number()) {
        settings.drag_threshold = threshold->is_int() ? static_cast<int>(threshold->as_int())
                                                      : static_cast<int>(threshold->as_double());
    }
    const auto number = [&](std::string_view name, double low, auto& field) {
        if (const json::Value* value = gui.find(name);
            value != nullptr && value->is_number() && value->as_double() >= low) {
            field = static_cast<std::remove_reference_t<decltype(field)>>(value->as_double());
        }
    };
    number("text_edit_merge_seconds", 0.0, settings.text_edit_idle_detect_sec);
    number("text_edit_undo_limit", 1.0, settings.text_edit_undo_stack_max_size);
    number("type_search_ms", 0.0, settings.incremental_search_max_interval_msec);
    number("shortcut_flash_seconds", 0.0, settings.button_shortcut_feedback_highlight_time);
    if (const json::Value* support = gui.find("accessibility_support");
        support != nullptr && support->is_string()) {
        settings.accessibility_support = support->as_string();
    }
}

text::Fonts* fonts(const world::World& world) {
    const State* state = state_of(world);
    return state != nullptr ? state->fonts.get() : nullptr;
}

bool is_control(const world::World& world, entt::entity entity) {
    return world.valid(entity) &&
           (world.ecs()
                .any_of<world::Widget, world::Label, world::ColorFill, world::Panel, world::Picture,
                        world::NineSlice, world::ProgressBar, world::Video>(entity) ||
            world.ecs()
                .any_of<world::Button, world::CheckBox, world::ToggleSwitch, world::Dropdown,
                        world::MenuButton, world::ImageButton, world::TextField, world::TextArea,
                        world::Slider, world::ScrollBar>(entity) ||
            world.ecs()
                .any_of<world::StackBox, world::GridBox, world::MarginBox, world::CenterBox,
                        world::FlowBox, world::PanelBox, world::ScrollBox>(entity));
}

std::vector<std::string_view> control_classes(const world::World& world, entt::entity entity) {
    std::vector<std::string_view> classes;
    const auto& ecs = world.ecs();
    if (ecs.all_of<world::Button>(entity)) {
        classes.emplace_back("Button");
    }
    if (ecs.all_of<world::CheckBox>(entity)) {
        classes.emplace_back("CheckBox");
    }
    if (ecs.all_of<world::ToggleSwitch>(entity)) {
        classes.emplace_back("ToggleSwitch");
    }
    if (ecs.all_of<world::Dropdown>(entity)) {
        classes.emplace_back("Dropdown");
    }
    if (ecs.all_of<world::MenuButton>(entity)) {
        classes.emplace_back("MenuButton");
    }
    if (ecs.all_of<world::ImageButton>(entity)) {
        classes.emplace_back("ImageButton");
    }
    if (ecs.all_of<world::TextField>(entity)) {
        classes.emplace_back("TextField");
    }
    if (ecs.all_of<world::TextArea, world::CodeEditor>(entity)) {
        classes.emplace_back("CodeEditor");
    }
    if (ecs.all_of<world::TextArea>(entity)) {
        classes.emplace_back("TextArea");
    }
    if (ecs.all_of<world::Label>(entity)) {
        classes.emplace_back("Label");
    }
    if (ecs.all_of<world::ColorFill>(entity)) {
        classes.emplace_back("ColorFill");
    }
    if (ecs.all_of<world::Panel>(entity)) {
        classes.emplace_back("Panel");
    }
    if (ecs.all_of<world::Picture>(entity)) {
        classes.emplace_back("Picture");
    }
    if (ecs.all_of<world::NineSlice>(entity)) {
        classes.emplace_back("NineSlice");
    }
    if (ecs.all_of<world::Video>(entity)) {
        classes.emplace_back("Video");
    }
    if (ecs.all_of<world::ProgressBar>(entity)) {
        classes.emplace_back("ProgressBar");
    }
    if (const auto* slider = ecs.try_get<world::Slider>(entity); slider != nullptr) {
        classes.emplace_back(slider->vertical ? "VSlider" : "HSlider");
    }
    if (const auto* bar = ecs.try_get<world::ScrollBar>(entity); bar != nullptr) {
        classes.emplace_back(bar->vertical ? "VScrollBar" : "HScrollBar");
    }
    if (const auto* box = ecs.try_get<world::StackBox>(entity); box != nullptr) {
        classes.emplace_back(box->vertical ? "VBoxContainer" : "HBoxContainer");
    }
    if (ecs.all_of<world::GridBox>(entity)) {
        classes.emplace_back("GridBox");
    }
    if (ecs.all_of<world::MarginBox>(entity)) {
        classes.emplace_back("MarginBox");
    }
    if (ecs.all_of<world::CenterBox>(entity)) {
        classes.emplace_back("CenterBox");
    }
    if (const auto* flow = ecs.try_get<world::FlowBox>(entity); flow != nullptr) {
        classes.emplace_back(flow->vertical ? "VFlowContainer" : "HFlowContainer");
    }
    if (ecs.all_of<world::PanelBox>(entity)) {
        classes.emplace_back("PanelBox");
    }
    if (ecs.all_of<world::ScrollBox>(entity)) {
        classes.emplace_back("ScrollBox");
    }
    if (classes.empty()) {
        classes.emplace_back("Widget");
    }
    return classes;
}

std::string_view mouse_filter_name(const world::World& world, entt::entity entity) {
    const auto* control = world.ecs().try_get<world::Widget>(entity);
    if (control != nullptr && !control->pointer_mode.empty()) {
        if (control->pointer_mode == "ignore" || control->pointer_mode == "pass") {
            return control->pointer_mode;
        }
        return "stop";
    }
    const std::string_view type = control_classes(world, entity).front();
    if (type == "Label" || type == "NineSlice") {
        return "ignore";
    }
    if (type == "Picture" ||
        (type.ends_with("Container") ||
         (type.ends_with("Box") && type != "PanelBox" && type != "CheckBox"))) {
        return "pass";
    }
    return "stop";
}

std::string_view focus_mode_name(const world::World& world, entt::entity entity) {
    const auto* control = world.ecs().try_get<world::Widget>(entity);
    const std::string_view mode = control != nullptr ? control->focus_mode : std::string_view();
    if (mode == "all" || mode == "click" || mode == "none" || mode == "accessibility") {
        return mode;
    }
    if (world.ecs().any_of<world::MenuButton, world::ScrollBar>(entity)) {
        return "accessibility";
    }
    return button_of(world, entity) != nullptr ||
                   world.ecs()
                       .any_of<world::ImageButton, world::TextField, world::TextArea,
                               world::Slider>(entity)
               ? "all"
               : "none";
}

bool accessibility_enabled(const world::World& world) {
    const Settings now = settings(world);
    return now.accessibility_support == "always" ||
           (now.accessibility_support == "auto" && now.screen_reader_active);
}

const world::Button* button_of(const world::World& world, entt::entity entity) {
    return button_of(const_cast<world::World&>(world), entity);
}

world::Button* button_of(world::World& world, entt::entity entity) {
    if (!world.valid(entity)) {
        return nullptr;
    }
    auto& ecs = world.ecs();
    if (auto* button = ecs.try_get<world::Button>(entity); button != nullptr) {
        return button;
    }
    if (auto* box = ecs.try_get<world::CheckBox>(entity); box != nullptr) {
        return box;
    }
    if (auto* check = ecs.try_get<world::ToggleSwitch>(entity); check != nullptr) {
        return check;
    }
    if (auto* option = ecs.try_get<world::Dropdown>(entity); option != nullptr) {
        return option;
    }
    return ecs.try_get<world::MenuButton>(entity);
}

std::string_view button_type(const world::World& world, entt::entity entity) {
    if (!world.valid(entity)) {
        return "";
    }
    const auto& ecs = world.ecs();
    if (ecs.all_of<world::Button>(entity)) {
        return "Button";
    }
    if (ecs.all_of<world::CheckBox>(entity)) {
        return "CheckBox";
    }
    if (ecs.all_of<world::ToggleSwitch>(entity)) {
        return "ToggleSwitch";
    }
    if (ecs.all_of<world::Dropdown>(entity)) {
        return "Dropdown";
    }
    return ecs.all_of<world::MenuButton>(entity) ? "MenuButton" : "";
}

std::vector<world::PopupMenuItem> popup_items(const world::World& world, entt::entity owner) {
    if (!world.valid(owner)) {
        return {};
    }
    const auto& ecs = world.ecs();
    if (const auto* popup = ecs.try_get<world::PopupList>(owner); popup != nullptr) {
        return popup->items;
    }
    if (const auto* menu = ecs.try_get<world::MenuButton>(owner); menu != nullptr) {
        return menu->items;
    }
    std::vector<world::PopupMenuItem> items;
    if (const auto* option = ecs.try_get<world::Dropdown>(owner); option != nullptr) {
        items.reserve(option->items.size());
        for (std::size_t i = 0; i < option->items.size(); ++i) {
            const world::OptionButtonItem& each = option->items[i];
            world::PopupMenuItem& item = items.emplace_back();
            item.text = each.text;
            item.icon = each.icon;
            item.tooltip = each.tooltip;
            item.checkable = "radio";
            item.checked = std::cmp_equal(option->selected, i);
            item.id = each.id;
            item.disabled = each.disabled;
            item.separator = each.separator;
            item.auto_translate_mode = each.auto_translate_mode;
        }
    }
    return items;
}

int item_id(const world::PopupMenuItem& item, std::size_t index) {
    return item.id >= 0 ? item.id : static_cast<int>(index);
}

namespace {

template <typename T>
Range range_from(const T& source) {
    Range range{.min = source.min_value,
                .max = std::max(source.max_value, source.min_value),
                .step = source.step,
                .page = 0.0,
                .value = 0.0,
                .rounded = source.rounded,
                .allow_greater = source.allow_greater,
                .allow_lesser = source.allow_lesser};
    range.page = std::clamp(source.page, 0.0, range.max - range.min);
    range.value = range_value(range, source.value);
    return range;
}

}

Range range_of(const world::Slider& slider) {
    return range_from(slider);
}

Range range_of(const world::ScrollBar& bar) {
    return range_from(bar);
}

double range_value(const Range& range, double value) {
    if (std::isnan(value)) {
        return value;
    }
    if (range.step > 0.0) {
        const double from = std::abs(range.min) > range.step * 1e14 ? 0.0 : range.min;
        const double steps = std::floor(((value - from) / range.step) + 0.5);
        const double per = std::round(1.0 / range.step);
        if (range.step < 1.0 && per > 0.0 && std::abs((per * range.step) - 1.0) < 1e-12) {
            value = ((from * per) + steps) / per;
        } else {
            value = (steps * range.step) + from;
        }
    }
    if (range.rounded) {
        value = std::round(value);
    }
    if (!range.allow_greater && value > range.max - range.page) {
        value = range.max - range.page;
    }
    if (!range.allow_lesser && value < range.min) {
        value = range.min;
    }
    return value;
}

double range_ratio(const Range& range) {
    const double tolerance = std::max(0.00001 * std::abs(range.max), 0.00001);
    if (range.max == range.min || std::abs(range.max - range.min) < tolerance) {
        return 1.0;
    }
    const double value = std::clamp(range.value, range.min, range.max);
    return std::clamp((value - range.min) / (range.max - range.min), 0.0, 1.0);
}

double range_from_ratio(const Range& range, double ratio) {
    const double percent = (range.max - range.min) * ratio;
    double value = percent + range.min;
    if (range.step > 0.0) {
        value = (std::round(percent / range.step) * range.step) + range.min;
    }
    return std::clamp(value, range.min, range.max);
}

std::string_view control_class(const world::World& world, entt::entity entity) {
    return control_classes(world, entity).front();
}

const Placed* Layout::find(entt::entity entity) const {
    const auto found = index.find(entity);
    return found != index.end() ? &controls[found->second] : nullptr;
}

const LabelText* Layout::label(entt::entity entity) const {
    const auto found = labels.find(entity);
    return found != labels.end() ? &found->second : nullptr;
}

std::vector<Problem> check(const world::World& world, text::Fonts& fonts) {
    std::vector<Problem> problems = layout(world, fonts, settings(world).viewport).problems;
    std::map<std::string, std::string, std::less<>> font_errors;
    std::map<std::string, std::string, std::less<>> texture_errors;
    const auto cached = [](auto& cache, const std::string& key,
                           const auto& load) -> const std::string& {
        auto it = cache.find(key);
        if (it == cache.end()) {
            auto loaded = load(key);
            it = cache.emplace(key, loaded ? "" : loaded.error().message).first;
        }
        return it->second;
    };
    const auto load_texture = [&fonts](const std::string& path) {
        return fonts.assets().load<render::Image>(path);
    };
    const auto load_font = [&fonts](const std::string& path) {
        return fonts.metrics(path, text::kDefaultFontSize);
    };
    std::vector<std::pair<std::string, entt::entity>> entities;
    for (const auto [entity] : world.ecs().storage<entt::entity>()->each()) {
        if (is_control(world, entity) && !world.id_of(entity).empty()) {
            entities.emplace_back(world.id_of(entity), entity);
        }
    }
    std::ranges::sort(entities);
    check_buttons(world, problems);
    std::vector<std::pair<std::string, entt::entity>> highlighters;
    for (const auto [entity, highlighter] : world.ecs().view<world::SyntaxColors>().each()) {
        if (!world.id_of(entity).empty()) {
            highlighters.emplace_back(world.id_of(entity), entity);
        }
    }
    std::ranges::sort(highlighters);
    for (const auto& [id, entity] : highlighters) {
        const auto& highlighter = world.ecs().get<world::SyntaxColors>(entity);
        if (!world.ecs().all_of<world::TextArea>(entity)) {
            problems.push_back({.id = id,
                                .path = "/components/SyntaxColors",
                                .message = "a SyntaxColors colors the TextArea on its entity, "
                                           "and this one has none"});
        }
        for (const auto& [key, color] : highlighter.color_regions) {
            if (std::string error = color_region_error(highlighter, key); !error.empty()) {
                problems.push_back(
                    {.id = id,
                     .path = "/components/SyntaxColors/color_regions/" + json::pointer_escape(key),
                     .message = std::move(error)});
            }
        }
    }
    check_code_edits(world, problems);
    for (const auto& [id, entity] : entities) {
        const auto& ecs = world.ecs();
        const std::array<std::pair<std::string_view, bool>, 7> containers{{
            {"StackBox", ecs.all_of<world::StackBox>(entity)},
            {"GridBox", ecs.all_of<world::GridBox>(entity)},
            {"MarginBox", ecs.all_of<world::MarginBox>(entity)},
            {"CenterBox", ecs.all_of<world::CenterBox>(entity)},
            {"FlowBox", ecs.all_of<world::FlowBox>(entity)},
            {"PanelBox", ecs.all_of<world::PanelBox>(entity)},
            {"ScrollBox", ecs.all_of<world::ScrollBox>(entity)},
        }};
        std::string_view first;
        for (const auto& [type, has] : containers) {
            if (!has) {
                continue;
            }
            if (first.empty()) {
                first = type;
                continue;
            }
            problems.push_back({.id = id,
                                .path = "/components/" + std::string(type),
                                .message = "an entity has one container; its " +
                                           std::string(first) + " places its children"});
        }

        const auto check_language = [&](std::string_view type, const std::string& language) {
            if (!language.empty() && !text::is_language_code(language)) {
                problems.push_back({.id = id,
                                    .path = "/components/" + std::string(type) + "/language",
                                    .message = "\"" + language +
                                               "\" isn't a BCP 47 language tag, such as \"ar\" "
                                               "or \"zh-Hant\""});
            }
        };
        if (const auto* label = ecs.try_get<world::Label>(entity); label != nullptr) {
            check_language("Label", label->language);
        }
        if (const world::Button* button = button_of(world, entity); button != nullptr) {
            check_language(button_type(world, entity), button->language);
        }
        if (const auto* edit = ecs.try_get<world::TextField>(entity); edit != nullptr) {
            check_language("TextField", edit->language);
            if (to_utf32(edit->secret_character).size() > 1) {
                problems.push_back({.id = id,
                                    .path = "/components/TextField/secret_character",
                                    .message = "a secret character is one character; the "
                                               "others are left out"});
            }
            if (ecs.any_of<world::Label, world::ImageButton>(entity) ||
                button_of(world, entity) != nullptr) {
                problems.push_back(
                    {.id = id,
                     .path = "/components/TextField",
                     .message = "a TextField draws its own text and takes its own input; put the "
                                "Label or button in another control"});
            }
        }
        if (const auto* edit = ecs.try_get<world::TextArea>(entity); edit != nullptr) {
            check_language("TextArea", edit->language);
            if (ecs.any_of<world::Label, world::ImageButton, world::TextField>(entity) ||
                button_of(world, entity) != nullptr) {
                problems.push_back(
                    {.id = id,
                     .path = "/components/TextArea",
                     .message = "a TextArea draws its own text and takes its own input; put the "
                                "Label, button or TextField in another control"});
            }
        }

        const auto* control = ecs.try_get<world::Widget>(entity);
        if (control == nullptr) {
            continue;
        }
        const Known known = known_items(control_classes(world, entity));
        check_names(problems, id, "theme_colors", control->theme_colors, known,
                    [](const ThemeItems& t) -> const auto& { return t.colors; });
        check_names(problems, id, "theme_constants", control->theme_constants, known,
                    [](const ThemeItems& t) -> const auto& { return t.constants; });
        check_names(problems, id, "theme_fonts", control->theme_fonts, known,
                    [](const ThemeItems& t) -> const auto& { return t.fonts; });
        check_names(problems, id, "theme_font_sizes", control->theme_font_sizes, known,
                    [](const ThemeItems& t) -> const auto& { return t.font_sizes; });
        check_names(problems, id, "theme_icons", control->theme_icons, known,
                    [](const ThemeItems& t) -> const auto& { return t.icons; });
        check_names(problems, id, "theme_styles", control->theme_styles, known,
                    [](const ThemeItems& t) -> const auto& { return t.styles; });
        for (const auto& [name, path] : control->theme_icons) {
            const std::string at = "/components/Widget/theme_icons/" + json::pointer_escape(name);
            if (std::string error = icon_path_error(path); !error.empty()) {
                problems.push_back({.id = id, .path = at, .message = std::move(error)});
                continue;
            }
            if (path.empty() || builtin_icon(path) != nullptr) {
                continue;
            }
            const std::string& error = cached(texture_errors, path, load_texture);
            if (!error.empty()) {
                problems.push_back({.id = id, .path = at, .message = error});
            }
        }
        for (const auto& [name, path] : control->theme_fonts) {
            const std::string& error = cached(font_errors, path, load_font);
            if (!error.empty()) {
                problems.push_back(
                    {.id = id,
                     .path = "/components/Widget/theme_fonts/" + json::pointer_escape(name),
                     .message = error});
            }
        }
        for (const auto& [name, doc] : control->theme_styles) {
            const std::string at = "/components/Widget/theme_styles/" + json::pointer_escape(name);
            const std::vector<json::ValidationError> errors = validate_style_box(doc);
            for (const json::ValidationError& error : errors) {
                problems.push_back({.id = id, .path = at + error.path, .message = error.message});
            }
            if (!errors.empty()) {
                continue;
            }
            const auto style = parse_style_box(doc);
            if (!style || style.value().type != StyleBox::Type::Texture) {
                continue;
            }
            const std::string& texture = style.value().texture;
            const std::string& error = cached(texture_errors, texture, load_texture);
            if (!error.empty()) {
                problems.push_back({.id = id, .path = at + "/texture", .message = error});
            }
        }
    }
    return problems;
}

std::vector<json::ValidationError> check_scene(const world::ComponentRegistry& components,
                                               const json::Value& scene,
                                               const world::FileReader& reader) {
    std::vector<json::ValidationError> errors;
    asset::Assets assets(asset::FileSource{
        .read = [&](std::string_view path) -> Result<std::string> {
            if (!reader) {
                return make_error(ErrorCode::NotFound, "no files to read");
            }
            return reader(path);
        },
        .stamp = [](std::string_view /*path*/) { return std::optional<asset::FileStamp>(); },
    });
    world::World world(components);
    world.set_file_reader(reader);
    if (!world::load_scene(world, scene)) {
        return errors;
    }
    Settings project;
    const auto project_file =
        reader ? reader("project.json") : Result<std::string>(make_error(ErrorCode::NotFound, ""));
    auto parsed = project_file ? json::parse(project_file.value())
                               : Result<json::Value>(project_file.error());
    if (parsed && parsed.value().is_object()) {
        world::upgrade_settings(parsed.value());
        const json::Value& doc = parsed.value();
        const json::Value* window = doc.find("window");
        const json::Value* width =
            window != nullptr && window->is_object() ? window->find("width") : nullptr;
        const json::Value* height =
            window != nullptr && window->is_object() ? window->find("height") : nullptr;
        if (width != nullptr && height != nullptr && width->is_number() && height->is_number() &&
            width->as_double() > 0.0 && height->as_double() > 0.0) {
            project.viewport = {static_cast<float>(width->as_double()),
                                static_cast<float>(height->as_double())};
        }
        if (const json::Value* gui = doc.find("ui"); gui != nullptr) {
            read_settings(*gui, project);
        }
    }
    install(world, assets, project);
    input::Map actions = input::Map::with_defaults();
    if (const json::Value* map =
            parsed && parsed.value().is_object() ? parsed.value().find("input") : nullptr;
        map != nullptr && input::validate_map(*map).empty()) {
        if (auto read = input::parse_map(*map); read) {
            actions = std::move(read).value();
        }
    }
    input::install(world, std::move(actions));
    for (Problem& problem : check(world, *fonts(world))) {
        errors.push_back({"/entities/" + json::pointer_escape(problem.id) + problem.path,
                          std::move(problem.message)});
    }
    return errors;
}

}
