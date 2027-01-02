#include "slash/asset/assets.hpp"
#include "slash/ui/rich_text.hpp"
#include "slash/ui/scaling.hpp"
#include "slash/ui/ui.hpp"
#include "slash/ui/virtual_views.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <set>
#include <string>

namespace {

using namespace slash;
using namespace slash::ui;

TEST_CASE("RichTextLabel parses BBCode styles, inline icons, links, escapes, and malformed tags") {
    const RichTextDocument doc = parse_rich_text(
        "Hello [b]bold [i]italic[/i][/b] [color=#ff8000]orange[/color] "
        "[size=24][url=quest:42]Accept[/url][/size] [img=20x16]icons/star.png[/img] "
        "\\[raw\\] [unknown]x[/unknown] [b]unclosed");

    CHECK(doc.plain_text.find("Hello bold italic orange Accept") == 0U);
    CHECK(doc.plain_text.find("[raw]") != std::string::npos);
    CHECK(doc.plain_text.find("[unknown]x[/unknown]") != std::string::npos);
    CHECK(doc.plain_text.find("unclosed") != std::string::npos);

    bool saw_bold_italic = false;
    bool saw_orange = false;
    bool saw_link = false;
    bool saw_image = false;
    for (const RichTextRun& run : doc.runs) {
        if (run.kind == RichTextRun::Kind::Text && run.text == "italic" && run.style.bold &&
            run.style.italic) {
            saw_bold_italic = true;
        }
        if (run.kind == RichTextRun::Kind::Text && run.text == "orange" &&
            run.style.color.x == doctest::Approx(1.0F) &&
            run.style.color.y == doctest::Approx(128.0F / 255.0F) &&
            run.style.color.z == doctest::Approx(0.0F)) {
            saw_orange = true;
        }
        if (run.kind == RichTextRun::Kind::Text && run.text == "Accept" &&
            run.style.font_size == 24 && run.style.url == "quest:42") {
            saw_link = true;
        }
        if (run.kind == RichTextRun::Kind::Image && run.image_path == "icons/star.png" &&
            run.image_size.x == doctest::Approx(20.0F) &&
            run.image_size.y == doctest::Approx(16.0F)) {
            saw_image = true;
        }
    }
    CHECK(saw_bold_italic);
    CHECK(saw_orange);
    CHECK(saw_link);
    CHECK(saw_image);

    const RichTextDocument multi_img =
        parse_rich_text("A [img=icons/a.png] mid [IMG=12x12]icons/b.png[/IMG] [img=20x20]unclosed");
    std::vector<std::string> img_paths;
    for (const RichTextRun& run : multi_img.runs) {
        if (run.kind == RichTextRun::Kind::Image) {
            img_paths.push_back(run.image_path);
        }
    }
    REQUIRE(img_paths.size() == 2U);
    CHECK(img_paths[0] == "icons/a.png");
    CHECK(img_paths[1] == "icons/b.png");
    CHECK(multi_img.plain_text.find("[img=20x20]unclosed") != std::string::npos);
}

TEST_CASE("RichTextLabel lays out wrapped lines, preserves hard-newline indentation, and "
          "hit-tests links") {
    const RichTextDocument doc = parse_rich_text(
        "Click [url=docs/start]here[/url] to begin\n  Second line [img=icons/ok.png] done");
    RichTextLayoutOptions opts;
    opts.max_width = 240.0F;
    opts.default_image_size = 18.0F;
    const RichTextLayout laid = layout_rich_text(doc, opts, nullptr);

    REQUIRE(laid.lines.size() >= 2U);
    const RichTextLine& line2 = laid.lines[1];
    REQUIRE(line2.span_count >= 1U);
    CHECK(laid.spans[line2.first_span].text.starts_with("  Second"));
    REQUIRE(laid.links.size() == 1U);
    CHECK(laid.links[0].url == "docs/start");
    const Vec4 r = laid.links[0].rect;
    CHECK(r.z > 0.0F);
    CHECK(r.w > 0.0F);

    const auto hit = hit_test_rich_text_link(laid, {r.x + (r.z * 0.5F), r.y + (r.w * 0.5F)});
    REQUIRE(hit.has_value());
    CHECK(*hit == "docs/start");
    CHECK_FALSE(hit_test_rich_text_link(laid, {r.x - 10.0F, r.y - 10.0F}).has_value());
    CHECK_FALSE(hit_test_rich_text_link(laid, {r.x + r.z + 20.0F, r.y + r.w + 20.0F}).has_value());
}

TEST_CASE(
    "VirtualListView handles 100k+ items in O(visible) with slot recycling and variable heights") {
    VirtualListView list;
    list.set_item_count(150000U);
    list.set_uniform_item_height(24.0F);
    list.set_viewport_height(240.0F);
    list.set_overscan(2U);

    const auto& initial = list.update();
    CHECK(initial.size() <= 14U);
    CHECK(list.pool_capacity() <= 14U);
    CHECK(initial.front().item_index == 0U);

    list.set_scroll_y(1200000.0F);
    const auto& scrolled = list.update();
    REQUIRE(!scrolled.empty());
    CHECK(scrolled.size() <= 15U);
    CHECK(list.pool_capacity() <= 16U);
    CHECK(scrolled.front().item_index >= 49990U);
    bool any_recycled = false;
    std::set<std::size_t> unique_slots;
    for (const VirtualListSlot& slot : scrolled) {
        unique_slots.insert(slot.slot_index);
        if (slot.recycled) {
            any_recycled = true;
        }
    }
    CHECK(any_recycled);
    CHECK(unique_slots.size() == scrolled.size());

    VirtualListView var;
    var.set_item_count(1000U);
    var.set_uniform_item_height(20.0F);
    var.set_viewport_height(100.0F);
    var.set_overscan(0U);
    var.set_item_height(0U, 60.0F);
    var.set_item_height(1U, 40.0F);
    var.set_item_height(2U, 80.0F);
    CHECK(var.item_offset(0U) == doctest::Approx(0.0F));
    CHECK(var.item_offset(1U) == doctest::Approx(60.0F));
    CHECK(var.item_offset(2U) == doctest::Approx(100.0F));
    CHECK(var.item_offset(3U) == doctest::Approx(180.0F));

    var.set_scroll_y(110.0F);
    const auto& var_slots = var.update();
    REQUIRE(!var_slots.empty());
    CHECK(var_slots.front().item_index == 2U);
    CHECK(var_slots.front().height == doctest::Approx(80.0F));

    var.select(5U);
    CHECK(var.move_selection(NavDirection::Down));
    CHECK(var.selected() == 6U);
    CHECK(var.move_selection(NavDirection::End));
    CHECK(var.selected() == 999U);
    CHECK(var.scroll_y() == doctest::Approx(var.max_scroll()));
}

TEST_CASE("VirtualGridView windows 2D cells, recycles slots, and navigates in 2D") {
    VirtualGridView grid;
    grid.set_item_count(50000U);
    grid.set_cell_size({100.0F, 80.0F});
    grid.set_spacing({10.0F, 10.0F});
    grid.set_viewport_size({450.0F, 260.0F});
    grid.set_overscan_rows(1U);

    CHECK(grid.columns() == 4U);
    CHECK(grid.rows() == 12500U);

    const auto& top = grid.update();
    CHECK(top.size() <= 20U);
    CHECK(grid.pool_capacity() <= 20U);

    grid.set_scroll_y(90000.0F);
    const auto& mid = grid.update();
    REQUIRE(!mid.empty());
    CHECK(grid.pool_capacity() <= 24U);
    CHECK(mid.front().row >= 990U);

    grid.select(0U);
    CHECK(grid.move_selection(NavDirection::Right));
    CHECK(grid.selected() == 1U);
    CHECK(grid.move_selection(NavDirection::Down));
    CHECK(grid.selected() == 5U);
    CHECK(grid.move_selection(NavDirection::Left));
    CHECK(grid.selected() == 4U);
    CHECK(grid.move_selection(NavDirection::Up));
    CHECK(grid.selected() == 0U);
}

TEST_CASE("VirtualTreeView expands, collapses, recycles rows, and supports keyboard navigation") {
    VirtualTreeView tree;
    tree.set_row_height(24.0F);
    tree.set_viewport_height(120.0F);
    tree.set_overscan(1U);

    const TreeNodeId root_a = tree.add_node(kInvalidTreeNode, "RootA", false);
    const TreeNodeId child_a1 = tree.add_node(root_a, "ChildA1", false);
    const TreeNodeId leaf_a1 = tree.add_node(child_a1, "LeafA1", false);
    const TreeNodeId root_b = tree.add_node(kInvalidTreeNode, "RootB", false);

    CHECK(tree.visible_row_count() == 2U);
    tree.select(root_a);
    CHECK(tree.move_selection(NavDirection::Right));
    CHECK(tree.is_expanded(root_a));
    CHECK(tree.visible_row_count() == 3U);

    CHECK(tree.move_selection(NavDirection::Right));
    CHECK(tree.selected_id() == child_a1);
    CHECK(tree.move_selection(NavDirection::Right));
    CHECK(tree.is_expanded(child_a1));
    CHECK(tree.visible_row_count() == 4U);

    const auto& rows = tree.update();
    REQUIRE(rows.size() == 4U);
    CHECK(rows[0].id == root_a);
    CHECK(rows[0].depth == 0U);
    CHECK(rows[1].id == child_a1);
    CHECK(rows[1].depth == 1U);
    CHECK(rows[2].id == leaf_a1);
    CHECK(rows[2].depth == 2U);
    CHECK(rows[3].id == root_b);
    CHECK(rows[3].depth == 0U);

    CHECK(tree.move_selection(NavDirection::Left));
    CHECK_FALSE(tree.is_expanded(child_a1));
    CHECK(tree.move_selection(NavDirection::Left));
    CHECK(tree.selected_id() == root_a);

    CHECK(tree.remove_node(root_a));
    CHECK(tree.visible_row_count() == 1U);
    CHECK(tree.selected_id() == kInvalidTreeNode);
    tree.clear();
    CHECK(tree.visible_row_count() == 0U);
}

TEST_CASE("CanvasScaling computes DPI, ultrawide/4K stretch modes, safe area, and integrates with "
          "ui::layout") {
    CanvasScaling scaling;
    scaling.design_size = {1280.0F, 720.0F};
    scaling.mode = StretchMode::CanvasItems;
    scaling.aspect = StretchAspect::Keep;
    scaling.safe_area = {.top = 48.0F, .bottom = 34.0F, .left = 44.0F, .right = 44.0F};

    const ScaledViewport ultrawide = compute_scaled_viewport({3440.0F, 1440.0F}, scaling);
    CHECK(ultrawide.logical_size.x == doctest::Approx(1280.0F));
    CHECK(ultrawide.logical_size.y == doctest::Approx(720.0F));
    CHECK(ultrawide.content_scale.x == doctest::Approx(2.0F));
    CHECK(ultrawide.content_scale.y == doctest::Approx(2.0F));
    CHECK(ultrawide.offset.x == doctest::Approx(440.0F));
    CHECK(ultrawide.offset.y == doctest::Approx(0.0F));
    CHECK(ultrawide.safe_rect.x == doctest::Approx(0.0F));
    CHECK(ultrawide.safe_rect.y == doctest::Approx(24.0F));
    CHECK(ultrawide.safe_rect.z == doctest::Approx(1280.0F));
    CHECK(ultrawide.safe_rect.w == doctest::Approx(720.0F - 41.0F));

    CanvasScaling tiny_dpi;
    tiny_dpi.mode = StretchMode::Disabled;
    tiny_dpi.dpi_scale = 1.0e-6F;
    const ScaledViewport tiny_vp = compute_scaled_viewport({1280.0F, 720.0F}, tiny_dpi);
    const Vec2 tiny_rt =
        physical_to_logical(tiny_vp, logical_to_physical(tiny_vp, {100.0F, 200.0F}));
    CHECK(tiny_rt.x == doctest::Approx(100.0F));
    CHECK(tiny_rt.y == doctest::Approx(200.0F));

    CanvasScaling keep_w = scaling;
    keep_w.aspect = StretchAspect::KeepWidth;
    const ScaledViewport kw_vp = compute_scaled_viewport({2560.0F, 1600.0F}, keep_w);
    CHECK(kw_vp.logical_size.x == doctest::Approx(1280.0F));
    CHECK(kw_vp.logical_size.y == doctest::Approx(800.0F));

    CanvasScaling keep_h = scaling;
    keep_h.aspect = StretchAspect::KeepHeight;
    const ScaledViewport kh_vp = compute_scaled_viewport({3440.0F, 1440.0F}, keep_h);
    CHECK(kh_vp.logical_size.x == doctest::Approx(1720.0F));
    CHECK(kh_vp.logical_size.y == doctest::Approx(720.0F));

    CanvasScaling ignore_aspect = scaling;
    ignore_aspect.aspect = StretchAspect::Ignore;
    const ScaledViewport ig_vp = compute_scaled_viewport({2560.0F, 720.0F}, ignore_aspect);
    CHECK(ig_vp.content_scale.x == doctest::Approx(2.0F));
    CHECK(ig_vp.content_scale.y == doctest::Approx(1.0F));

    const Vec2 roundtrip =
        physical_to_logical(ultrawide, logical_to_physical(ultrawide, {640.0F, 360.0F}));
    CHECK(roundtrip.x == doctest::Approx(640.0F));
    CHECK(roundtrip.y == doctest::Approx(360.0F));

    scaling.aspect = StretchAspect::Expand;
    const ScaledViewport expanded = compute_scaled_viewport({3440.0F, 1440.0F}, scaling);
    CHECK(expanded.content_scale.x == doctest::Approx(2.0F));
    CHECK(expanded.logical_size.x == doctest::Approx(1720.0F));
    CHECK(expanded.logical_size.y == doctest::Approx(720.0F));
    CHECK(expanded.offset.x == doctest::Approx(0.0F));

    Settings s;
    const json::Value cfg = json::Object{
        {"stretch_mode", "canvas_items"},
        {"stretch_aspect", "expand"},
        {"design_size", json::Array{1920.0, 1080.0}},
        {"dpi_scale", 2.0},
        {"safe_area",
         json::Object{{"top", 40.0}, {"bottom", 20.0}, {"left", 16.0}, {"right", 16.0}}},
    };
    read_settings(cfg, s);
    CHECK(s.scaling.mode == StretchMode::CanvasItems);
    CHECK(s.scaling.aspect == StretchAspect::Expand);
    CHECK(s.scaling.design_size.x == doctest::Approx(1920.0F));
    CHECK(s.scaling.design_size.y == doctest::Approx(1080.0F));
    CHECK(s.scaling.safe_area.top == doctest::Approx(40.0F));

    world::ComponentRegistry registry;
    world::register_builtin_components(registry);
    world::World w(registry);
    asset::FileSource src;
    src.read = [](std::string_view) -> Result<std::string> {
        return make_error(ErrorCode::NotFound, "not found");
    };
    src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> { return std::nullopt; };
    asset::Assets assets(std::move(src));
    install(w, assets, s);
    const Layout laid = layout(w, *fonts(w), {3840.0F, 2160.0F});
    CHECK(laid.viewport.x == doctest::Approx(1920.0F));
    CHECK(laid.viewport.y == doctest::Approx(1080.0F));
    CHECK(laid.scaled_viewport.content_scale.x == doctest::Approx(2.0F));

    const auto cached1 = cached_layout(w, *fonts(w), {3840.0F, 2160.0F});
    const std::uint64_t rebuilds1 = layout_rebuilds(w);
    s.scaling.design_size = {1280.0F, 720.0F};
    set_settings(w, s);
    const auto cached2 = cached_layout(w, *fonts(w), {3840.0F, 2160.0F});
    CHECK(layout_rebuilds(w) > rebuilds1);
    CHECK(cached2->viewport.x == doctest::Approx(1280.0F));
    (void)cached1;
}

TEST_CASE(
    "UiTween and UiStateTransition interpolate deterministically with mid-flight retargeting") {
    for (const UiEase curve : {UiEase::Linear, UiEase::EaseInQuad, UiEase::EaseOutQuad,
                               UiEase::EaseInOutQuad, UiEase::EaseInCubic, UiEase::EaseOutCubic,
                               UiEase::EaseInOutCubic, UiEase::EaseOutBack, UiEase::EaseOutExpo}) {
        CHECK(evaluate_ui_ease(curve, 0.0F) == doctest::Approx(0.0F).epsilon(1e-4F));
        CHECK(evaluate_ui_ease(curve, 1.0F) == doctest::Approx(1.0F).epsilon(1e-4F));
    }

    UiTween tw;
    tw.start(0.0F, 100.0F, 0.2F, UiEase::Linear, 0.05F);
    CHECK(tw.advance(0.025F));
    CHECK(tw.current == doctest::Approx(0.0F));
    CHECK(tw.advance(0.125F));
    CHECK(tw.current == doctest::Approx(50.0F));
    tw.retarget(0.0F, 0.1F, UiEase::Linear);
    CHECK(tw.advance(0.05F));
    CHECK(tw.current == doctest::Approx(25.0F));
    CHECK(tw.advance(0.05F));
    CHECK(tw.current == doctest::Approx(0.0F));
    CHECK(tw.finished());

    UiStatePalette palette;
    palette.normal.scale = 1.0F;
    palette.normal.opacity = 0.8F;
    palette.hover.scale = 1.1F;
    palette.hover.opacity = 1.0F;
    palette.pressed.scale = 0.95F;
    palette.pressed.opacity = 1.0F;

    UiStateTransition tr(palette, 0.1F, UiEase::EaseOutCubic);
    CHECK(tr.current().scale == doctest::Approx(1.0F));
    tr.set_state(VisualState::Hover);
    CHECK(tr.animating());
    CHECK(tr.advance(0.05F));
    const float mid_scale = tr.current().scale;
    CHECK(mid_scale > 1.0F);
    CHECK(mid_scale < 1.1F);

    tr.set_state(VisualState::Hover);
    CHECK(tr.advance(0.05F));
    CHECK(tr.current().scale == doctest::Approx(1.1F));
    CHECK_FALSE(tr.animating());

    tr.set_state(VisualState::Pressed);
    CHECK(tr.advance(0.0F) == false);
    CHECK(tr.advance(0.1F));
    CHECK(tr.current().scale == doctest::Approx(0.95F));
    CHECK_FALSE(tr.animating());
}

}
