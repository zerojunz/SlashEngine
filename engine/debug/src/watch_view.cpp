#include "slash/debug/watch_view.hpp"

#include "slash/core/assert.hpp"
#include "slash/navigation/navigation.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/components.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace slash::debug {
namespace {

// The bar along the top: the session and what the agent did last. Its controls take no input.
constexpr std::string_view kBar = R"({
  "format": 1,
  "entities": {
    "bar": {"components": {
      "Widget": {"children": ["status"], "anchor_right": 1, "pointer_mode": "ignore",
                  "theme_styles": {"panel": {"background_color": [0.06, 0.07, 0.09, 0.85],
                                                      "content_margin": 6}}},
      "PanelBox": {}}},
    "status": {"components": {
      "Widget": {"pointer_mode": "ignore"},
      "Label": {"overflow": "trim_ellipsis"}}}
  }
})";

// Outlines' colors: made, then changed.
constexpr Vec4 kAddedColor{0.30F, 0.85F, 0.45F, 1.0F};
constexpr Vec4 kChangedColor{1.0F, 0.72F, 0.20F, 1.0F};
// Pixels an outline keeps round what it outlines.
constexpr float kMargin = 3.0F;
// Touches kept, newest last; older ones fade out early.
constexpr std::size_t kMaxTouches = 64;

json::Value outline_style(Vec4 color) {
    json::Value style;
    style["fill_center"] = false;
    style["border_width"] = 2;
    style["border_color"] = json::Array{color.x, color.y, color.z, color.w};
    return style;
}

json::Value name_style(Vec4 color) {
    json::Value style;
    style["background_color"] =
        json::Array{color.x * 0.35F, color.y * 0.35F, color.z * 0.35F, 0.9F};
    style["content_margin"] = 2;
    return style;
}

} // namespace

WatchView::WatchView(asset::Assets& assets) : world_(components_) {
    world::register_builtin_components(components_);
    // The bar's text is ASCII and IDs, in the engine's own font.
    ui::Settings settings;
    settings.allow_system_fallback = false;
    ui::install(world_, assets, settings);
    auto bar = json::parse(kBar);
    SLASH_ASSERT(bar.ok(), "the watch view's bar parses");
    const auto loaded = world::load_scene(world_, bar.value());
    SLASH_ASSERT(loaded.ok(), "the watch view's bar loads");
}

WatchView::~WatchView() = default;

void WatchView::touch(std::string_view id, bool added, double seconds) {
    if (id.empty()) {
        return;
    }
    // An entity touched again moves to the end, colored by the latest touch.
    if (const auto it = std::ranges::find(touches_, id, &Touch::id); it != touches_.end()) {
        touches_.erase(it);
    }
    touches_.push_back({std::string(id), added, seconds});
    if (touches_.size() > kMaxTouches) {
        touches_.erase(touches_.begin());
    }
}

void WatchView::touch(const json::Value& line, double seconds) {
    const json::Value* changes = line.find("changes");
    if (changes == nullptr || !changes->is_object()) {
        return;
    }
    if (const json::Value* added = changes->find("added"); added != nullptr && added->is_array()) {
        for (const json::Value& id : added->as_array()) {
            if (id.is_string()) {
                touch(id.as_string(), true, seconds);
            }
        }
    }
    if (const json::Value* changed = changes->find("changed");
        changed != nullptr && changed->is_object()) {
        for (const auto& [id, unused] : changed->as_object()) {
            touch(id, false, seconds);
        }
    }
    if (const json::Value* removed = changes->find("removed");
        removed != nullptr && removed->is_array()) {
        for (const json::Value& id : removed->as_array()) {
            if (id.is_string()) {
                std::erase_if(touches_, [&](const Touch& t) { return t.id == id.as_string(); });
            }
        }
    }
}

void WatchView::set_status(std::string text) {
    status_ = std::move(text);
}

void WatchView::update(const world::World& watched, asset::Assets& assets,
                       const canvas::FrameContents& contents, Vec2 viewport, double seconds,
                       bool world_changed) {
    std::erase_if(touches_, [&](const Touch& t) {
        return seconds - t.seconds >= kOutlineHold + kOutlineFade;
    });
    outlines_.clear();
    placement_.update(watched, assets, contents, viewport, world_changed);
    for (const Touch& t : touches_) {
        const entt::entity entity = watched.find(t.id);
        if (entity == entt::null) {
            continue;
        }
        const std::optional<ScreenRect> shown = placement_.rect(entity);
        if (!shown) {
            continue;
        }
        const ScreenRect& rect = *shown;
        const double age = seconds - t.seconds;
        const double alpha =
            age <= kOutlineHold ? 1.0 : 1.0 - ((age - kOutlineHold) / kOutlineFade);
        outlines_.push_back({.id = t.id,
                             .added = t.added,
                             .x = rect.min_x - kMargin,
                             .y = rect.min_y - kMargin,
                             .width = rect.max_x - rect.min_x + (2 * kMargin),
                             .height = rect.max_y - rect.min_y + (2 * kMargin),
                             .alpha = static_cast<float>(std::clamp(alpha, 0.0, 1.0))});
    }
    lay_out(viewport);
}

void WatchView::lay_out(Vec2 viewport) {
    ui::set_viewport(world_, viewport);
    entt::registry& registry = world_.ecs();
    const entt::entity status = world_.find("status");
    registry.get<world::Label>(status).text = status_;
    registry.get<world::Widget>(world_.find("bar")).visible = !status_.empty();

    // A box and a name tag per outline, made as more are needed and hidden when unused.
    while (shown_ < outlines_.size()) {
        const std::string box_id = "outline_" + std::to_string(shown_);
        const std::string name_id = box_id + "_name";
        const entt::entity box = world_.create(box_id).value();
        const entt::entity name = world_.create(name_id).value();
        world::Widget box_control;
        box_control.pointer_mode = "ignore";
        registry.emplace<world::Widget>(box, box_control);
        registry.emplace<world::Panel>(box);
        world::Widget name_control;
        name_control.pointer_mode = "ignore";
        registry.emplace<world::Widget>(name, name_control);
        registry.emplace<world::Label>(name);
        ++shown_;
    }
    for (std::size_t i = 0; i < shown_; ++i) {
        const std::string box_id = "outline_" + std::to_string(i);
        world::Widget& box = registry.get<world::Widget>(world_.find(box_id));
        const entt::entity name_entity = world_.find(box_id + "_name");
        world::Widget& name = registry.get<world::Widget>(name_entity);
        if (i >= outlines_.size()) {
            box.visible = false;
            name.visible = false;
            continue;
        }
        const Outline& outline = outlines_[i];
        const Vec4 color = outline.added ? kAddedColor : kChangedColor;
        box.visible = true;
        box.offset_left = outline.x;
        box.offset_top = outline.y;
        box.offset_right = outline.x + outline.width;
        box.offset_bottom = outline.y + outline.height;
        box.tint = {1.0F, 1.0F, 1.0F, outline.alpha};
        box.theme_styles["panel"] = outline_style(color);
        // The name sits on the box's top edge, inside the window.
        name.visible = true;
        name.offset_left = std::max(outline.x, 0.0F);
        name.offset_top = std::max(outline.y - 18.0F, 0.0F);
        name.offset_right = name.offset_left;
        name.offset_bottom = name.offset_top;
        name.tint = {1.0F, 1.0F, 1.0F, outline.alpha};
        name.theme_styles["normal"] = name_style(color);
        name.theme_font_sizes["font_size"] = 12;
        registry.get<world::Label>(name_entity).text = outline.id;
    }
}

} // namespace slash::debug
