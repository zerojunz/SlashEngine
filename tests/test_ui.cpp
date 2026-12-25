#include "devices.hpp"

#include "slash/accessibility/accessibility.hpp"
#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/core/json.hpp"
#include "slash/input/input.hpp"
#include "slash/l10n/l10n.hpp"
#include "slash/platform/process.hpp"
#include "slash/render/device.hpp"
#include "slash/render/frame_generator.hpp"
#include "slash/render/image.hpp"
#include "slash/text/text.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/scene.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace asset = slash::asset;
namespace canvas = slash::canvas;
namespace input = slash::input;
namespace json = slash::json;
namespace l10n = slash::l10n;
namespace render = slash::render;
namespace text = slash::text;
namespace ui = slash::ui;
namespace world = slash::world;
using slash::Vec2;

namespace {

struct MemoryFiles {
    std::map<std::string, std::string, std::less<>> files;
    std::map<std::string, std::int64_t, std::less<>> stamps;

    void put(std::string path, std::string content) {
        stamps[path] = stamps[path] + 1;
        files[std::move(path)] = std::move(content);
    }

    void erase(std::string_view path) {
        files.erase(std::string(path));
        stamps.erase(std::string(path));
    }

    asset::FileSource source() {
        return {
            .read = [this](std::string_view path) -> slash::Result<std::string> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return slash::make_error(slash::ErrorCode::NotFound, "no such file");
                }
                return it->second;
            },
            .stamp = [this](std::string_view path) -> std::optional<asset::FileStamp> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return std::nullopt;
                }
                const auto st = stamps.find(path);
                const std::int64_t mtime = st != stamps.end() ? st->second : 1;
                return asset::FileStamp{.modified = mtime, .size = it->second.size()};
            },
        };
    }
};

json::Value parse(std::string_view source) {
    auto parsed = json::parse(source);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

struct Scene {
    MemoryFiles files;
    asset::Assets assets{files.source()};
    world::ComponentRegistry components;
    world::World world{components};

    Scene() {
        world::register_builtin_components(components);
        ui::install(world, assets, {.viewport = {400.0F, 300.0F}, .theme = ""});
    }

    entt::entity create(std::string_view id, std::string_view components_json) {
        const entt::entity entity = world.create(id).value();
        set(entity, components_json);
        return entity;
    }

    void set(entt::entity entity, std::string_view components_json) {
        const json::Value values = parse(components_json);
        for (const auto& [name, fields] : values.as_object()) {
            std::string path;
            auto assigned = components.find(name)->assign(world, entity, fields, path);
            REQUIRE_MESSAGE(assigned.ok(), assigned.error().message);
        }
    }

    text::Fonts& fonts() { return *ui::fonts(world); }
    ui::Layout layout() { return ui::layout(world, fonts(), ui::settings(world).viewport); }

    float width_of(std::string_view source, int size = text::kDefaultFontSize) {
        return fonts().layout(source, {.font_size = size}).value().width;
    }
};

std::vector<std::string> shown_lines(const ui::LabelText& label) {
    std::vector<std::string> out;
    for (std::size_t l = label.first; l < label.last; ++l) {
        const text::Line& line = label.text.lines[l];
        std::string line_text = label.source.substr(line.start, line.end - line.start);
        while (line_text.ends_with(' ')) {
            line_text.pop_back();
        }
        if (std::ranges::find(label.trimmed, l) != label.trimmed.end()) {
            line_text += label.ellipsis;
        }
        out.push_back(line_text);
    }
    return out;
}

std::vector<std::string> ids(const world::World& world, const ui::Layout& layout) {
    std::vector<std::string> out;
    for (const ui::Placed& placed : layout.controls) {
        out.emplace_back(world.id_of(placed.entity));
    }
    return out;
}

}

TEST_CASE("controls are placed in their parent's rect by anchors and offsets") {
    Scene scene;
    const entt::entity box = scene.create(
        "box", R"({"Widget": {"anchor_left": 0.5, "anchor_top": 0.5, "anchor_right": 0.5,
                               "anchor_bottom": 0.5, "offset_left": -50, "offset_top": -20,
                               "offset_right": 50, "offset_bottom": 20}})");
    const entt::entity panel = scene.create(
        "panel", R"({"Widget": {"anchor_right": 1, "anchor_bottom": 1, "offset_left": 10,
                                 "offset_top": 10, "offset_right": -10, "offset_bottom": -10}})");
    scene.set(panel, R"({"Widget": {"anchor_right": 1, "anchor_bottom": 1, "offset_left": 10,
                                     "offset_top": 10, "offset_right": -10,
                                     "offset_bottom": -10, "children": ["box"]}})");

    const ui::Layout layout = scene.layout();
    CHECK(layout.problems.empty());
    const ui::Placed* placed_panel = layout.find(panel);
    REQUIRE(placed_panel != nullptr);
    CHECK(placed_panel->position == Vec2{10.0F, 10.0F});
    CHECK(placed_panel->size == Vec2{380.0F, 280.0F});
    CHECK((placed_panel->parent == entt::null));

    const ui::Placed* placed_box = layout.find(box);
    REQUIRE(placed_box != nullptr);
    CHECK(placed_box->parent == panel);
    CHECK(placed_box->position == Vec2{140.0F, 120.0F});
    CHECK(placed_box->size == Vec2{100.0F, 40.0F});
    CHECK(placed_box->transform.apply({0.0F, 0.0F}) == Vec2{150.0F, 130.0F});
    CHECK(placed_box->transform.translation_only());
    CHECK(ids(scene.world, layout) == std::vector<std::string>{"panel", "box"});

    SUBCASE("a viewport of another size moves them") {
        const ui::Layout wide = ui::layout(scene.world, scene.fonts(), {800.0F, 300.0F});
        CHECK(wide.find(panel)->size == Vec2{780.0F, 280.0F});
        CHECK(wide.find(box)->position == Vec2{340.0F, 120.0F});
    }
}

TEST_CASE("anchors past 0 and 1 anchor a control outside its parent's rect") {
    Scene scene;
    const std::string_view control = R"({"Widget": {"anchor_left": -0.5, "anchor_top": 1.5,
                                                    "anchor_right": 1.25, "anchor_bottom": 2}})";
    CHECK(world::validate_scene(scene.components,
                                parse(R"({"format": 1, "entities": {"wide": {"components": )" +
                                      std::string(control) + "}}}"))
              .empty());
    const entt::entity wide = scene.create("wide", control);
    const ui::Layout layout = scene.layout();
    const ui::Placed* placed = layout.find(wide);
    REQUIRE(placed != nullptr);
    CHECK(placed->position == Vec2{-200.0F, 450.0F});
    CHECK(placed->size == Vec2{700.0F, 150.0F});
}

TEST_CASE("a control smaller than its minimum size grows as grow_horizontal and _vertical say") {
    Scene scene;
    const entt::entity end = scene.create(
        "end", R"({"Widget": {"offset_left": 100, "offset_top": 100, "offset_right": 100,
                               "offset_bottom": 100, "custom_minimum_size": [40, 10]}})");
    const entt::entity both = scene.create(
        "both", R"({"Widget": {"offset_left": 100, "offset_top": 100, "offset_right": 100,
                                "offset_bottom": 100, "custom_minimum_size": [40, 10],
                                "grow_horizontal": "both", "grow_vertical": "begin"}})");
    const ui::Layout layout = scene.layout();
    CHECK(layout.find(end)->position == Vec2{100.0F, 100.0F});
    CHECK(layout.find(end)->size == Vec2{40.0F, 10.0F});
    CHECK(layout.find(both)->position == Vec2{80.0F, 90.0F});
    CHECK(layout.find(both)->size == Vec2{40.0F, 10.0F});
    CHECK(layout.find(both)->minimum_size == Vec2{40.0F, 10.0F});
}

TEST_CASE("rotation and scale turn a control and its children around its pivot") {
    Scene scene;
    const entt::entity child = scene.create(
        "child", R"({"Widget": {"offset_left": 10, "offset_right": 20, "offset_bottom": 5}})");
    const entt::entity parent = scene.create("parent", "{}");
    scene.set(parent, R"({"Widget": {"offset_left": 100, "offset_top": 50, "offset_right": 140,
                                      "offset_bottom": 70, "pivot_offset": [20, 10],
                                      "rotation": 1.5707963705062866, "scale": [2, 2],
                                      "children": ["child"]}})");
    const ui::Layout layout = scene.layout();
    const ui::Transform& turned = layout.find(parent)->transform;
    CHECK_FALSE(turned.translation_only());
    const Vec2 pivot = turned.apply({20.0F, 10.0F});
    CHECK(pivot.x == doctest::Approx(120.0F));
    CHECK(pivot.y == doctest::Approx(60.0F));
    const Vec2 right = turned.apply({21.0F, 10.0F});
    CHECK(right.x == doctest::Approx(120.0F));
    CHECK(right.y == doctest::Approx(62.0F));
    const Vec2 corner = layout.find(child)->transform.apply({0.0F, 0.0F});
    CHECK(corner.x == doctest::Approx(120.0F + 20.0F));
    CHECK(corner.y == doctest::Approx(60.0F - 20.0F));
}

TEST_CASE("modulate, visible and z_index pass from parents to children") {
    Scene scene;
    const entt::entity a = scene.create("a", R"({"ColorFill": {}})");
    const entt::entity b = scene.create("b", R"({"Widget": {"z_index": -1}, "ColorFill": {}})");
    const entt::entity top = scene.create("top", "{}");
    scene.set(top, R"({"Widget": {"modulate": [1, 0.5, 1, 0.5], "z_index": 2, "visible": false,
                                   "children": ["a", "b"]}, "ColorFill": {}})");
    const entt::entity loose = scene.create("loose", R"({"ColorFill": {}})");
    const ui::Layout layout = scene.layout();
    CHECK(layout.find(a)->modulate == slash::Vec4{1.0F, 0.5F, 1.0F, 0.5F});
    CHECK_FALSE(layout.find(a)->visible);
    CHECK(layout.find(a)->z == 2);
    CHECK(layout.find(b)->z == 1);
    CHECK(layout.find(loose)->visible);
    scene.set(b, R"({"Widget": {"z_index": -1, "z_as_relative": false}})");
    CHECK(scene.layout().find(b)->z == -1);
    scene.set(b, R"({"Widget": {"z_index": -1, "z_as_relative": true}})");
    CHECK(ids(scene.world, layout) == std::vector<std::string>{"loose", "b", "top", "a"});
    const ui::DrawList drawn = ui::draw_calls(layout, scene.world, scene.fonts());
    CHECK(drawn.controls == 1);
}

TEST_CASE("children that can't be laid out are reported with their JSON Pointer") {
    Scene scene;
    const entt::entity a = scene.create("a", R"({"Widget": {}})");
    const entt::entity b = scene.create("b", R"({"Widget": {}})");
    scene.create("sprite", R"({"Transform2D": {}})");
    scene.set(a, R"({"Widget": {"children": ["b", "a", "sprite", null]}})");
    scene.set(b, R"({"Widget": {"children": ["a"]}})");
    const entt::entity c = scene.create("c", R"({"Widget": {"children": ["b"]}})");

    const ui::Layout layout = scene.layout();
    std::vector<std::string> problems;
    for (const ui::Problem& problem : layout.problems) {
        problems.push_back(problem.id + problem.path + ": " + problem.message);
    }
    CHECK(problems == std::vector<std::string>{
                          "a/components/Widget/children/1: a control can't be its own child",
                          "a/components/Widget/children/2: \"sprite\" isn't a control; give it "
                          "a Widget or a UI component",
                          "a/components/Widget/children/3: names no entity",
                          "c/components/Widget/children/0: \"b\" is already a child of \"a\"",
                          "b/components/Widget/children/0: \"a\" contains \"b\", so it can't be "
                          "its child too",
                      });
    CHECK(layout.controls.size() == 3);
    CHECK((layout.find(a)->parent == entt::null));
    CHECK(layout.find(b)->parent == a);
    CHECK((layout.find(c)->parent == entt::null));
}

TEST_CASE("a label is as big as its text and aligns its lines in its rect") {
    Scene scene;
    const float hello = scene.width_of("Hello");
    REQUIRE(hello == 36.0F);
    const entt::entity plain = scene.create("plain", R"({"Label": {"text": "Hello"}})");
    const entt::entity centered =
        scene.create("centered", R"({"Widget": {"offset_right": 100, "offset_bottom": 50},
                        "Label": {"text": "Hello", "horizontal_alignment": "center",
                                  "vertical_alignment": "center"}})");
    const entt::entity corner =
        scene.create("corner", R"({"Widget": {"offset_right": 100, "offset_bottom": 50},
                      "Label": {"text": "Hello", "horizontal_alignment": "right",
                                "vertical_alignment": "bottom"}})");
    const entt::entity two = scene.create("two", R"({"Label": {"text": "Hello\nHello, world"}})");
    const entt::entity empty = scene.create("empty", R"({"Label": {}})");

    const ui::Layout layout = scene.layout();
    CHECK(layout.find(plain)->size == Vec2{36.0F, 22.0F});
    const ui::LabelText* label = layout.label(plain);
    REQUIRE(label != nullptr);
    CHECK(label->pens == std::vector<Vec2>{{0.0F, 17.0F}});
    CHECK_FALSE(label->overflow);

    CHECK(layout.label(centered)->pens == std::vector<Vec2>{{32.0F, 14.0F + 17.0F}});
    CHECK(layout.label(corner)->pens == std::vector<Vec2>{{64.0F, 28.0F + 17.0F}});

    const float wide = scene.width_of("Hello, world");
    CHECK(layout.find(two)->size == Vec2{wide, 22.0F + 3.0F + 22.0F});
    CHECK(layout.label(two)->pens == std::vector<Vec2>{{0.0F, 17.0F}, {0.0F, 17.0F + 25.0F}});
    CHECK(shown_lines(*layout.label(two)) == std::vector<std::string>{"Hello", "Hello, world"});

    CHECK(layout.find(empty)->size == Vec2{1.0F, 22.0F});
}

TEST_CASE("a wrapping label grows down to fit its lines, and max_lines_visible trims them") {
    Scene scene;
    const entt::entity all = scene.create("all", R"({"Widget": {"offset_right": 60},
                   "Label": {"text": "Hello world again", "autowrap_mode": "word"}})");
    const entt::entity two = scene.create("two", R"({"Widget": {"offset_right": 60},
                   "Label": {"text": "Hello world again", "autowrap_mode": "word",
                             "max_lines_visible": 2,
                             "text_overrun_behavior": "trim_ellipsis"}})");
    const entt::entity skip = scene.create("skip", R"({"Widget": {"offset_right": 60},
                    "Label": {"text": "Hello world again", "autowrap_mode": "word",
                              "lines_skipped": 1}})");
    const ui::Layout layout = scene.layout();
    CHECK(layout.find(all)->size == Vec2{60.0F, (22.0F * 3) + (3.0F * 2)});
    CHECK(shown_lines(*layout.label(all)) == std::vector<std::string>{"Hello", "world", "again"});

    CHECK(layout.find(two)->size == Vec2{60.0F, (22.0F * 2) + 3.0F});
    CHECK(shown_lines(*layout.label(two)) == std::vector<std::string>{"Hello", "world…"});
    CHECK_FALSE(layout.label(two)->overflow);

    CHECK(shown_lines(*layout.label(skip)) == std::vector<std::string>{"world", "again"});
    CHECK(layout.find(skip)->size.y == (22.0F * 2) + 3.0F);
}

TEST_CASE("labels trim lines too wide for their rect, and clip_text cuts off what's outside") {
    Scene scene;
    const entt::entity trimmed = scene.create("trimmed", R"({"Widget": {"offset_right": 30},
                       "Label": {"text": "Hello", "text_overrun_behavior": "trim_char"}})");
    const entt::entity dots = scene.create("dots", R"({"Widget": {"offset_right": 30},
                    "Label": {"text": "Hello", "text_overrun_behavior": "trim_ellipsis",
                              "ellipsis_char": ".."}})");
    const entt::entity wide =
        scene.create("wide", R"({"Widget": {"offset_right": 20}, "Label": {"text": "Hello"}})");
    const entt::entity clipped = scene.create(
        "clipped", R"({"Widget": {"offset_left": 200, "offset_top": 200, "offset_right": 220,
                                   "offset_bottom": 210},
                       "Label": {"text": "Hello", "clip_text": true}})");

    const ui::Layout layout = scene.layout();
    CHECK(layout.find(trimmed)->size.x == 30.0F);
    const ui::LabelText& cut = *layout.label(trimmed);
    CHECK(cut.trimmed == std::vector<std::size_t>{0});
    CHECK(cut.text.lines[0].width <= 30.0F);
    CHECK(shown_lines(cut).front().size() < 5);
    CHECK(shown_lines(*layout.label(dots)).front().ends_with("."));
    CHECK_FALSE(shown_lines(*layout.label(dots)).front().ends_with(".."));

    CHECK(layout.find(wide)->size.x == 36.0F);
    CHECK(layout.find(clipped)->size == Vec2{20.0F, 22.0F});
    CHECK(layout.label(clipped)->overflow);
    const ui::DrawList drawn = ui::draw_calls(layout, scene.world, scene.fonts());
    const ui::Placed& placed = *layout.find(clipped);
    for (const ui::DrawCall& call : drawn.calls) {
        for (std::size_t v = 0; v < call.vertices.size(); v += 6) {
            const render::Vertex2D& first = call.vertices[v];
            if (first.x >= placed.position.x && first.y >= placed.position.y) {
                for (std::size_t k = v; k < v + 6; ++k) {
                    CHECK(call.vertices[k].x <= placed.position.x + 20.0F);
                    CHECK(call.vertices[k].y <= placed.position.y + 22.0F);
                }
            }
        }
    }
}

TEST_CASE("fill alignment stretches the spaces of a line to the rect's width") {
    Scene scene;
    const entt::entity filled = scene.create("filled", R"({"Widget": {"offset_right": 200},
                      "Label": {"text": "a b c", "horizontal_alignment": "fill"}})");
    const ui::Layout layout = scene.layout();
    const ui::LabelText& label = *layout.label(filled);
    const float natural = label.text.lines[0].width;
    REQUIRE(natural < 200.0F);
    CHECK(label.stretch.front() == doctest::Approx((200.0F - natural) / 2.0F));
}

TEST_CASE("uppercase and visible_characters change what a label shows") {
    Scene scene;
    const entt::entity upper =
        scene.create("upper", R"({"Label": {"text": "héllo", "uppercase": true}})");
    const entt::entity before =
        scene.create("before", R"({"Label": {"text": "Hello", "visible_characters": 2}})");
    const entt::entity after =
        scene.create("after", R"({"Label": {"text": "Hello", "visible_characters": 2,
                               "visible_characters_behavior": "chars_after_shaping"}})");
    const ui::Layout layout = scene.layout();
    CHECK(layout.label(upper)->source == "HÉLLO");
    CHECK(layout.label(before)->source == "He");
    CHECK(layout.find(before)->size.x == scene.width_of("He"));
    CHECK(layout.label(after)->source == "Hello");
    CHECK(layout.find(after)->size.x == 36.0F);
    CHECK(layout.label(after)->visible_bytes == 2);

    scene.world.destroy(upper);
    scene.world.destroy(before);
    const ui::Layout rest = scene.layout();
    CHECK(ui::draw_calls(rest, scene.world, scene.fonts()).glyphs == 2);
}

TEST_CASE("draw_calls draws color rects, then text with its shadow and outline under it") {
    Scene scene;
    scene.create("back", R"({"Widget": {"offset_right": 50, "offset_bottom": 20,
                                         "self_modulate": [1, 1, 1, 0.5]},
                             "ColorFill": {"color": [1, 0, 0, 1]}})");
    const entt::entity label = scene.create(
        "label", R"({"Widget": {"offset_left": 4, "offset_top": 2}, "Label": {"text": "Hi"}})");

    ui::DrawList drawn = ui::draw_calls(scene.layout(), scene.world, scene.fonts());
    CHECK(drawn.controls == 2);
    CHECK(drawn.glyphs == 2);
    REQUIRE(drawn.calls.size() == 2);
    CHECK(drawn.calls[0].source == ui::DrawCall::Source::None);
    REQUIRE(drawn.calls[0].vertices.size() == 6);
    CHECK(drawn.calls[0].vertices[0].rgba == std::array<std::uint8_t, 4>{255, 0, 0, 128});
    CHECK(drawn.calls[0].vertices[4].x == 50.0F);
    CHECK(drawn.calls[0].vertices[4].y == 20.0F);
    CHECK(drawn.calls[1].source == ui::DrawCall::Source::Atlas);
    CHECK(drawn.calls[1].vertices.size() == 12);
    for (const render::Vertex2D& vertex : drawn.calls[1].vertices) {
        CHECK(vertex.x == std::floor(vertex.x));
        CHECK(vertex.y == std::floor(vertex.y));
    }

    scene.set(label, R"({"Widget": {"offset_left": 4, "offset_top": 2,
                                     "theme_override_colors": {"font_shadow_color": [0, 0, 0, 1]},
                                     "theme_override_constants": {"outline_size": 4}}})");
    drawn = ui::draw_calls(scene.layout(), scene.world, scene.fonts());
    CHECK(drawn.glyphs == 8);
    CHECK(drawn.calls.size() == 2);
}

TEST_CASE("check finds theme overrides a control's type doesn't have, and fonts that don't load") {
    Scene scene;
    scene.create("title", R"({"Widget": {"theme_override_colors": {"font_colour": [1, 1, 1, 1]},
                                          "theme_override_fonts": {"font": "fonts/missing.ttf"}},
                              "Label": {"text": "Hi"}})");
    scene.create("rect", R"({"Widget": {"theme_override_constants": {"margin": 4}},
                             "ColorFill": {}})");
    const std::vector<ui::Problem> problems = ui::check(scene.world, scene.fonts());
    std::vector<std::string> lines;
    for (const ui::Problem& problem : problems) {
        lines.push_back(problem.id + problem.path + ": " + problem.message);
    }
    CHECK(lines == std::vector<std::string>{
                       "rect/components/Widget/theme_constants/margin: ColorFill has "
                       "no constants item \"margin\"; it has none",
                       "title/components/Widget/theme_colors/font_colour: Label has no "
                       "colors item \"font_colour\"; did you mean \"font_color\"?",
                       "title/components/Widget/theme_fonts/font: asset "
                       "\"fonts/missing.ttf\" could not be read: no such file",
                   });
    const ui::Layout layout = scene.layout();
    const ui::LabelText* label = layout.label(scene.world.find("title"));
    REQUIRE(label != nullptr);
    CHECK(label->error == "asset \"fonts/missing.ttf\" could not be read: no such file");
    CHECK(label->font.empty());
    CHECK(label->text.width > 0.0F);
}

TEST_CASE("the canvas renderer draws controls above the world") {
    MemoryFiles files;
    asset::Assets assets{files.source()};
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World world{components};
    canvas::install(world, assets);
    const entt::entity entity = world.create("hello").value();
    world.ecs().emplace<world::Label>(entity, world::Label{.text = "Hello"});
    world.ecs().emplace<world::ColorFill>(world.create("rect").value());

    const auto device = render::create_null_device();
    canvas::CanvasRenderer renderer(*device, assets);
    REQUIRE(renderer.draw(world, {}).ok());
    CHECK(renderer.controls_drawn() == 2);
    CHECK(renderer.glyphs_drawn() == 5);
}

namespace {

std::string default_font_bytes() {
    const auto bytes = text::default_font();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::vector<float> composite(const ui::DrawList& drawn, const text::Fonts& fonts,
                             std::uint32_t width, std::uint32_t height) {
    std::vector<float> pixels(std::size_t{width} * height * 4);
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        pixels[i + 3] = 1.0F;
    }
    for (const ui::DrawCall& call : drawn.calls) {
        render::Image page;
        if (call.source == ui::DrawCall::Source::Atlas) {
            const text::AtlasPage& atlas = fonts.pages().at(call.page);
            if (atlas.msdf) {
                page = {.width = atlas.width, .height = atlas.height, .pixels = atlas.pixels};
            } else {
                page.width = atlas.width;
                page.height = atlas.height;
                page.pixels.resize(atlas.pixels.size() * 4);
                for (std::size_t i = 0; i < atlas.pixels.size(); ++i) {
                    page.pixels[i * 4] = 255;
                    page.pixels[(i * 4) + 1] = 255;
                    page.pixels[(i * 4) + 2] = 255;
                    page.pixels[(i * 4) + 3] = atlas.pixels[i];
                }
            }
        }
        for (std::size_t v = 0; v + 6 <= call.vertices.size(); v += 6) {
            const render::Vertex2D& a = call.vertices[v];
            const render::Vertex2D& b = call.vertices[v + 4];
            const float scale = page.width == 0
                                    ? 1.0F
                                    : (b.x - a.x) / ((b.u - a.u) * static_cast<float>(page.width));
            for (std::uint32_t y = 0; y < height; ++y) {
                for (std::uint32_t x = 0; x < width; ++x) {
                    const float cx = static_cast<float>(x) + 0.5F;
                    const float cy = static_cast<float>(y) + 0.5F;
                    if (cx < a.x || cx >= b.x || cy < a.y || cy >= b.y) {
                        continue;
                    }
                    const float u = a.u + ((cx - a.x) / (b.x - a.x) * (b.u - a.u));
                    const float t = a.v + ((cy - a.y) / (b.y - a.y) * (b.v - a.v));
                    const std::array<float, 4> texel =
                        render::sample_image(page, render::Filter::Linear, false, u, t);
                    std::array<float, 4> color{};
                    for (std::size_t c = 0; c < 4; ++c) {
                        color.at(c) = static_cast<float>(a.rgba.at(c)) / 255.0F;
                    }
                    if (call.field.pixel_range > 0.0F) {
                        color[3] *= render::distance_field_coverage(texel, call.field, scale);
                    } else {
                        for (std::size_t c = 0; c < 4; ++c) {
                            color.at(c) *= texel.at(c);
                        }
                    }
                    float* out = &pixels[((std::size_t{y} * width) + x) * 4];
                    for (std::size_t c = 0; c < 3; ++c) {
                        out[c] = (color.at(c) * color[3]) + (out[c] * (1.0F - color[3]));
                    }
                }
            }
        }
    }
    return pixels;
}

}

TEST_CASE("text draws on a GPU as the CPU works it out, from glyph images and distance fields") {
    for (const auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        Scene scene;
        scene.files.files["fonts/roboto.ttf"] = default_font_bytes();
        scene.files.files["fonts/sharp.font.json"] =
            R"({"format": 1, "font": "fonts/roboto.ttf", "multichannel_signed_distance_field": true})";
        constexpr std::uint32_t kWidth = 96;
        constexpr std::uint32_t kHeight = 64;
        scene.create("back", R"({"Widget": {"offset_right": 96, "offset_bottom": 64},
                                 "ColorFill": {"color": [0.1, 0.2, 0.6, 1]}})");
        scene.create("small", R"({"Widget": {"offset_left": 3, "offset_top": 2},
                                  "Label": {"text": "Hello!"}})");
        scene.create("sharp", R"({"Widget": {"offset_left": 2, "offset_top": 22,
                                              "theme_override_fonts": {"font": "fonts/sharp.font.json"},
                                              "theme_override_font_sizes": {"font_size": 30},
                                              "theme_override_colors": {"font_color": [1, 0.9, 0.2, 1]}},
                                  "Label": {"text": "Big"}})");

        auto target = device->create_texture({.width = kWidth,
                                              .height = kHeight,
                                              .filter = render::Filter::Nearest,
                                              .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, scene.assets);
        canvas::CanvasOptions options;
        options.target = target.value();
        options.width = kWidth;
        options.height = kHeight;
        options.clear = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
        REQUIRE(renderer.draw(scene.world, options).ok());
        CHECK(renderer.controls_drawn() == 3);
        CHECK(renderer.glyphs_drawn() == 9);
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());

        const ui::Layout layout = ui::layout(scene.world, scene.fonts(), {96.0F, 64.0F});
        const ui::DrawList drawn = ui::draw_calls(layout, scene.world, scene.fonts());
        const std::vector<float> expected = composite(drawn, scene.fonts(), kWidth, kHeight);
        std::array<int, 2> worst{};
        std::array<int, 2> total{};
        std::size_t text_pixels = 0;
        for (std::size_t i = 0; i < expected.size(); i += 4) {
            const std::size_t part = (i / 4) / kWidth < 22 ? 0 : 1;
            for (std::size_t c = 0; c < 3; ++c) {
                const int want = static_cast<int>(std::lround(expected[i + c] * 255.0F));
                const int diff = std::abs(want - int{image.value().pixels[i + c]});
                worst.at(part) = std::max(worst.at(part), diff);
                total.at(part) += diff;
            }
            if (image.value().pixels[i] > 128) {
                ++text_pixels;
            }
        }
        CHECK(worst[0] <= 1);
        CHECK(worst[1] <= 12);
        CHECK(total[1] < static_cast<int>(kWidth * (kHeight - 22)));
        CHECK(text_pixels > 100);
    }
}

namespace {

class TrackingDevice final : public render::RenderDevice {
public:
    using Id = render::TextureId;

    explicit TrackingDevice(std::unique_ptr<render::RenderDevice> inner)
        : inner_(std::move(inner)) {}

    std::size_t live_textures = 0;
    std::size_t created_textures = 0;
    std::size_t destroyed_textures = 0;
    std::set<Id> live_ids;
    std::set<Id> atlas_live_ids;
    std::set<Id> destroyed_ids;
    std::size_t full_updates = 0;
    std::size_t region_updates = 0;
    std::uint64_t full_update_bytes = 0;
    std::uint64_t region_update_bytes = 0;
    std::optional<render::TextureFormat> last_atlas_format;

    void reset_counters() {
        full_updates = 0;
        region_updates = 0;
        full_update_bytes = 0;
        region_update_bytes = 0;
        destroyed_ids.clear();
    }

    [[nodiscard]] render::Backend backend() const override { return inner_->backend(); }
    [[nodiscard]] bool supports(render::TextureFormat format) const override {
        return inner_->supports(format);
    }
    slash::Result<Id> create_texture(const render::TextureDesc& desc,
                                     std::span<const std::uint8_t> texels = {}) override {
        auto made = inner_->create_texture(desc, texels);
        if (made) {
            ++live_textures;
            ++created_textures;
            live_ids.insert(made.value());
            if (!desc.render_target) {
                atlas_live_ids.insert(made.value());
                last_atlas_format = desc.format;
            }
        }
        return made;
    }
    slash::Result<void> update_texture(Id texture, std::span<const std::uint8_t> texels) override {
        ++full_updates;
        full_update_bytes += texels.size();
        return inner_->update_texture(texture, texels);
    }
    slash::Result<void> update_texture_region(Id texture, std::uint32_t x, std::uint32_t y,
                                              std::uint32_t width, std::uint32_t height,
                                              std::span<const std::uint8_t> texels) override {
        ++region_updates;
        region_update_bytes += texels.size();
        return inner_->update_texture_region(texture, x, y, width, height, texels);
    }
    void destroy_texture(Id texture) override {
        if (texture != Id::None && live_textures > 0) {
            --live_textures;
        }
        live_ids.erase(texture);
        atlas_live_ids.erase(texture);
        if (texture != Id::None) {
            destroyed_ids.insert(texture);
        }
        ++destroyed_textures;
        inner_->destroy_texture(texture);
    }
    slash::Result<render::ShaderId> create_shader(const render::CompiledShader& shader) override {
        return inner_->create_shader(shader);
    }
    void destroy_shader(render::ShaderId shader) override { inner_->destroy_shader(shader); }
    slash::Result<render::ParticlesId> create_particles(std::uint32_t amount,
                                                        std::uint32_t trail) override {
        return inner_->create_particles(amount, trail);
    }
    void destroy_particles(render::ParticlesId particles) override {
        inner_->destroy_particles(particles);
    }
    slash::Result<void>
    process_particle_chain(std::span<const render::ParticleRun> chain) override {
        return inner_->process_particle_chain(chain);
    }
    slash::Result<void> draw_particles(render::ParticlesId particles, Id texture,
                                       const render::ParticleDraw& look,
                                       const render::Material& material) override {
        return inner_->draw_particles(particles, texture, look, material);
    }
    slash::Result<std::vector<render::Particle>>
    read_particles(render::ParticlesId particles) override {
        return inner_->read_particles(particles);
    }
    slash::Result<render::MeshId> create_mesh(std::span<const render::Vertex3D> vertices,
                                              std::span<const std::uint32_t> indices,
                                              std::span<const std::span<const std::uint32_t>> lods,
                                              std::span<const float> lod_distances) override {
        return inner_->create_mesh(vertices, indices, lods, lod_distances);
    }
    slash::Result<void> update_mesh(render::MeshId mesh,
                                    std::span<const render::Vertex3D> vertices) override {
        return inner_->update_mesh(mesh, vertices);
    }
    slash::Result<void> update_mesh_indices(render::MeshId mesh,
                                            std::span<const std::uint32_t> indices) override {
        return inner_->update_mesh_indices(mesh, indices);
    }
    void destroy_mesh(render::MeshId mesh) override { inner_->destroy_mesh(mesh); }
    slash::Result<bool> begin_frame(const render::Frame& frame) override {
        return inner_->begin_frame(frame);
    }
    slash::Result<void> draw(Id texture, std::span<const render::Vertex2D> vertices,
                             const render::Material& material) override {
        return inner_->draw(texture, vertices, material);
    }
    slash::Result<void> draw_mesh(render::MeshId mesh, const render::Mat4& transform,
                                  const render::Material3D& material, std::uint32_t layers,
                                  render::ShadowCasting shadows,
                                  const std::optional<render::Mat4>& previous, std::uint32_t lod,
                                  float lod_bias) override {
        return inner_->draw_mesh(mesh, transform, material, layers, shadows, previous, lod,
                                 lod_bias);
    }
    slash::Result<void> end_frame() override { return inner_->end_frame(); }
    slash::Result<render::Image> read_texture(Id texture) override {
        return inner_->read_texture(texture);
    }
    render::VsyncMode set_vsync(render::VsyncMode mode) override { return inner_->set_vsync(mode); }
    [[nodiscard]] bool generates_frames() const override { return inner_->generates_frames(); }
    slash::Result<void> generate_frames(Id target, std::span<const Id> into,
                                        std::string_view generator) override {
        return inner_->generate_frames(target, into, generator);
    }
    [[nodiscard]] render::VsyncMode vsync() const override { return inner_->vsync(); }
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> texture_size(Id texture) const override {
        return inner_->texture_size(texture);
    }
    [[nodiscard]] render::Stats stats() const override { return inner_->stats(); }

private:
    std::unique_ptr<render::RenderDevice> inner_;
};

}

TEST_CASE("CanvasRenderer uploads R8 glyph sub-rects, reports 4x savings, and frees stale pages") {
    constexpr std::uint32_t kWidth = 96;
    constexpr std::uint32_t kHeight = 48;

    MemoryFiles files;
    std::map<std::string, std::int64_t, std::less<>> edits;
    const std::string font_bytes = default_font_bytes();
    files.files["fonts/live.ttf"] = font_bytes;
    files.files["fonts/live.font.json"] =
        R"({"format": 1, "font": "fonts/live.ttf", "multichannel_signed_distance_field": false})";
    edits["fonts/live.ttf"] = 1;
    edits["fonts/live.font.json"] = 1;
    asset::FileSource source = files.source();
    source.stamp = [&files, &edits](std::string_view path) -> std::optional<asset::FileStamp> {
        const auto it = files.files.find(path);
        if (it == files.files.end()) {
            return std::nullopt;
        }
        return asset::FileStamp{.modified = edits[std::string(path)], .size = it->second.size()};
    };

    asset::Assets assets(source);
    text::add_asset_types(assets);
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World scene_world(components);
    ui::install(
        scene_world, assets,
        {.viewport = {static_cast<float>(kWidth), static_cast<float>(kHeight)}, .theme = {}});

    const entt::entity label_entity = scene_world.create("label").value();
    const json::Value values = parse(R"({"Widget": {"offset_left": 4, "offset_top": 4,
                                                    "offset_right": 92, "offset_bottom": 44,
                                                    "theme_override_fonts": {"font": "fonts/live.font.json"},
                                                    "theme_override_font_sizes": {"font_size": 24},
                                                    "theme_override_colors": {"font_color": [1, 1, 1, 1]}},
                                         "Label": {"text": "A"}})");
    for (const auto& [name, fields] : values.as_object()) {
        std::string path;
        auto assigned = components.find(name)->assign(scene_world, label_entity, fields, path);
        REQUIRE_MESSAGE(assigned.ok(), assigned.error().message);
    }
    auto& label = scene_world.ecs().get<world::Label>(label_entity);

    TrackingDevice device(render::create_software_device());
    auto target = device.create_texture({.width = kWidth,
                                         .height = kHeight,
                                         .filter = render::Filter::Nearest,
                                         .render_target = true});
    REQUIRE(target.ok());

    canvas::CanvasRenderer renderer(device, assets);
    canvas::CanvasOptions options;
    options.target = target.value();
    options.width = kWidth;
    options.height = kHeight;
    options.clear = {0.0F, 0.0F, 0.0F, 1.0F};

    REQUIRE(renderer.draw(scene_world, options).ok());
    CHECK(device.last_atlas_format == render::TextureFormat::R8);

    const std::vector<world::MemoryPart> mem = scene_world.memory();
    const auto text_part =
        std::ranges::find_if(mem, [](const world::MemoryPart& p) { return p.name == "text"; });
    REQUIRE(text_part != mem.end());
    CHECK(text_part->bytes == 1024U * 1024U);

    device.reset_counters();
    label.text = "AB";
    REQUIRE(renderer.draw(scene_world, options).ok());
    CHECK(device.full_updates == 0);
    CHECK(device.region_updates >= 1);
    CHECK(device.region_update_bytes > 0);
    CHECK(device.region_update_bytes < 16U * 1024U);

    auto rendered = device.read_texture(target.value());
    REQUIRE(rendered.ok());
    text::Fonts& scene_fonts = *ui::fonts(scene_world);
    const ui::Layout layout = ui::layout(scene_world, scene_fonts,
                                         {static_cast<float>(kWidth), static_cast<float>(kHeight)});
    const ui::DrawList drawn = ui::draw_calls(layout, scene_world, scene_fonts);
    const std::vector<float> expected = composite(drawn, scene_fonts, kWidth, kHeight);
    int worst = 0;
    for (std::size_t i = 0; i < expected.size(); i += 4) {
        for (std::size_t c = 0; c < 3; ++c) {
            const int want = static_cast<int>(std::lround(expected[i + c] * 255.0F));
            worst = std::max(worst, std::abs(want - int{rendered.value().pixels[i + c]}));
        }
    }
    CHECK(worst <= 1);

    for (int i = 0; i < 6; ++i) {
        const bool use_msdf = (i % 2) == 0;
        files.files["fonts/live.font.json"] =
            use_msdf
                ? R"({"format": 1, "font": "fonts/live.ttf", "multichannel_signed_distance_field": true})"
                : R"({"format": 1, "font": "fonts/live.ttf", "multichannel_signed_distance_field": false})";
        ++edits["fonts/live.font.json"];
        label.text = "AB";
        const std::set<render::TextureId> prev_atlas = device.atlas_live_ids;
        device.reset_counters();
        CHECK_FALSE(assets.poll().empty());
        REQUIRE(renderer.draw(scene_world, options).ok());
        for (const render::TextureId old_id : prev_atlas) {
            CHECK(device.destroyed_ids.contains(old_id));
        }
        CHECK(device.last_atlas_format ==
              (use_msdf ? render::TextureFormat::Rgba8 : render::TextureFormat::R8));
    }
    CHECK(device.atlas_live_ids.size() == 1);

    const std::set<render::TextureId> before_fail_ids = device.atlas_live_ids;
    files.files["fonts/live.ttf"] = "corrupt";
    ++edits["fonts/live.ttf"];
    CHECK_FALSE(assets.poll().empty());
    REQUIRE(renderer.draw(scene_world, options).ok());
    files.files["fonts/live.ttf"] = font_bytes;
    files.files["fonts/live.font.json"] =
        R"({"format": 1, "font": "fonts/live.ttf", "multichannel_signed_distance_field": false})";
    ++edits["fonts/live.ttf"];
    ++edits["fonts/live.font.json"];
    device.reset_counters();
    CHECK_FALSE(assets.poll().empty());
    REQUIRE(renderer.draw(scene_world, options).ok());
    CHECK(device.atlas_live_ids.size() == 1);
    for (const render::TextureId old_id : before_fail_ids) {
        if (!device.atlas_live_ids.contains(old_id)) {
            CHECK(device.destroyed_ids.contains(old_id));
        }
    }

    device.destroy_texture(target.value());
}

TEST_CASE("capped atlas renders match uncapped frames for mixed formats, overlays, and large "
          "glyphs") {
    constexpr std::uint32_t kWidth = 256;
    constexpr std::uint32_t kHeight = 160;

    const auto make_env = [&](std::size_t max_pages, bool main_msdf, bool overlay_msdf,
                              int font_size, std::string_view main_text,
                              std::string_view overlay_text, bool clip_main) {
        struct Env {
            std::unique_ptr<MemoryFiles> files;
            std::unique_ptr<asset::Assets> assets;
            std::unique_ptr<world::ComponentRegistry> components;
            std::unique_ptr<world::World> scene_world;
            std::unique_ptr<world::World> overlay_world;
        };
        auto env = std::make_unique<Env>();
        env->files = std::make_unique<MemoryFiles>();
        env->files->files["fonts/base.ttf"] = default_font_bytes();
        env->files->files["fonts/r8.font.json"] =
            R"({"format": 1, "font": "fonts/base.ttf", "multichannel_signed_distance_field": false})";
        env->files->files["fonts/msdf.font.json"] =
            R"({"format": 1, "font": "fonts/base.ttf", "multichannel_signed_distance_field": true})";
        env->assets = std::make_unique<asset::Assets>(env->files->source());
        text::add_asset_types(*env->assets);
        env->components = std::make_unique<world::ComponentRegistry>();
        world::register_builtin_components(*env->components);
        env->scene_world = std::make_unique<world::World>(*env->components);
        ui::install(
            *env->scene_world, *env->assets,
            {.viewport = {static_cast<float>(kWidth), static_cast<float>(kHeight)}, .theme = {}});
        ui::fonts(*env->scene_world)->set_max_pages(max_pages);

        const auto add_label = [&](world::World& w, std::string_view font_path,
                                   std::string_view text_value, float top, float bottom,
                                   bool clip) {
            if (clip) {
                const entt::entity parent = w.create("clip_parent").value();
                const entt::entity e = w.create("label").value();
                const json::Value child_values = parse(
                    std::string(R"({"Widget": {"offset_left": 0, "offset_top": -300,
                                                "offset_right": 246, "offset_bottom": 900,
                                                "theme_override_fonts": {"font": ")") +
                    std::string(font_path) + R"("}, "theme_override_font_sizes": {"font_size": )" +
                    std::to_string(font_size) +
                    R"(}, "theme_override_colors": {"font_color": [1, 1, 1, 1]}},
                                     "Label": {"text": ")" +
                    std::string(text_value) + R"("}})");
                for (const auto& [name, fields] : child_values.as_object()) {
                    std::string path;
                    auto assigned = env->components->find(name)->assign(w, e, fields, path);
                    REQUIRE_MESSAGE(assigned.ok(), assigned.error().message);
                }
                const json::Value parent_values = parse(
                    std::string(R"({"Widget": {"offset_left": 4, "offset_top": )") +
                    std::to_string(top) + R"(, "offset_right": 250, "offset_bottom": )" +
                    std::to_string(bottom) + R"(, "clip_children": true, "children": ["label"]}})");
                for (const auto& [name, fields] : parent_values.as_object()) {
                    std::string path;
                    auto assigned = env->components->find(name)->assign(w, parent, fields, path);
                    REQUIRE_MESSAGE(assigned.ok(), assigned.error().message);
                }
                return;
            }
            const entt::entity e = w.create("label").value();
            json::Value values = parse(
                std::string(R"({"Widget": {"offset_left": 4, "offset_top": )") +
                std::to_string(top) + R"(, "offset_right": 250, "offset_bottom": )" +
                std::to_string(bottom) + R"(, "theme_override_fonts": {"font": ")" +
                std::string(font_path) + R"("}, "theme_override_font_sizes": {"font_size": )" +
                std::to_string(font_size) +
                R"(}, "theme_override_colors": {"font_color": [1, 1, 1, 1]}}, "Label": {"text": ")" +
                std::string(text_value) + R"("}})");
            for (const auto& [name, fields] : values.as_object()) {
                std::string path;
                auto assigned = env->components->find(name)->assign(w, e, fields, path);
                REQUIRE_MESSAGE(assigned.ok(), assigned.error().message);
            }
        };

        add_label(*env->scene_world, main_msdf ? "fonts/msdf.font.json" : "fonts/r8.font.json",
                  main_text, 4.0F, clip_main ? 40.0F : 120.0F, clip_main);

        if (!overlay_text.empty()) {
            env->overlay_world = std::make_unique<world::World>(*env->components);
            ui::install(*env->overlay_world, *env->assets,
                        {.viewport = {static_cast<float>(kWidth), static_cast<float>(kHeight)},
                         .theme = {}});
            add_label(*env->overlay_world,
                      overlay_msdf ? "fonts/msdf.font.json" : "fonts/r8.font.json", overlay_text,
                      80.0F, 150.0F, false);
        }
        return env;
    };

    const auto compare_case = [&](bool main_msdf, bool overlay_msdf, int font_size,
                                  std::string_view main_text, std::string_view overlay_text,
                                  bool clip_main) {
        auto capped_env =
            make_env(1, main_msdf, overlay_msdf, font_size, main_text, overlay_text, clip_main);
        auto uncapped_env =
            make_env(16, main_msdf, overlay_msdf, font_size, main_text, overlay_text, clip_main);

        TrackingDevice capped_dev(render::create_software_device());
        TrackingDevice uncapped_dev(render::create_software_device());
        auto capped_target = capped_dev.create_texture({.width = kWidth,
                                                        .height = kHeight,
                                                        .filter = render::Filter::Nearest,
                                                        .render_target = true});
        auto uncapped_target = uncapped_dev.create_texture({.width = kWidth,
                                                            .height = kHeight,
                                                            .filter = render::Filter::Nearest,
                                                            .render_target = true});
        REQUIRE(capped_target.ok());
        REQUIRE(uncapped_target.ok());

        canvas::CanvasRenderer capped_renderer(capped_dev, *capped_env->assets);
        canvas::CanvasRenderer uncapped_renderer(uncapped_dev, *uncapped_env->assets);

        canvas::FrameContents capped_contents;
        canvas::CanvasOptions capped_opts;
        capped_opts.target = capped_target.value();
        capped_opts.width = kWidth;
        capped_opts.height = kHeight;
        capped_opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
        capped_opts.overlay = capped_env->overlay_world.get();
        capped_opts.contents = &capped_contents;
        REQUIRE(capped_renderer.draw(*capped_env->scene_world, capped_opts).ok());

        canvas::FrameContents uncapped_contents;
        canvas::CanvasOptions uncapped_opts = capped_opts;
        uncapped_opts.target = uncapped_target.value();
        uncapped_opts.overlay = uncapped_env->overlay_world.get();
        uncapped_opts.contents = &uncapped_contents;
        REQUIRE(uncapped_renderer.draw(*uncapped_env->scene_world, uncapped_opts).ok());

        auto capped_img = capped_dev.read_texture(capped_target.value());
        auto uncapped_img = uncapped_dev.read_texture(uncapped_target.value());
        REQUIRE(capped_img.ok());
        REQUIRE(uncapped_img.ok());
        CHECK(capped_img.value().pixels == uncapped_img.value().pixels);
        CHECK(ui::fonts(*capped_env->scene_world)->pages().size() <= 1);
        CHECK(capped_dev.atlas_live_ids.size() <= 1);
        if (clip_main) {
            const auto check_owned = [](const canvas::FrameContents& contents) {
                std::size_t visible_atlas = 0;
                std::size_t uncut_atlas = 0;
                std::vector<const canvas::FramePiece*> all_atlas;
                const auto is_owned = [&](const canvas::FramePiece& piece) {
                    if (piece.pixels == nullptr) {
                        return false;
                    }
                    for (const auto& snap : contents.atlas_snapshots) {
                        const auto* begin = snap->data();
                        const auto* end = begin + snap->size();
                        if (piece.pixels >= begin && piece.pixels < end) {
                            return true;
                        }
                    }
                    return false;
                };
                for (const canvas::FrameItem& item : contents.items) {
                    for (const canvas::FramePiece& piece : item.pieces) {
                        if (piece.coverage || piece.field.pixel_range > 0.0F) {
                            ++visible_atlas;
                            CHECK(is_owned(piece));
                            all_atlas.push_back(&piece);
                        }
                    }
                    for (const canvas::FramePiece& piece : item.uncut) {
                        if (piece.coverage || piece.field.pixel_range > 0.0F) {
                            ++uncut_atlas;
                            CHECK(is_owned(piece));
                            all_atlas.push_back(&piece);
                        }
                    }
                }
                CHECK(visible_atlas > 0);
                CHECK(uncut_atlas > 0);
                return all_atlas;
            };
            CHECK_FALSE(capped_contents.items.empty());
            CHECK_FALSE(capped_contents.atlas_snapshots.empty());
            const auto capped_atlas = check_owned(capped_contents);
            const auto uncapped_atlas = check_owned(uncapped_contents);
            REQUIRE(capped_atlas.size() == uncapped_atlas.size());
            for (std::size_t i = 0; i < capped_atlas.size(); ++i) {
                const canvas::FramePiece& a = *capped_atlas[i];
                const canvas::FramePiece& b = *uncapped_atlas[i];
                const std::size_t bpp = a.coverage ? 1U : 4U;
                const std::size_t bytes = static_cast<std::size_t>(a.width) * a.height * bpp;
                REQUIRE(a.width == b.width);
                REQUIRE(a.height == b.height);
                CHECK(std::equal(a.pixels, a.pixels + bytes, b.pixels));
            }
            const auto summary_capped =
                canvas::summarize(*capped_env->scene_world, *capped_env->assets);
            const auto summary_uncapped =
                canvas::summarize(*uncapped_env->scene_world, *uncapped_env->assets);
            REQUIRE(summary_capped.ok());
            REQUIRE(summary_uncapped.ok());
            CHECK(summary_capped.value().shown.size() == summary_uncapped.value().shown.size());
            CHECK(summary_capped.value().clipped.size() == summary_uncapped.value().clipped.size());
            CHECK(summary_capped.value().contents.items.size() ==
                  summary_uncapped.value().contents.items.size());
            REQUIRE_FALSE(summary_capped.value().contents.atlas_snapshots.empty());
        }
        capped_dev.destroy_texture(capped_target.value());
        uncapped_dev.destroy_texture(uncapped_target.value());
    };

    compare_case(false, true, 32, "AB", "CD", false);
    compare_case(true, false, 32, "AB", "CD", false);
    compare_case(false, false, 900, "WM", "", true);
}

TEST_CASE("FrameContents owns atlas snapshots across cap reduction during between_frames") {
    struct NoopGenerator final : render::FrameGenerator {
        slash::Result<void> generate(const render::GeneratedFrames& frames) override {
            for (auto& out : frames.outputs) {
                std::ranges::fill(out.pixels, 0.0F);
            }
            return {};
        }
    };
    struct Guard {
        Guard() {
            render::clear_added_frame_generators();
            REQUIRE(render::add_frame_generator(
                        {.name = "test_atlas_snapshot_gen",
                         .max_frames = 1,
                         .make = [] { return std::make_unique<NoopGenerator>(); }})
                        .ok());
        }
        Guard(const Guard&) = delete;
        Guard& operator=(const Guard&) = delete;
        Guard(Guard&&) = delete;
        Guard& operator=(Guard&&) = delete;
        ~Guard() { render::clear_added_frame_generators(); }
    } guard;

    constexpr std::uint32_t kWidth = 256;
    constexpr std::uint32_t kHeight = 128;

    const auto make_scene = [&]() {
        struct Env {
            std::unique_ptr<MemoryFiles> files;
            std::unique_ptr<asset::Assets> assets;
            std::unique_ptr<world::ComponentRegistry> components;
            std::unique_ptr<world::World> scene_world;
        };
        auto env = std::make_unique<Env>();
        env->files = std::make_unique<MemoryFiles>();
        env->files->files["fonts/base.ttf"] = default_font_bytes();
        env->files->files["fonts/r8.font.json"] =
            R"({"format": 1, "font": "fonts/base.ttf", "multichannel_signed_distance_field": false})";
        env->files->files["fonts/msdf.font.json"] =
            R"({"format": 1, "font": "fonts/base.ttf", "multichannel_signed_distance_field": true})";
        env->assets = std::make_unique<asset::Assets>(env->files->source());
        text::add_asset_types(*env->assets);
        env->components = std::make_unique<world::ComponentRegistry>();
        world::register_builtin_components(*env->components);
        env->scene_world = std::make_unique<world::World>(*env->components);
        canvas::install(*env->scene_world, *env->assets);
        ui::Settings ui_settings = ui::settings(*env->scene_world);
        ui_settings.viewport = {static_cast<float>(kWidth), static_cast<float>(kHeight)};
        ui::set_settings(*env->scene_world, ui_settings);
        canvas::Settings c_settings = canvas::settings(*env->scene_world);
        c_settings.clear_color = {.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F};
        c_settings.frame_generation = true;
        c_settings.frame_generator = "test_atlas_snapshot_gen";
        c_settings.generated_frames = 1;
        canvas::set_settings(*env->scene_world, c_settings);
        ui::fonts(*env->scene_world)->set_max_pages(2);

        const auto assign_all = [&](entt::entity e, std::string_view json_text) {
            const json::Value values = parse(json_text);
            for (const auto& [name, fields] : values.as_object()) {
                std::string path;
                auto assigned =
                    env->components->find(name)->assign(*env->scene_world, e, fields, path);
                REQUIRE_MESSAGE(assigned.ok(), assigned.error().message);
            }
        };
        const entt::entity clip_parent = env->scene_world->create("clip_parent").value();
        const entt::entity r8_label = env->scene_world->create("r8_label").value();
        assign_all(r8_label, R"({"Widget": {"offset_left": 0, "offset_top": -300,
                                            "offset_right": 240, "offset_bottom": 900,
                                            "theme_override_fonts": {"font": "fonts/r8.font.json"},
                                            "theme_override_font_sizes": {"font_size": 900},
                                            "theme_override_colors": {"font_color": [1, 1, 1, 1]}},
                                 "Label": {"text": "W"}})");
        assign_all(clip_parent, R"({"Widget": {"offset_left": 4, "offset_top": 4,
                                               "offset_right": 244, "offset_bottom": 40,
                                               "clip_children": true,
                                               "children": ["r8_label"]}})");
        const entt::entity msdf_label = env->scene_world->create("msdf_label").value();
        assign_all(msdf_label, R"({"Widget": {"offset_left": 4, "offset_top": 60,
                                              "offset_right": 244, "offset_bottom": 120,
                                              "theme_override_fonts": {"font": "fonts/msdf.font.json"},
                                              "theme_override_font_sizes": {"font_size": 24},
                                              "theme_override_colors": {"font_color": [1, 1, 1, 1]}},
                                   "Label": {"text": "AB"}})");
        return env;
    };

    auto env = make_scene();
    auto ref_env = make_scene();
    TrackingDevice dev(render::create_software_device());
    TrackingDevice ref_dev(render::create_software_device());
    auto target = dev.create_texture({.width = kWidth,
                                      .height = kHeight,
                                      .filter = render::Filter::Nearest,
                                      .render_target = true});
    auto ref_target = ref_dev.create_texture({.width = kWidth,
                                              .height = kHeight,
                                              .filter = render::Filter::Nearest,
                                              .render_target = true});
    REQUIRE(target.ok());
    REQUIRE(ref_target.ok());

    canvas::CanvasRenderer renderer(dev, *env->assets);
    canvas::CanvasRenderer ref_renderer(ref_dev, *ref_env->assets);

    canvas::FrameContents captured;
    canvas::FrameContents ref_contents;
    bool callback_ran = false;
    canvas::CanvasOptions opts;
    opts.target = target.value();
    opts.width = kWidth;
    opts.height = kHeight;
    opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
    opts.contents = &captured;
    opts.generate = true;
    opts.between_frames = [&](std::uint32_t) {
        callback_ran = true;
        ui::fonts(*env->scene_world)->set_max_pages(1);
    };

    canvas::CanvasOptions ref_opts;
    ref_opts.target = ref_target.value();
    ref_opts.width = kWidth;
    ref_opts.height = kHeight;
    ref_opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
    ref_opts.contents = &ref_contents;

    REQUIRE(renderer.draw(*env->scene_world, opts).ok());
    REQUIRE(callback_ran);
    REQUIRE(ui::fonts(*env->scene_world)->pages().size() == 1);
    REQUIRE(ref_renderer.draw(*ref_env->scene_world, ref_opts).ok());
    REQUIRE(ref_contents.atlas_snapshots.size() == 2);
    REQUIRE(captured.atlas_snapshots.size() == 2);

    const auto collect_atlas = [](const canvas::FrameContents& contents, std::size_t& visible_count,
                                  std::size_t& uncut_count) {
        visible_count = 0;
        uncut_count = 0;
        std::vector<const canvas::FramePiece*> pieces;
        const auto check_owned = [&](const canvas::FramePiece& piece) {
            bool owned = false;
            for (const auto& snap : contents.atlas_snapshots) {
                const auto* begin = snap->data();
                const auto* end = begin + snap->size();
                if (piece.pixels >= begin && piece.pixels < end) {
                    owned = true;
                    break;
                }
            }
            CHECK(owned);
        };
        for (const canvas::FrameItem& item : contents.items) {
            for (const canvas::FramePiece& piece : item.pieces) {
                if (piece.coverage || piece.field.pixel_range > 0.0F) {
                    ++visible_count;
                    check_owned(piece);
                    pieces.push_back(&piece);
                }
            }
            for (const canvas::FramePiece& piece : item.uncut) {
                if (piece.coverage || piece.field.pixel_range > 0.0F) {
                    ++uncut_count;
                    check_owned(piece);
                    pieces.push_back(&piece);
                }
            }
        }
        return pieces;
    };

    std::size_t cap_vis = 0;
    std::size_t cap_uncut = 0;
    std::size_t ref_vis = 0;
    std::size_t ref_uncut = 0;
    const auto cap_pieces = collect_atlas(captured, cap_vis, cap_uncut);
    const auto ref_pieces = collect_atlas(ref_contents, ref_vis, ref_uncut);
    CHECK(cap_vis > 0);
    CHECK(cap_uncut > 0);
    REQUIRE(cap_pieces.size() == ref_pieces.size());
    for (std::size_t i = 0; i < cap_pieces.size(); ++i) {
        const canvas::FramePiece& a = *cap_pieces[i];
        const canvas::FramePiece& b = *ref_pieces[i];
        const std::size_t bpp = a.coverage ? 1U : 4U;
        const std::size_t bytes = static_cast<std::size_t>(a.width) * a.height * bpp;
        REQUIRE(a.width == b.width);
        REQUIRE(a.height == b.height);
        CHECK(std::equal(a.pixels, a.pixels + bytes, b.pixels));
    }

    dev.destroy_texture(target.value());
    ref_dev.destroy_texture(ref_target.value());
}

TEST_CASE("reducing max_pages refreshes GPU textures across single and lagging renderers") {
    constexpr std::uint32_t kWidth = 96;
    constexpr std::uint32_t kHeight = 48;

    MemoryFiles files;
    files.files["fonts/base.ttf"] = default_font_bytes();
    files.files["fonts/r8.font.json"] =
        R"({"format": 1, "font": "fonts/base.ttf", "multichannel_signed_distance_field": false})";
    files.files["fonts/msdf.font.json"] =
        R"({"format": 1, "font": "fonts/base.ttf", "multichannel_signed_distance_field": true})";
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World scene_world(components);
    ui::install(
        scene_world, assets,
        {.viewport = {static_cast<float>(kWidth), static_cast<float>(kHeight)}, .theme = {}});
    text::Fonts& scene_fonts = *ui::fonts(scene_world);
    scene_fonts.set_max_pages(2);

    const entt::entity e1 = scene_world.create("r8").value();
    const json::Value v1 = parse(R"({"Widget": {"offset_left": 4, "offset_top": 4,
                                                "offset_right": 92, "offset_bottom": 44,
                                                "theme_override_fonts": {"font": "fonts/r8.font.json"},
                                                "theme_override_font_sizes": {"font_size": 24},
                                                "theme_override_colors": {"font_color": [1, 1, 1, 1]}},
                                     "Label": {"text": "A"}})");
    for (const auto& [name, fields] : v1.as_object()) {
        std::string path;
        REQUIRE(components.find(name)->assign(scene_world, e1, fields, path).ok());
    }
    const entt::entity e2 = scene_world.create("msdf").value();
    const json::Value v2 = parse(R"({"Widget": {"offset_left": 4, "offset_top": 4,
                                                "offset_right": 92, "offset_bottom": 44,
                                                "theme_override_fonts": {"font": "fonts/msdf.font.json"},
                                                "theme_override_font_sizes": {"font_size": 24},
                                                "theme_override_colors": {"font_color": [1, 1, 1, 1]}},
                                     "Label": {"text": "B"}})");
    for (const auto& [name, fields] : v2.as_object()) {
        std::string path;
        REQUIRE(components.find(name)->assign(scene_world, e2, fields, path).ok());
    }

    TrackingDevice dev_a(render::create_software_device());
    TrackingDevice dev_b(render::create_software_device());
    auto target_a = dev_a.create_texture({.width = kWidth,
                                          .height = kHeight,
                                          .filter = render::Filter::Nearest,
                                          .render_target = true});
    auto target_b = dev_b.create_texture({.width = kWidth,
                                          .height = kHeight,
                                          .filter = render::Filter::Nearest,
                                          .render_target = true});
    REQUIRE(target_a.ok());
    REQUIRE(target_b.ok());

    canvas::CanvasRenderer renderer_a(dev_a, assets);
    canvas::CanvasRenderer renderer_b(dev_b, assets);
    canvas::CanvasOptions opts_a{.target = target_a.value(),
                                 .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                                 .width = kWidth,
                                 .height = kHeight};
    canvas::CanvasOptions opts_b{.target = target_b.value(),
                                 .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                                 .width = kWidth,
                                 .height = kHeight};

    REQUIRE(renderer_a.draw(scene_world, opts_a).ok());
    REQUIRE(renderer_b.draw(scene_world, opts_b).ok());
    CHECK(dev_a.atlas_live_ids.size() == 2);
    CHECK(dev_b.atlas_live_ids.size() == 2);

    for (const std::size_t new_cap : {std::size_t{1}, std::size_t{0}}) {
        scene_fonts.set_max_pages(2);
        scene_world.ecs().get<world::Widget>(e2).visible = true;
        scene_world.ecs().get<world::Label>(e1).text = "A";
        REQUIRE(renderer_a.draw(scene_world, opts_a).ok());
        REQUIRE(renderer_b.draw(scene_world, opts_b).ok());
        REQUIRE(scene_fonts.pages().size() == 2);
        REQUIRE(dev_a.atlas_live_ids.size() == 2);
        REQUIRE(dev_b.atlas_live_ids.size() == 2);

        scene_world.ecs().get<world::Widget>(e2).visible = false;
        scene_world.ecs().get<world::Label>(e1).text = new_cap == 1 ? "Z" : "Q";
        scene_fonts.set_max_pages(new_cap);
        CHECK(scene_fonts.pages().empty());
        REQUIRE(renderer_a.draw(scene_world, opts_a).ok());
        TrackingDevice fresh_dev(render::create_software_device());
        auto fresh_target = fresh_dev.create_texture({.width = kWidth,
                                                      .height = kHeight,
                                                      .filter = render::Filter::Nearest,
                                                      .render_target = true});
        REQUIRE(fresh_target.ok());
        canvas::CanvasRenderer fresh_renderer(fresh_dev, assets);
        canvas::CanvasOptions fresh_opts = opts_a;
        fresh_opts.target = fresh_target.value();
        REQUIRE(fresh_renderer.draw(scene_world, fresh_opts).ok());

        auto img_a = dev_a.read_texture(target_a.value());
        auto img_fresh = fresh_dev.read_texture(fresh_target.value());
        REQUIRE(img_a.ok());
        REQUIRE(img_fresh.ok());
        CHECK(img_a.value().pixels == img_fresh.value().pixels);
        CHECK(dev_a.atlas_live_ids.size() == 1);

        REQUIRE(renderer_b.draw(scene_world, opts_b).ok());
        auto img_b = dev_b.read_texture(target_b.value());
        REQUIRE(img_b.ok());
        CHECK(img_b.value().pixels == img_fresh.value().pixels);
        CHECK(dev_b.atlas_live_ids.size() == 1);
        fresh_dev.destroy_texture(fresh_target.value());
    }

    dev_a.destroy_texture(target_a.value());
    dev_b.destroy_texture(target_b.value());
}

TEST_CASE("reconcile_atlas_textures destroys unused, reset, owner-switched, and final GPU IDs") {
    constexpr std::uint32_t kWidth = 96;
    constexpr std::uint32_t kHeight = 48;

    MemoryFiles files;
    files.files["fonts/base.ttf"] = default_font_bytes();
    files.files["fonts/r8.font.json"] =
        R"({"format": 1, "font": "fonts/base.ttf", "multichannel_signed_distance_field": false})";
    files.files["fonts/msdf.font.json"] =
        R"({"format": 1, "font": "fonts/base.ttf", "multichannel_signed_distance_field": true})";
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World text_world(components);
    world::World empty_world(components);
    ui::install(
        text_world, assets,
        {.viewport = {static_cast<float>(kWidth), static_cast<float>(kHeight)}, .theme = {}});
    ui::install(
        empty_world, assets,
        {.viewport = {static_cast<float>(kWidth), static_cast<float>(kHeight)}, .theme = {}});

    const entt::entity e1 = text_world.create("r8").value();
    const entt::entity e2 = text_world.create("msdf").value();
    const json::Value v1 = parse(R"({"Widget": {"offset_left": 4, "offset_top": 4,
                                                "offset_right": 92, "offset_bottom": 44,
                                                "theme_override_fonts": {"font": "fonts/r8.font.json"},
                                                "theme_override_font_sizes": {"font_size": 24},
                                                "theme_override_colors": {"font_color": [1, 1, 1, 1]}},
                                     "Label": {"text": "A"}})");
    for (const auto& [name, fields] : v1.as_object()) {
        std::string path;
        REQUIRE(components.find(name)->assign(text_world, e1, fields, path).ok());
    }
    const json::Value v2 = parse(R"({"Widget": {"offset_left": 4, "offset_top": 4,
                                                "offset_right": 92, "offset_bottom": 44,
                                                "theme_override_fonts": {"font": "fonts/msdf.font.json"},
                                                "theme_override_font_sizes": {"font_size": 24},
                                                "theme_override_colors": {"font_color": [1, 1, 1, 1]}},
                                     "Label": {"text": "B"}})");
    for (const auto& [name, fields] : v2.as_object()) {
        std::string path;
        REQUIRE(components.find(name)->assign(text_world, e2, fields, path).ok());
    }

    TrackingDevice dev(render::create_software_device());
    auto target = dev.create_texture({.width = kWidth,
                                      .height = kHeight,
                                      .filter = render::Filter::Nearest,
                                      .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasOptions opts{.target = target.value(),
                               .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                               .width = kWidth,
                               .height = kHeight};

    std::set<render::TextureId> final_ids;
    {
        canvas::CanvasRenderer renderer(dev, assets);
        REQUIRE(renderer.draw(text_world, opts).ok());
        const std::set<render::TextureId> both_ids = dev.atlas_live_ids;
        CHECK(both_ids.size() == 2);

        text_world.ecs().get<world::Widget>(e2).visible = false;
        ui::fonts(text_world)->set_max_pages(1);
        dev.reset_counters();
        REQUIRE(renderer.draw(text_world, opts).ok());
        CHECK(dev.atlas_live_ids.size() == 1);
        for (const render::TextureId old_id : both_ids) {
            CHECK(dev.destroyed_ids.contains(old_id));
        }

        dev.reset_counters();
        REQUIRE(renderer.draw(empty_world, opts).ok());
        CHECK(dev.atlas_live_ids.empty());

        REQUIRE(renderer.draw(text_world, opts).ok());
        const std::set<render::TextureId> before_reconstruct_ids = dev.atlas_live_ids;
        REQUIRE(before_reconstruct_ids.size() == 1);
        text::Fonts* fonts_addr = ui::fonts(text_world);
        std::destroy_at(fonts_addr);
        std::construct_at(fonts_addr, assets);
        REQUIRE(ui::fonts(text_world) == fonts_addr);
        text_world.ecs().get<world::Label>(e1).text = "Z";
        dev.reset_counters();
        REQUIRE(renderer.draw(text_world, opts).ok());
        for (const render::TextureId old_id : before_reconstruct_ids) {
            CHECK(dev.destroyed_ids.contains(old_id));
        }
        TrackingDevice fresh_dev(render::create_software_device());
        auto fresh_target = fresh_dev.create_texture({.width = kWidth,
                                                      .height = kHeight,
                                                      .filter = render::Filter::Nearest,
                                                      .render_target = true});
        REQUIRE(fresh_target.ok());
        canvas::CanvasRenderer fresh_renderer(fresh_dev, assets);
        canvas::CanvasOptions fresh_opts = opts;
        fresh_opts.target = fresh_target.value();
        REQUIRE(fresh_renderer.draw(text_world, fresh_opts).ok());
        auto img_persistent = dev.read_texture(target.value());
        auto img_fresh = fresh_dev.read_texture(fresh_target.value());
        REQUIRE(img_persistent.ok());
        REQUIRE(img_fresh.ok());
        CHECK(img_persistent.value().pixels == img_fresh.value().pixels);
        fresh_dev.destroy_texture(fresh_target.value());

        final_ids = dev.atlas_live_ids;
        CHECK(final_ids.size() == 1);
        dev.reset_counters();
    }
    CHECK(dev.atlas_live_ids.empty());
    for (const render::TextureId id : final_ids) {
        CHECK(dev.destroyed_ids.contains(id));
    }
    dev.destroy_texture(target.value());
}

TEST_CASE("pinned purge retires empty page GPU texture on next text-free same-owner draw") {
    constexpr std::uint32_t kWidth = 96;
    constexpr std::uint32_t kHeight = 48;

    MemoryFiles files;
    std::map<std::string, std::int64_t, std::less<>> edits;
    const std::string primary = default_font_bytes();
    const std::vector<std::uint8_t> boxes = text::box_font(U"A", "Boxes");
    const std::string alternate(reinterpret_cast<const char*>(boxes.data()), boxes.size());
    files.files["fonts/live.ttf"] = primary;
    files.files["fonts/live.font.json"] =
        R"({"format": 1, "font": "fonts/live.ttf", "multichannel_signed_distance_field": false})";
    edits["fonts/live.ttf"] = 1;
    edits["fonts/live.font.json"] = 1;
    asset::FileSource source = files.source();
    source.stamp = [&files, &edits](std::string_view path) -> std::optional<asset::FileStamp> {
        const auto it = files.files.find(path);
        if (it == files.files.end()) {
            return std::nullopt;
        }
        return asset::FileStamp{.modified = edits[std::string(path)], .size = it->second.size()};
    };

    asset::Assets assets(source);
    text::add_asset_types(assets);
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World scene_world(components);
    ui::install(
        scene_world, assets,
        {.viewport = {static_cast<float>(kWidth), static_cast<float>(kHeight)}, .theme = {}});

    const entt::entity e = scene_world.create("label").value();
    const json::Value v = parse(R"({"Widget": {"offset_left": 4, "offset_top": 4,
                                               "offset_right": 92, "offset_bottom": 44,
                                               "theme_override_fonts": {"font": "fonts/live.font.json"},
                                               "theme_override_font_sizes": {"font_size": 24},
                                               "theme_override_colors": {"font_color": [1, 1, 1, 1]}},
                                    "Label": {"text": "A"}})");
    for (const auto& [name, fields] : v.as_object()) {
        std::string path;
        REQUIRE(components.find(name)->assign(scene_world, e, fields, path).ok());
    }

    TrackingDevice dev(render::create_software_device());
    auto target = dev.create_texture({.width = kWidth,
                                      .height = kHeight,
                                      .filter = render::Filter::Nearest,
                                      .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(dev, assets);
    canvas::CanvasOptions opts{.target = target.value(),
                               .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                               .width = kWidth,
                               .height = kHeight};

    REQUIRE(renderer.draw(scene_world, opts).ok());
    const std::set<render::TextureId> old_ids = dev.atlas_live_ids;
    REQUIRE(old_ids.size() == 1);

    text::Fonts& scene_fonts = *ui::fonts(scene_world);
    const auto laid_out =
        scene_fonts.layout("A", {.font = "fonts/live.font.json", .font_size = 24});
    REQUIRE(laid_out.ok());
    const std::uint32_t face = laid_out.value().glyphs[0].face;
    const std::uint32_t idx = laid_out.value().glyphs[0].index;

    {
        const text::Fonts::FramePin pin = scene_fonts.pin_frame();
        REQUIRE(scene_fonts.glyph(face, idx, 24).has_value());
        files.files["fonts/live.ttf"] = alternate;
        ++edits["fonts/live.ttf"];
        CHECK_FALSE(assets.poll().empty());
        REQUIRE(scene_fonts.layout("A", {.font = "fonts/live.font.json", .font_size = 24}).ok());
        REQUIRE(scene_fonts.pages().size() == 1);
        CHECK(scene_fonts.pages()[0].version != 0);
    }
    REQUIRE(scene_fonts.pages().size() == 1);
    CHECK(scene_fonts.pages()[0].version == 0);

    scene_world.ecs().get<world::Widget>(e).visible = false;
    const std::size_t created_before = dev.created_textures;
    dev.reset_counters();
    REQUIRE(renderer.draw(scene_world, opts).ok());
    CHECK(dev.atlas_live_ids.empty());
    CHECK(dev.created_textures == created_before);
    for (const render::TextureId old_id : old_ids) {
        CHECK(dev.destroyed_ids.contains(old_id));
    }

    dev.destroy_texture(target.value());
}

TEST_CASE("nested outer pin does not retain overflow GPU textures after draw") {
    constexpr std::uint32_t kWidth = 96;
    constexpr std::uint32_t kHeight = 48;

    MemoryFiles files;
    files.files["fonts/base.ttf"] = default_font_bytes();
    files.files["fonts/r8.font.json"] =
        R"({"format": 1, "font": "fonts/base.ttf", "multichannel_signed_distance_field": false})";
    files.files["fonts/msdf.font.json"] =
        R"({"format": 1, "font": "fonts/base.ttf", "multichannel_signed_distance_field": true})";
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World scene_world(components);
    ui::install(
        scene_world, assets,
        {.viewport = {static_cast<float>(kWidth), static_cast<float>(kHeight)}, .theme = {}});
    text::Fonts& scene_fonts = *ui::fonts(scene_world);
    scene_fonts.set_max_pages(1);

    const auto add_label = [&](std::string_view id, std::string_view font_path,
                               std::string_view text_value) {
        const entt::entity e = scene_world.create(id).value();
        const json::Value v = parse(std::string(R"({"Widget": {"offset_left": 4, "offset_top": 4,
                                        "offset_right": 92, "offset_bottom": 44,
                                        "theme_override_fonts": {"font": ")") +
                                    std::string(font_path) +
                                    R"("}, "theme_override_font_sizes": {"font_size": 24},
                                        "theme_override_colors": {"font_color": [1, 1, 1, 1]}},
                             "Label": {"text": ")" +
                                    std::string(text_value) + R"("}})");
        for (const auto& [name, fields] : v.as_object()) {
            std::string path;
            REQUIRE(components.find(name)->assign(scene_world, e, fields, path).ok());
        }
    };
    add_label("r8", "fonts/r8.font.json", "A");
    add_label("msdf", "fonts/msdf.font.json", "B");

    TrackingDevice dev(render::create_software_device());
    auto target = dev.create_texture({.width = kWidth,
                                      .height = kHeight,
                                      .filter = render::Filter::Nearest,
                                      .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(dev, assets);
    canvas::CanvasOptions opts{.target = target.value(),
                               .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                               .width = kWidth,
                               .height = kHeight};

    {
        const text::Fonts::FramePin outer = scene_fonts.pin_frame();
        REQUIRE(renderer.draw(scene_world, opts).ok());
        CHECK(scene_fonts.pages().size() == 2);
        CHECK(dev.atlas_live_ids.size() <= 1);
    }
    CHECK(scene_fonts.pages().size() <= 1);
    CHECK(dev.atlas_live_ids.size() <= 1);

    dev.destroy_texture(target.value());
}

TEST_CASE("MSDF atlas incremental region uploads and lagging second renderer match pixels") {
    constexpr std::uint32_t kWidth = 96;
    constexpr std::uint32_t kHeight = 48;

    MemoryFiles files;
    files.files["fonts/base.ttf"] = default_font_bytes();
    files.files["fonts/msdf.font.json"] =
        R"({"format": 1, "font": "fonts/base.ttf", "multichannel_signed_distance_field": true})";
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World scene_world(components);
    ui::install(
        scene_world, assets,
        {.viewport = {static_cast<float>(kWidth), static_cast<float>(kHeight)}, .theme = {}});

    const entt::entity e = scene_world.create("msdf").value();
    const json::Value v = parse(R"({"Widget": {"offset_left": 4, "offset_top": 4,
                                               "offset_right": 92, "offset_bottom": 44,
                                               "theme_override_fonts": {"font": "fonts/msdf.font.json"},
                                               "theme_override_font_sizes": {"font_size": 24},
                                               "theme_override_colors": {"font_color": [1, 1, 1, 1]}},
                                    "Label": {"text": "A"}})");
    for (const auto& [name, fields] : v.as_object()) {
        std::string path;
        REQUIRE(components.find(name)->assign(scene_world, e, fields, path).ok());
    }
    auto& label = scene_world.ecs().get<world::Label>(e);

    TrackingDevice dev_a(render::create_software_device());
    TrackingDevice dev_b(render::create_software_device());
    auto target_a = dev_a.create_texture({.width = kWidth,
                                          .height = kHeight,
                                          .filter = render::Filter::Nearest,
                                          .render_target = true});
    auto target_b = dev_b.create_texture({.width = kWidth,
                                          .height = kHeight,
                                          .filter = render::Filter::Nearest,
                                          .render_target = true});
    REQUIRE(target_a.ok());
    REQUIRE(target_b.ok());

    canvas::CanvasRenderer renderer_a(dev_a, assets);
    canvas::CanvasRenderer renderer_b(dev_b, assets);
    canvas::CanvasOptions opts_a{.target = target_a.value(),
                                 .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                                 .width = kWidth,
                                 .height = kHeight};
    canvas::CanvasOptions opts_b{.target = target_b.value(),
                                 .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                                 .width = kWidth,
                                 .height = kHeight};

    REQUIRE(renderer_a.draw(scene_world, opts_a).ok());
    REQUIRE(renderer_b.draw(scene_world, opts_b).ok());
    CHECK(dev_a.last_atlas_format == render::TextureFormat::Rgba8);

    dev_a.reset_counters();
    label.text = "AB";
    REQUIRE(renderer_a.draw(scene_world, opts_a).ok());
    CHECK(dev_a.full_updates == 0);
    CHECK(dev_a.region_updates >= 1);

    label.text = "ABC";
    REQUIRE(renderer_a.draw(scene_world, opts_a).ok());
    dev_b.reset_counters();
    REQUIRE(renderer_b.draw(scene_world, opts_b).ok());
    CHECK(dev_b.region_updates >= 1);

    TrackingDevice ref_dev(render::create_software_device());
    auto ref_target = ref_dev.create_texture({.width = kWidth,
                                              .height = kHeight,
                                              .filter = render::Filter::Nearest,
                                              .render_target = true});
    REQUIRE(ref_target.ok());
    canvas::CanvasRenderer ref_renderer(ref_dev, assets);
    canvas::CanvasOptions opts_ref = opts_a;
    opts_ref.target = ref_target.value();
    REQUIRE(ref_renderer.draw(scene_world, opts_ref).ok());
    CHECK(ref_dev.full_updates == 0);
    CHECK(ref_dev.region_updates == 0);

    auto img_a = dev_a.read_texture(target_a.value());
    auto img_b = dev_b.read_texture(target_b.value());
    auto img_ref = ref_dev.read_texture(ref_target.value());
    REQUIRE(img_a.ok());
    REQUIRE(img_b.ok());
    REQUIRE(img_ref.ok());
    CHECK(img_a.value().pixels == img_b.value().pixels);
    CHECK(img_a.value().pixels == img_ref.value().pixels);
    CHECK(img_b.value().pixels == img_ref.value().pixels);

    ref_dev.destroy_texture(ref_target.value());
    dev_a.destroy_texture(target_a.value());
    dev_b.destroy_texture(target_b.value());
}

TEST_CASE("dirty glyph sub-rect uploads render identically across drawing devices") {
    constexpr std::uint32_t kWidth = 96;
    constexpr std::uint32_t kHeight = 48;

    for (const auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        Scene scene;
        ui::set_viewport(scene.world, {static_cast<float>(kWidth), static_cast<float>(kHeight)});
        const entt::entity entity = scene.create(
            "label", R"({"Widget": {"offset_left": 4, "offset_top": 4, "offset_right": 92,
                                    "offset_bottom": 44,
                                    "theme_override_font_sizes": {"font_size": 24},
                                    "theme_override_colors": {"font_color": [1, 1, 1, 1]}},
                        "Label": {"text": "A"}})");
        auto& label = scene.world.ecs().get<world::Label>(entity);

        auto target = device->create_texture({.width = kWidth,
                                              .height = kHeight,
                                              .filter = render::Filter::Nearest,
                                              .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasRenderer renderer(*device, scene.assets);
        canvas::CanvasOptions options;
        options.target = target.value();
        options.width = kWidth;
        options.height = kHeight;
        options.clear = {0.0F, 0.0F, 0.0F, 1.0F};

        REQUIRE(renderer.draw(scene.world, options).ok());
        label.text = "AB";
        REQUIRE(renderer.draw(scene.world, options).ok());

        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        const ui::Layout layout = ui::layout(
            scene.world, scene.fonts(), {static_cast<float>(kWidth), static_cast<float>(kHeight)});
        const ui::DrawList drawn = ui::draw_calls(layout, scene.world, scene.fonts());
        const std::vector<float> expected = composite(drawn, scene.fonts(), kWidth, kHeight);
        int worst = 0;
        std::size_t lit = 0;
        for (std::size_t i = 0; i < expected.size(); i += 4) {
            for (std::size_t c = 0; c < 3; ++c) {
                const int want = static_cast<int>(std::lround(expected[i + c] * 255.0F));
                worst = std::max(worst, std::abs(want - int{image.value().pixels[i + c]}));
            }
            if (image.value().pixels[i] > 128) {
                ++lit;
            }
        }
        CHECK(worst <= 1);
        CHECK(lit > 40);
        device->destroy_texture(target.value());
    }
}

TEST_CASE("shared UI layout cache skips idle rebuilds and invalidates on live mutations") {
    constexpr std::uint32_t kWidth = 128;
    constexpr std::uint32_t kHeight = 64;

    Scene scene;
    scene.files.put("themes/a.theme.json",
                    R"({"format": 1, "types": {"Label": {"font_sizes": {"font_size": 12}}}})");
    scene.files.put("themes/b.theme.json",
                    R"({"format": 1, "types": {"Label": {"font_sizes": {"font_size": 24}}}})");
    ui::set_viewport(scene.world, {static_cast<float>(kWidth), static_cast<float>(kHeight)});
    const entt::entity label_entity =
        scene.create("label", R"({"Widget": {"offset_left": 4, "offset_top": 4, "offset_right": 120,
                                "offset_bottom": 40,
                                "theme_override_colors": {"font_color": [1, 1, 1, 1]}},
                    "Label": {"text": "One"}})");
    const entt::entity field_entity = scene.create(
        "field", R"({"Widget": {"offset_left": 4, "offset_top": 42, "offset_right": 120,
                                "offset_bottom": 60},
                    "TextField": {"text": "hi"}})");
    const entt::entity scroll_entity =
        scene.create("scroll", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                  "offset_right": 50, "offset_bottom": 50},
                      "ScrollBox": {}})");
    REQUIRE(ui::grab_focus(scene.world, field_entity));

    auto device = render::create_software_device();
    auto target = device->create_texture({.width = kWidth,
                                          .height = kHeight,
                                          .filter = render::Filter::Nearest,
                                          .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);
    canvas::CanvasOptions options;
    options.target = target.value();
    options.width = kWidth;
    options.height = kHeight;
    options.clear = {0.0F, 0.0F, 0.0F, 1.0F};

    CHECK(ui::layout_rebuilds(scene.world) == 0);
    scene.world.step(1.0 / 60.0);
    (void)ui::text_input(scene.world);
    (void)slash::accessibility::snapshot(scene.world, "app");
    REQUIRE(renderer.draw(scene.world, options).ok());
    const std::uint64_t after_first = ui::layout_rebuilds(scene.world);
    CHECK(after_first == 1);

    const auto first_pixels = device->read_texture(target.value());
    REQUIRE(first_pixels.ok());

    for (int i = 0; i < 3; ++i) {
        ui::set_viewport(scene.world, {static_cast<float>(kWidth), static_cast<float>(kHeight)});
        ui::set_settings(scene.world, ui::settings(scene.world));
        ui::set_target_size(scene.world, "absent", {0.0F, 0.0F});
        scene.world.step(1.0 / 60.0);
        (void)ui::text_input(scene.world);
        (void)slash::accessibility::snapshot(scene.world, "app");
        REQUIRE(renderer.draw(scene.world, options).ok());
    }
    CHECK(ui::layout_rebuilds(scene.world) == after_first);

    scene.world.ecs().get<world::Label>(label_entity).text = "WWWWWWWW";
    (void)ui::text_input(scene.world);
    (void)slash::accessibility::snapshot(scene.world, "app");
    REQUIRE(renderer.draw(scene.world, options).ok());
    CHECK(ui::layout_rebuilds(scene.world) == after_first + 1);
    const auto mutated_pixels = device->read_texture(target.value());
    REQUIRE(mutated_pixels.ok());
    CHECK(mutated_pixels.value().pixels != first_pixels.value().pixels);

    const std::uint64_t after_label = ui::layout_rebuilds(scene.world);
    auto target_wide = device->create_texture(
        {.width = 160, .height = 80, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target_wide.ok());
    options.target = target_wide.value();
    options.width = 160.0F;
    options.height = 80.0F;
    ui::set_viewport(scene.world, {160.0F, 80.0F});
    REQUIRE(renderer.draw(scene.world, options).ok());
    CHECK(ui::layout_rebuilds(scene.world) == after_label + 1);
    const auto wide_cached =
        ui::cached_layout(scene.world, *ui::fonts(scene.world), {160.0F, 80.0F});
    CHECK(wide_cached->viewport == Vec2{160.0F, 80.0F});

    const std::uint64_t after_vp = ui::layout_rebuilds(scene.world);
    ui::Settings theme_a = ui::settings(scene.world);
    theme_a.theme = "themes/a.theme.json";
    ui::set_settings(scene.world, theme_a);
    REQUIRE(renderer.draw(scene.world, options).ok());
    CHECK(ui::layout_rebuilds(scene.world) == after_vp + 1);
    const auto pixels_a = device->read_texture(target_wide.value());
    REQUIRE(pixels_a.ok());

    ui::Settings theme_b = theme_a;
    theme_b.theme = "themes/b.theme.json";
    ui::set_settings(scene.world, theme_b);
    REQUIRE(renderer.draw(scene.world, options).ok());
    CHECK(ui::layout_rebuilds(scene.world) == after_vp + 2);
    const auto pixels_b = device->read_texture(target_wide.value());
    REQUIRE(pixels_b.ok());
    CHECK(pixels_b.value().pixels != pixels_a.value().pixels);

    const entt::entity menu = scene.create("menu", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                            "offset_right": 40, "offset_bottom": 20},
                                "MenuButton": {"text": "M", "items": [{"text": "Item"}]}})");
    REQUIRE(renderer.draw(scene.world, options).ok());
    const auto closed_pixels = device->read_texture(target_wide.value());
    REQUIRE(closed_pixels.ok());
    const std::uint64_t after_menu_warm = ui::layout_rebuilds(scene.world);
    REQUIRE(ui::open_popup(scene.world, menu));
    REQUIRE(renderer.draw(scene.world, options).ok());
    CHECK(ui::layout_rebuilds(scene.world) == after_menu_warm + 1);
    const auto open_pixels = device->read_texture(target_wide.value());
    REQUIRE(open_pixels.ok());
    CHECK(open_pixels.value().pixels != closed_pixels.value().pixels);
    const auto open_layout =
        ui::cached_layout(scene.world, *ui::fonts(scene.world), {160.0F, 80.0F});
    CHECK_FALSE(open_layout->popups.empty());

    REQUIRE(ui::close_popup(scene.world, menu));
    REQUIRE(renderer.draw(scene.world, options).ok());
    CHECK(ui::layout_rebuilds(scene.world) == after_menu_warm + 2);

    const std::uint64_t before_scroll_move = ui::layout_rebuilds(scene.world);
    scene.world.ecs().get<world::ScrollBox>(scroll_entity).scroll_vertical = 12;
    REQUIRE(renderer.draw(scene.world, options).ok());
    CHECK(ui::layout_rebuilds(scene.world) == before_scroll_move + 1);

    device->destroy_texture(target_wide.value());
    device->destroy_texture(target.value());
}

TEST_CASE("UI layout cache tracks omitted GUI inputs and resets cleanly") {
    auto push_json = [](world::World& w, std::string_view event_json) {
        auto parsed = input::parse_event(parse(event_json), input::Use::Event);
        REQUIRE_MESSAGE(parsed.ok(), parsed.error().message);
        input::push(w, std::move(parsed).value());
    };
    auto boxes_equal = [](const std::vector<ui::Box>& a, const std::vector<ui::Box>& b) {
        if (a.size() != b.size()) {
            return false;
        }
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (!(a[i].style == b[i].style) || !(a[i].position == b[i].position) ||
                !(a[i].size == b[i].size) || !(a[i].texture_size == b[i].texture_size)) {
                return false;
            }
        }
        return true;
    };
    auto check_matches_fresh = [&](world::World& w) {
        auto* f = ui::fonts(w);
        const Vec2 vp = ui::settings(w).viewport;
        const auto cached = ui::cached_layout(w, *f, vp);
        const ui::Layout fresh = ui::layout(w, *f, vp);
        CHECK(cached->labels.size() == fresh.labels.size());
        CHECK(cached->overlays.size() == fresh.overlays.size());
        CHECK(cached->boxes.size() == fresh.boxes.size());
        for (const auto& [entity, cached_boxes] : cached->boxes) {
            REQUIRE(fresh.boxes.contains(entity));
            CHECK(boxes_equal(cached_boxes, fresh.boxes.at(entity)));
        }
        for (const auto& [entity, cached_over] : cached->overlays) {
            REQUIRE(fresh.overlays.contains(entity));
            CHECK(boxes_equal(cached_over, fresh.overlays.at(entity)));
        }
        return cached;
    };

    Scene scene;
    input::install(scene.world, input::Map::with_defaults(), {});
    ui::set_viewport(scene.world, {240.0F, 160.0F});
    const entt::entity editor =
        scene.create("editor", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                              "offset_right": 180, "offset_bottom": 80},
                                   "TextArea": {"text": "line0\nline1\nline2",
                                                "gutters": [{"name": "bp", "type": "icon",
                                                             "width": 16}]},
                                   "CodeEditor": {"gutters_draw_breakpoints_gutter": true,
                                                  "gutters_draw_bookmarks": true,
                                                  "breakpointed_lines": [0]}})");
    const entt::entity edit =
        scene.create("edit", R"({"Widget": {"offset_left": 0, "offset_top": 90,
                               "offset_right": 180, "offset_bottom": 120},
                    "TextField": {"text": "clearme", "clear_button_enabled": true}})");
    const entt::entity slider_child =
        scene.create("slider_child", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                                    "offset_right": 110, "offset_bottom": 20,
                                                    "pointer_mode": "pass"}})");
    const entt::entity slider =
        scene.create("slider", R"({"Widget": {"offset_left": 10, "offset_top": 4,
                                              "offset_right": 120, "offset_bottom": 24,
                                              "children": ["slider_child"]},
                                   "Slider": {"value": 50}})");
    scene.create("slider_parent",
                 R"({"Widget": {"offset_left": 0, "offset_top": 125,
                                "offset_right": 200, "offset_bottom": 155,
                                "children": ["slider"]}})");
    scene.world.step(1.0 / 60.0);
    (void)check_matches_fresh(scene.world);

    push_json(scene.world, R"({"type": "mouse_motion", "position": [8, 8]})");
    scene.world.step(1.0 / 60.0);
    const auto row0_layout = check_matches_fresh(scene.world);
    REQUIRE(row0_layout->boxes.contains(editor));
    const std::vector<ui::Box> editor_row0 = row0_layout->boxes.at(editor);
    const std::uint64_t before_row = ui::layout_rebuilds(scene.world);
    push_json(scene.world, R"({"type": "mouse_motion", "position": [8, 28]})");
    scene.world.step(1.0 / 60.0);
    const auto row1_layout = check_matches_fresh(scene.world);
    CHECK(ui::layout_rebuilds(scene.world) > before_row);
    REQUIRE(row1_layout->boxes.contains(editor));
    const std::vector<ui::Box> editor_row1 = row1_layout->boxes.at(editor);
    CHECK_FALSE(boxes_equal(editor_row0, editor_row1));

    const std::uint64_t before_shift = ui::layout_rebuilds(scene.world);
    push_json(scene.world, R"({"type": "key", "key": "Shift", "pressed": true})");
    scene.world.step(1.0 / 60.0);
    const auto shift_layout = check_matches_fresh(scene.world);
    CHECK(ui::layout_rebuilds(scene.world) > before_shift);
    REQUIRE(shift_layout->boxes.contains(editor));
    const std::vector<ui::Box> editor_shift = shift_layout->boxes.at(editor);
    CHECK_FALSE(boxes_equal(editor_row1, editor_shift));

    const std::uint64_t before_unshift = ui::layout_rebuilds(scene.world);
    push_json(scene.world, R"({"type": "key", "key": "Shift", "pressed": false})");
    scene.world.step(1.0 / 60.0);
    const auto unshift_layout = check_matches_fresh(scene.world);
    CHECK(ui::layout_rebuilds(scene.world) > before_unshift);
    REQUIRE(unshift_layout->boxes.contains(editor));
    const std::vector<ui::Box> editor_unshift = unshift_layout->boxes.at(editor);
    CHECK_FALSE(boxes_equal(editor_shift, editor_unshift));
    CHECK(boxes_equal(editor_row1, editor_unshift));

    REQUIRE(ui::grab_focus(scene.world, edit));
    scene.world.step(1.0 / 60.0);
    (void)check_matches_fresh(scene.world);
    push_json(scene.world,
              R"({"type": "mouse_button", "button": "left", "pressed": true,
                  "position": [170, 105]})");
    scene.world.step(1.0 / 60.0);
    (void)check_matches_fresh(scene.world);
    push_json(scene.world, R"({"type": "mouse_motion", "position": [20, 105]})");
    scene.world.step(1.0 / 60.0);
    (void)check_matches_fresh(scene.world);
    push_json(scene.world,
              R"({"type": "mouse_button", "button": "left", "pressed": false,
                  "position": [20, 105]})");
    scene.world.step(1.0 / 60.0);
    (void)check_matches_fresh(scene.world);

    push_json(scene.world, R"({"type": "mouse_motion", "position": [50, 140]})");
    scene.world.step(1.0 / 60.0);
    CHECK(ui::hovered(scene.world) == slider_child);
    (void)check_matches_fresh(scene.world);

    scene.world.ecs().get<world::Widget>(slider_child).visible = false;
    scene.world.step(1.0 / 60.0);
    CHECK((ui::hovered(scene.world) == entt::null));
    const auto retained_layout = check_matches_fresh(scene.world);
    REQUIRE(retained_layout->boxes.contains(slider));
    const std::vector<ui::Box> slider_retained = retained_layout->boxes.at(slider);

    const std::uint64_t before_clear = ui::layout_rebuilds(scene.world);
    push_json(scene.world, R"({"type": "mouse_motion", "position": [230, 158]})");
    scene.world.step(1.0 / 60.0);
    CHECK((ui::hovered(scene.world) == entt::null));
    const auto cleared_layout = check_matches_fresh(scene.world);
    CHECK(ui::layout_rebuilds(scene.world) > before_clear);
    REQUIRE(cleared_layout->boxes.contains(slider));
    CHECK_FALSE(boxes_equal(slider_retained, cleared_layout->boxes.at(slider)));

    scene.world.reset_state();
    scene.world.step(1.0 / 60.0);
    (void)check_matches_fresh(scene.world);
}

TEST_CASE("UI layout cache tracks expired themes, missing files, recreated made pics, and l10n") {
    Scene scene;
    MemoryFiles l10n_files;
    asset::Assets l10n_assets{l10n_files.source()};
    scene.files.put("themes/live.theme.json",
                    R"({"format": 1, "types": {"Label": {"font_sizes": {"font_size": 12}}}})");
    scene.files.put("themes/temp.theme.json",
                    R"({"format": 1, "types": {"Label": {"font_sizes": {"font_size": 14}}}})");
    l10n_files.put("l10n/strings.csv", "keys,en\nGREET,Hello\n");
    l10n::install(scene.world, l10n_assets,
                  {.translations = {"l10n/strings.csv"}, .test = {}, .pseudolocalization = {}},
                  "en");
    ui::set_settings(scene.world,
                     {.viewport = {240.0F, 120.0F}, .theme = "themes/live.theme.json"});

    const entt::entity label =
        scene.create("label", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                "offset_right": 200, "offset_bottom": 40},
                    "Label": {"text": "GREET"}})");
    scene.create("missing_pic",
                 R"({"Widget": {"offset_left": 0, "offset_top": 40,
                                "offset_right": 60, "offset_bottom": 80},
                     "Picture": {"texture": "images/late.png"}})");
    const entt::entity made_pic = scene.create("made_pic",
                                               R"({"Widget": {"offset_left": 64, "offset_top": 40,
                                                              "offset_right": 160, "offset_bottom": 100},
                                                   "Picture": {"texture": "made:badge"}})");

    auto make_solid_image = [](std::uint32_t w, std::uint32_t h, std::array<std::uint8_t, 4> rgba) {
        render::Image img{.width = w, .height = h, .pixels = std::vector<std::uint8_t>(w * h * 4)};
        for (std::size_t i = 0; i < img.pixels.size(); i += 4) {
            img.pixels[i] = rgba[0];
            img.pixels[i + 1] = rgba[1];
            img.pixels[i + 2] = rgba[2];
            img.pixels[i + 3] = rgba[3];
        }
        return img;
    };
    const render::Image img_small = make_solid_image(8, 8, {255, 255, 255, 255});
    REQUIRE(scene.assets.put<render::Image>("made:badge", img_small).ok());

    auto* f = ui::fonts(scene.world);
    const auto first = ui::cached_layout(scene.world, *f, {240.0F, 120.0F});
    const std::uint64_t r1 = ui::layout_rebuilds(scene.world);
    CHECK(r1 == 1);
    const auto first_h = first->labels.at(label).text.metrics.height();

    {
        auto temp_theme = scene.assets.load<ui::Theme>("themes/temp.theme.json");
        REQUIRE(temp_theme.ok());
    }
    const std::uint64_t rev_before_healthy_expiry = scene.assets.revision();
    (void)scene.assets.poll();
    CHECK(scene.assets.revision() == rev_before_healthy_expiry);

    scene.files.put("themes/live.theme.json",
                    R"({"format": 1, "types": {"Label": {"font_sizes": {"font_size": 28}}}})");
    (void)scene.assets.poll();
    const auto after_theme = ui::cached_layout(scene.world, *f, {240.0F, 120.0F});
    CHECK(ui::layout_rebuilds(scene.world) == r1 + 1);
    const auto held_h = after_theme->labels.at(label).text.metrics.height();
    CHECK(held_h > first_h);

    {
        auto held_theme = scene.assets.load<ui::Theme>("themes/live.theme.json");
        REQUIRE(held_theme.ok());
        const std::uint64_t r_before_delete = ui::layout_rebuilds(scene.world);
        scene.files.erase("themes/live.theme.json");
        (void)scene.assets.poll();
        const auto while_live = ui::cached_layout(scene.world, *f, {240.0F, 120.0F});
        CHECK(ui::layout_rebuilds(scene.world) == r_before_delete + 1);
        CHECK(while_live->labels.at(label).text.metrics.height() == doctest::Approx(held_h));
    }
    const std::uint64_t rev_before_err_expiry = scene.assets.revision();
    const std::uint64_t r_before_err_expiry = ui::layout_rebuilds(scene.world);
    (void)scene.assets.poll();
    CHECK(scene.assets.revision() > rev_before_err_expiry);
    const auto after_err_expiry = ui::cached_layout(scene.world, *f, {240.0F, 120.0F});
    const ui::Layout fresh_after_err_expiry = ui::layout(scene.world, *f, {240.0F, 120.0F});
    CHECK(ui::layout_rebuilds(scene.world) == r_before_err_expiry + 1);
    CHECK(after_err_expiry->labels.at(label).text.metrics.height() ==
          doctest::Approx(fresh_after_err_expiry.labels.at(label).text.metrics.height()));
    CHECK(after_err_expiry->labels.at(label).text.metrics.height() != doctest::Approx(held_h));

    const std::uint64_t r2 = ui::layout_rebuilds(scene.world);
    const auto png_bytes = render::encode_png(img_small);
    REQUIRE(png_bytes.ok());
    scene.files.put("images/late.png",
                    std::string(reinterpret_cast<const char*>(png_bytes.value().data()),
                                png_bytes.value().size()));
    (void)scene.assets.poll();
    const auto after_missing = ui::cached_layout(scene.world, *f, {240.0F, 120.0F});
    CHECK(ui::layout_rebuilds(scene.world) == r2 + 1);
    const ui::Layout fresh_missing = ui::layout(scene.world, *f, {240.0F, 120.0F});
    CHECK(after_missing->problems.size() == fresh_missing.problems.size());

    auto device = render::create_software_device();
    auto target = device->create_texture(
        {.width = 240, .height = 120, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);
    canvas::CanvasOptions opts;
    opts.target = target.value();
    opts.width = 240.0F;
    opts.height = 120.0F;
    opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
    REQUIRE(renderer.draw(scene.world, opts).ok());
    auto img_draw1 = device->read_texture(target.value());
    REQUIRE(img_draw1.ok());
    const auto px_at = [](const render::Image& img, std::uint32_t x, std::uint32_t y) {
        const std::size_t off = (static_cast<std::size_t>(y) * img.width + x) * 4;
        return std::array<std::uint8_t, 4>{img.pixels[off], img.pixels[off + 1],
                                           img.pixels[off + 2], img.pixels[off + 3]};
    };
    const auto before_made_layout = ui::cached_layout(scene.world, *f, {240.0F, 120.0F});
    REQUIRE(before_made_layout->boxes.contains(made_pic));
    REQUIRE_FALSE(before_made_layout->boxes.at(made_pic).empty());
    CHECK(before_made_layout->boxes.at(made_pic)[0].texture_size == Vec2{8.0F, 8.0F});
    const auto px1 = px_at(img_draw1.value(), 80, 60);
    CHECK(px1[0] > 200);
    CHECK(px1[1] > 200);
    CHECK(px1[2] > 200);

    const std::uint64_t r3 = ui::layout_rebuilds(scene.world);
    REQUIRE(scene.assets.drop("made:badge"));
    const render::Image img_big = make_solid_image(24, 16, {0, 220, 40, 255});
    REQUIRE(scene.assets.put<render::Image>("made:badge", img_big).ok());
    REQUIRE(renderer.draw(scene.world, opts).ok());
    CHECK(ui::layout_rebuilds(scene.world) == r3 + 1);
    const auto after_made_layout = ui::cached_layout(scene.world, *f, {240.0F, 120.0F});
    REQUIRE(after_made_layout->boxes.contains(made_pic));
    REQUIRE_FALSE(after_made_layout->boxes.at(made_pic).empty());
    CHECK(after_made_layout->boxes.at(made_pic)[0].texture_size == Vec2{24.0F, 16.0F});
    auto img_draw2 = device->read_texture(target.value());
    REQUIRE(img_draw2.ok());
    const auto px2 = px_at(img_draw2.value(), 80, 60);
    CHECK(px2[0] < 40);
    CHECK(px2[1] > 180);
    CHECK(px2[2] < 80);
    device->destroy_texture(target.value());

    const std::uint64_t r_idle = ui::layout_rebuilds(scene.world);
    const std::uint64_t scans_before = l10n::source_scans(scene.world);
    (void)ui::cached_layout(scene.world, *f, {240.0F, 120.0F});
    CHECK(ui::layout_rebuilds(scene.world) == r_idle);
    CHECK(l10n::source_scans(scene.world) == scans_before);

    const std::uint64_t r4 = ui::layout_rebuilds(scene.world);
    l10n_files.put("l10n/strings.csv", "keys,en\nGREET,Greetings!\n");
    (void)l10n_assets.poll();
    const auto after_l10n = ui::cached_layout(scene.world, *f, {240.0F, 120.0F});
    CHECK(ui::layout_rebuilds(scene.world) == r4 + 1);
    CHECK(l10n::source_scans(scene.world) > scans_before);
    CHECK(after_l10n->labels.at(label).source == "Greetings!");
}

TEST_CASE("UI layout cache invalidates when expired failed-reload theme is reacquired") {
    MemoryFiles files;
    bool fail_once = false;
    asset::FileSource src = files.source();
    const auto base_read = src.read;
    src.read = [base_read, &fail_once](std::string_view path) -> slash::Result<std::string> {
        if (path == "themes/live.theme.json" && fail_once) {
            fail_once = false;
            return slash::make_error(slash::ErrorCode::PlatformFailure, "transient read failure");
        }
        return base_read(path);
    };

    asset::Assets assets(std::move(src));
    world::ComponentRegistry components;
    world::World world(components);
    world::register_builtin_components(components);
    ui::install(world, assets, {.viewport = {240.0F, 120.0F}, .theme = "themes/live.theme.json"});

    files.put("themes/live.theme.json",
              R"({"format": 1, "types": {"Label": {"font_sizes": {"font_size": 12}}}})");
    const auto parsed = json::parse(R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                                   "offset_right": 200, "offset_bottom": 40},
                                        "Label": {"text": "Theme"}})");
    REQUIRE(parsed.ok());
    const entt::entity label = world.create("label").value();
    for (const auto& [name, fields] : parsed.value().as_object()) {
        std::string path;
        auto assigned = components.find(name)->assign(world, label, fields, path);
        REQUIRE_MESSAGE(assigned.ok(), assigned.error().message);
    }
    auto* f = ui::fonts(world);

    float h12 = 0.0F;
    {
        auto held = assets.load<ui::Theme>("themes/live.theme.json");
        REQUIRE(held.ok());
        const auto first = ui::cached_layout(world, *f, {240.0F, 120.0F});
        h12 = first->labels.at(label).text.metrics.height();

        files.put("themes/live.theme.json",
                  R"({"format": 1, "types": {"Label": {"font_sizes": {"font_size": 28}}}})");
        fail_once = true;
        const auto changes = assets.poll();
        REQUIRE_FALSE(fail_once);
        REQUIRE(changes.size() == 1);
        CHECK_FALSE(changes[0].error.empty());

        const auto retained = ui::cached_layout(world, *f, {240.0F, 120.0F});
        CHECK(retained->labels.at(label).text.metrics.height() == doctest::Approx(h12));
    }

    const ui::Layout fresh_reacquire = ui::layout(world, *f, {240.0F, 120.0F});
    const float h28 = fresh_reacquire.labels.at(label).text.metrics.height();
    CHECK(h28 > h12);

    const std::uint64_t rev_after_reacquire = assets.revision();
    const std::uint64_t rebuilds_before_poll = ui::layout_rebuilds(world);
    CHECK(assets.poll().empty());
    CHECK(assets.revision() == rev_after_reacquire);

    const auto cached_after_poll = ui::cached_layout(world, *f, {240.0F, 120.0F});
    const ui::Layout fresh_after_poll = ui::layout(world, *f, {240.0F, 120.0F});
    CHECK(ui::layout_rebuilds(world) == rebuilds_before_poll + 1);
    CHECK(cached_after_poll->labels.at(label).text.metrics.height() == doctest::Approx(h28));
    CHECK(cached_after_poll->labels.at(label).text.metrics.height() ==
          doctest::Approx(fresh_after_poll.labels.at(label).text.metrics.height()));
}

TEST_CASE("Localization tracks moved asset stores and survives store destruction") {
    Scene scene;
    MemoryFiles l10n_files;
    l10n_files.put("l10n/a.csv", "keys,en\nGREET,Hello\n");
    l10n_files.put("l10n/b.csv", "keys,en\nFAREWELL,Bye\n");

    auto orig_store = std::make_unique<asset::Assets>(l10n_files.source());
    l10n::install(
        scene.world, *orig_store,
        {.translations = {"l10n/a.csv", "l10n/b.csv"}, .test = {}, .pseudolocalization = {}}, "en");
    ui::set_viewport(scene.world, {240.0F, 120.0F});
    const entt::entity label =
        scene.create("label", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                             "offset_right": 200, "offset_bottom": 40},
                                  "Label": {"text": "GREET"}})");
    auto* f = ui::fonts(scene.world);
    const auto first = ui::cached_layout(scene.world, *f, {240.0F, 120.0F});
    CHECK(first->labels.at(label).source == "Hello");

    auto moved_store = std::make_unique<asset::Assets>(std::move(*orig_store));
    CHECK(orig_store->revision() == 0);
    CHECK(orig_store->revision_token() == nullptr);

    const std::uint64_t l10n_rev_before = l10n::revision(scene.world);
    const std::uint64_t rebuilds_before = ui::layout_rebuilds(scene.world);
    l10n_files.put("l10n/a.csv", "keys,en\nGREET,Howdy\n");
    (void)moved_store->poll();
    CHECK(l10n::revision(scene.world) > l10n_rev_before);
    CHECK(l10n::tr(scene.world, "GREET") == "Howdy");
    CHECK(l10n::tr(scene.world, "FAREWELL") == "Bye");
    const auto after_move_reload = ui::cached_layout(scene.world, *f, {240.0F, 120.0F});
    CHECK(ui::layout_rebuilds(scene.world) == rebuilds_before + 1);
    CHECK(after_move_reload->labels.at(label).source == "Howdy");

    orig_store.reset();
    l10n_files.put("l10n/a.csv", "keys,en\nGREET,Ahoy\n");
    (void)moved_store->poll();
    CHECK(l10n::tr(scene.world, "GREET") == "Ahoy");
    const auto after_orig_destroyed = ui::cached_layout(scene.world, *f, {240.0F, 120.0F});
    CHECK(after_orig_destroyed->labels.at(label).source == "Ahoy");

    moved_store.reset();
    const std::uint64_t final_rev = l10n::revision(scene.world);
    const std::uint64_t final_rebuilds = ui::layout_rebuilds(scene.world);
    CHECK(l10n::tr(scene.world, "GREET") == "Ahoy");
    CHECK(l10n::revision(scene.world) == final_rev);
    const auto after_all_destroyed = ui::cached_layout(scene.world, *f, {240.0F, 120.0F});
    CHECK(ui::layout_rebuilds(scene.world) == final_rebuilds);
    CHECK(after_all_destroyed->labels.at(label).source == "Ahoy");
}

TEST_CASE("UI layout cache tracks system fallback without rebuilding on atlas eviction") {
    Scene scene;
    ui::set_viewport(scene.world, {240.0F, 100.0F});
    scene.create("label", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                         "offset_right": 200, "offset_bottom": 40},
                              "Label": {"text": "Static"}})");
    auto* f = ui::fonts(scene.world);
    (void)ui::cached_layout(scene.world, *f, {240.0F, 100.0F});
    const std::uint64_t r1 = ui::layout_rebuilds(scene.world);

    f->set_system_fallback(!f->system_fallback());
    (void)ui::cached_layout(scene.world, *f, {240.0F, 100.0F});
    CHECK(ui::layout_rebuilds(scene.world) == r1 + 1);

    const auto shaped = f->layout("W", {});
    REQUIRE(shaped.ok());
    REQUIRE_FALSE(shaped.value().glyphs.empty());
    const std::uint32_t face = shaped.value().glyphs[0].face;
    const std::uint32_t index = shaped.value().glyphs[0].index;
    f->set_max_pages(1);
    (void)ui::cached_layout(scene.world, *f, {240.0F, 100.0F});
    const std::uint64_t r2 = ui::layout_rebuilds(scene.world);
    const std::uint64_t gen_before = f->generation();
    const std::uint64_t shaping_before = f->shaping_generation();
    std::uint64_t inc0 = 0;
    std::uint64_t inc1 = 0;
    {
        const text::Fonts::FramePin pin = f->pin_frame();
        const auto g0 = f->glyph(face, index, 900);
        REQUIRE(g0.has_value());
        CHECK(g0->page == 0);
        REQUIRE(f->pages().size() >= 1);
        inc0 = f->pages()[0].incarnation;
        const auto g1 = f->glyph(face, index, 901);
        REQUIRE(g1.has_value());
        CHECK(g1->page == 1);
        REQUIRE(f->pages().size() == 2);
        inc1 = f->pages()[1].incarnation;
        CHECK(inc1 != inc0);
    }
    REQUIRE(f->pages().size() == 1);
    CHECK(f->pages()[0].incarnation == inc1);
    CHECK(f->generation() > gen_before);
    CHECK(f->shaping_generation() == shaping_before);
    (void)ui::cached_layout(scene.world, *f, {240.0F, 100.0F});
    CHECK(ui::layout_rebuilds(scene.world) == r2);
}

TEST_CASE("UI layout cache handles deep ScreenLayer chains, overlay worlds, and non-control "
          "children") {
    Scene scene;
    ui::set_viewport(scene.world, {200.0F, 120.0F});
    std::string prev = "root";
    scene.create(prev, R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                      "offset_right": 100, "offset_bottom": 40}})");
    for (int i = 0; i < 64; ++i) {
        const std::string name = "w" + std::to_string(i);
        scene.create(name, R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                          "offset_right": 50, "offset_bottom": 20}})");
        scene.world.ecs()
            .get<world::Widget>(scene.world.find(prev))
            .children.push_back(scene.world.find(name));
        prev = name;
    }
    scene.create("layer", R"({"ScreenLayer": {"layer": 1, "children": ["root"]}})");
    auto* f = ui::fonts(scene.world);
    (void)ui::cached_layout(scene.world, *f, {200.0F, 120.0F});
    const std::uint64_t r1 = ui::layout_rebuilds(scene.world);
    (void)ui::cached_layout(scene.world, *f, {200.0F, 120.0F});
    CHECK(ui::layout_rebuilds(scene.world) == r1);

    const entt::entity non_ctrl = scene.create("prop", R"({})");
    const entt::entity holder =
        scene.create("holder", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                              "offset_right": 40, "offset_bottom": 20,
                                              "children": ["prop"]}})");
    const auto with_prop = ui::cached_layout(scene.world, *f, {200.0F, 120.0F});
    const ui::Layout fresh_with_prop = ui::layout(scene.world, *f, {200.0F, 120.0F});
    REQUIRE(with_prop->problems.size() == fresh_with_prop.problems.size());
    CHECK_FALSE(with_prop->problems.empty());

    scene.world.destroy(non_ctrl);
    const auto after_destroy = ui::cached_layout(scene.world, *f, {200.0F, 120.0F});
    const ui::Layout fresh_after_destroy = ui::layout(scene.world, *f, {200.0F, 120.0F});
    REQUIRE(after_destroy->problems.size() == fresh_after_destroy.problems.size());
    CHECK(after_destroy->problems.at(0).message == fresh_after_destroy.problems.at(0).message);
    (void)holder;

    world::World overlay(scene.components);
    ui::install(overlay, scene.assets, {.viewport = {200.0F, 120.0F}, .theme = {}});
    const entt::entity ov_label = overlay.create("ov_label").value();
    {
        std::string path;
        REQUIRE(scene.components.find("Widget")
                    ->assign(overlay, ov_label, parse(R"({"offset_left": 0, "offset_top": 0,
                                       "offset_right": 100, "offset_bottom": 30})"),
                             path)
                    .ok());
        REQUIRE(scene.components.find("Label")
                    ->assign(overlay, ov_label, parse(R"({"text": "Overlay"})"), path)
                    .ok());
    }
    auto device = render::create_software_device();
    auto target = device->create_texture(
        {.width = 200, .height = 120, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);
    canvas::CanvasOptions opts;
    opts.target = target.value();
    opts.width = 200.0F;
    opts.height = 120.0F;
    opts.overlay = &overlay;
    REQUIRE(renderer.draw(scene.world, opts).ok());
    CHECK(ui::layout_rebuilds(overlay) == 1);
    REQUIRE(renderer.draw(scene.world, opts).ok());
    CHECK(ui::layout_rebuilds(overlay) == 1);
    overlay.ecs().get<world::Label>(ov_label).text = "Changed";
    REQUIRE(renderer.draw(scene.world, opts).ok());
    CHECK(ui::layout_rebuilds(overlay) == 2);
    device->destroy_texture(target.value());
}

TEST_CASE("non-overlapping repeated UI rows coalesce draw calls with exact span and pixel parity") {
    Scene scene;
    ui::set_viewport(scene.world, {640.0F, 960.0F});
    for (int row = 0; row < 20; ++row) {
        const auto y = static_cast<float>(row * 44);
        const std::string p = "p" + std::to_string(row);
        const std::string l = "l" + std::to_string(row);
        const std::string b = "b" + std::to_string(row);
        scene.create(p, R"({"Widget": {"offset_left": 4, "offset_top": )" + std::to_string(y) +
                            R"(, "offset_right": 84, "offset_bottom": )" + std::to_string(y + 18) +
                            R"(}, "PanelBox": {}})");
        scene.create(l, R"({"Widget": {"offset_left": 92, "offset_top": )" + std::to_string(y) +
                            R"(, "offset_right": 180, "offset_bottom": )" + std::to_string(y + 18) +
                            R"(}, "Label": {"text": "Row"}})");
        scene.create(b, R"({"Widget": {"offset_left": 190, "offset_top": )" + std::to_string(y) +
                            R"(, "offset_right": 280, "offset_bottom": )" + std::to_string(y + 18) +
                            R"(}, "Button": {"text": "Go"}})");
    }

    auto* f = ui::fonts(scene.world);
    const ui::Layout built = ui::layout(scene.world, *f, {640.0F, 960.0F});
    const ui::DrawList drawn = ui::draw_calls(built, scene.world, *f, true);
    CHECK(drawn.calls.size() == 2);
    REQUIRE_FALSE(drawn.spans.empty());

    std::map<entt::entity, std::vector<const ui::DrawSpan*>> spans_by_entity;
    for (const ui::DrawSpan& span : drawn.spans) {
        REQUIRE(span.call < drawn.calls.size());
        CHECK(span.first + span.count <= drawn.calls[span.call].vertices.size());
        spans_by_entity[span.entity].push_back(&span);
    }

    const auto same_vert = [](const render::Vertex2D& a, const render::Vertex2D& b) {
        return a.x == b.x && a.y == b.y && a.u == b.u && a.v == b.v && a.rgba == b.rgba;
    };
    std::size_t checked_entities = 0;
    for (const ui::Placed& placed : built.controls) {
        ui::Layout single;
        single.viewport = built.viewport;
        single.canvases = built.canvases;
        single.controls.push_back(placed);
        single.index.emplace(placed.entity, 0);
        if (const auto it = built.boxes.find(placed.entity); it != built.boxes.end()) {
            single.boxes.emplace(placed.entity, it->second);
        }
        if (const auto it = built.labels.find(placed.entity); it != built.labels.end()) {
            single.labels.emplace(placed.entity, it->second);
        }
        if (const auto it = built.buttons.find(placed.entity); it != built.buttons.end()) {
            single.buttons.emplace(placed.entity, it->second);
        }
        const ui::DrawList expected = ui::draw_calls(single, scene.world, *f, true);
        if (expected.spans.empty()) {
            continue;
        }
        ++checked_entities;
        const auto got_it = spans_by_entity.find(placed.entity);
        REQUIRE(got_it != spans_by_entity.end());
        REQUIRE(got_it->second.size() == expected.spans.size());
        for (std::size_t s = 0; s < expected.spans.size(); ++s) {
            const ui::DrawSpan& exp_span = expected.spans[s];
            const ui::DrawSpan& got_span = *got_it->second[s];
            const ui::DrawCall& exp_call = expected.calls[exp_span.call];
            const ui::DrawCall& got_call = drawn.calls[got_span.call];
            CHECK(got_call.source == exp_call.source);
            CHECK(got_call.texture == exp_call.texture);
            CHECK(got_call.filter == exp_call.filter);
            CHECK(got_call.canvas == exp_call.canvas);
            CHECK(got_call.z_index == exp_call.z_index);
            REQUIRE(got_span.count == exp_span.count);
            for (std::size_t v = 0; v < exp_span.count; ++v) {
                CHECK(same_vert(got_call.vertices[got_span.first + v],
                                exp_call.vertices[exp_span.first + v]));
            }
        }
    }
    CHECK(checked_entities == 60);

    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    auto target = device->create_texture(
        {.width = 640, .height = 960, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target.ok());
    canvas::CanvasRenderer renderer(*device, scene.assets);
    canvas::CanvasOptions opts;
    opts.target = target.value();
    opts.width = 640.0F;
    opts.height = 960.0F;
    opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
    const std::uint64_t draws_before = device->stats().draws;
    REQUIRE(renderer.draw(scene.world, opts).ok());
    CHECK(device->stats().draws - draws_before == drawn.calls.size());
    auto img = device->read_texture(target.value());
    REQUIRE(img.ok());

    auto target_ref = device->create_texture(
        {.width = 640, .height = 960, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target_ref.ok());
    canvas::FrameContents contents;
    opts.target = target_ref.value();
    opts.contents = &contents;
    REQUIRE(renderer.draw(scene.world, opts).ok());
    auto ref = device->read_texture(target_ref.value());
    REQUIRE(ref.ok());
    CHECK(img.value().pixels == ref.value().pixels);
    device->destroy_texture(target.value());
    device->destroy_texture(target_ref.value());
}

TEST_CASE("UI draw call coalescing never crosses z_index levels") {
    Scene scene;
    ui::set_viewport(scene.world, {120.0F, 40.0F});
    scene.create("z0", R"({"Widget": {"offset_left": 2, "offset_top": 2,
                                      "offset_right": 18, "offset_bottom": 18, "z_index": 0},
                           "ColorFill": {"color": [1, 0, 0, 1]}})");
    scene.create("z1", R"({"Widget": {"offset_left": 30, "offset_top": 2,
                                      "offset_right": 46, "offset_bottom": 18, "z_index": 1},
                           "ColorFill": {"color": [0, 1, 0, 1]}})");
    scene.create("z2", R"({"Widget": {"offset_left": 58, "offset_top": 2,
                                      "offset_right": 74, "offset_bottom": 18, "z_index": 2},
                           "ColorFill": {"color": [0, 0, 1, 1]}})");
    auto* f = ui::fonts(scene.world);
    const ui::Layout built = ui::layout(scene.world, *f, {120.0F, 40.0F});
    const ui::DrawList drawn = ui::draw_calls(built, scene.world, *f, true);
    REQUIRE(drawn.calls.size() == 3);
    CHECK(drawn.calls[0].z_index == 0);
    CHECK(drawn.calls[1].z_index == 1);
    CHECK(drawn.calls[2].z_index == 2);
}

TEST_CASE("overlapping translucent UI panels, tooltips, and over_children preserve painter's "
          "order") {
    Scene glyph_only;
    ui::set_viewport(glyph_only.world, {120.0F, 120.0F});
    glyph_only.create("mid_label", R"({"Widget": {"offset_left": 20, "offset_top": 20,
                                                  "offset_right": 60, "offset_bottom": 60},
                                       "Label": {"text": "X"}})");

    Scene scene;
    ui::set_viewport(scene.world, {120.0F, 120.0F});
    scene.create("red_back", R"({"Widget": {"offset_left": 10, "offset_top": 10,
                                            "offset_right": 70, "offset_bottom": 70},
                                 "ColorFill": {"color": [1, 0, 0, 0.5]}})");
    scene.create("mid_label", R"({"Widget": {"offset_left": 20, "offset_top": 20,
                                             "offset_right": 60, "offset_bottom": 60},
                                  "Label": {"text": "X"}})");
    scene.create("blue_front", R"({"Widget": {"offset_left": 10, "offset_top": 10,
                                              "offset_right": 70, "offset_bottom": 70},
                                   "ColorFill": {"color": [0, 0, 1, 0.5]}})");
    scene.create("scroll_child", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                                "offset_right": 120, "offset_bottom": 200,
                                                "custom_minimum_size": [120, 200]},
                                     "ColorFill": {"color": [1, 1, 0, 0.5]}})");
    scene.create("scroll_box", R"({"Widget": {"offset_left": 74, "offset_top": 10,
                                              "offset_right": 114, "offset_bottom": 90,
                                              "children": ["scroll_child"]},
                                   "ScrollBox": {}})");
    const entt::entity tip_owner =
        scene.create("tip_owner", R"({"Widget": {"offset_left": 10, "offset_top": 10,
                                    "offset_right": 40, "offset_bottom": 40,
                                    "tooltip_text": "Tip"},
                         "ColorFill": {"color": [0, 1, 0, 0.5]}})");
    ui::show_tooltip(scene.world, tip_owner);

    auto* f = ui::fonts(scene.world);
    const ui::Layout built = ui::layout(scene.world, *f, {120.0F, 120.0F});
    REQUIRE_FALSE(built.over_children.empty());

    const auto device = render::create_software_device();
    REQUIRE(device != nullptr);
    auto target_glyph = device->create_texture(
        {.width = 120, .height = 120, .filter = render::Filter::Nearest, .render_target = true});
    auto target_fast = device->create_texture(
        {.width = 120, .height = 120, .filter = render::Filter::Nearest, .render_target = true});
    auto target_ref = device->create_texture(
        {.width = 120, .height = 120, .filter = render::Filter::Nearest, .render_target = true});
    REQUIRE(target_glyph.ok());
    REQUIRE(target_fast.ok());
    REQUIRE(target_ref.ok());

    canvas::CanvasRenderer glyph_renderer(*device, glyph_only.assets);
    canvas::CanvasOptions glyph_opts;
    glyph_opts.target = target_glyph.value();
    glyph_opts.width = 120.0F;
    glyph_opts.height = 120.0F;
    glyph_opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
    REQUIRE(glyph_renderer.draw(glyph_only.world, glyph_opts).ok());
    auto glyph_img = device->read_texture(target_glyph.value());
    REQUIRE(glyph_img.ok());

    std::uint32_t glyph_x = 0;
    std::uint32_t glyph_y = 0;
    std::uint8_t best_luma = 0;
    for (std::uint32_t y = 20; y < 40; ++y) {
        for (std::uint32_t x = 20; x < 40; ++x) {
            const std::size_t off = ((std::size_t{y} * 120) + x) * 4;
            const std::uint8_t luma = glyph_img.value().pixels[off];
            if (luma > best_luma) {
                best_luma = luma;
                glyph_x = x;
                glyph_y = y;
            }
        }
    }
    REQUIRE(best_luma > 100);

    canvas::CanvasRenderer renderer(*device, scene.assets);
    canvas::CanvasOptions opts;
    opts.target = target_fast.value();
    opts.width = 120.0F;
    opts.height = 120.0F;
    opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
    REQUIRE(renderer.draw(scene.world, opts).ok());

    canvas::FrameContents contents;
    canvas::CanvasOptions ref_opts = opts;
    ref_opts.target = target_ref.value();
    ref_opts.contents = &contents;
    REQUIRE(renderer.draw(scene.world, ref_opts).ok());

    auto fast_img = device->read_texture(target_fast.value());
    auto ref_img = device->read_texture(target_ref.value());
    REQUIRE(fast_img.ok());
    REQUIRE(ref_img.ok());
    REQUIRE(fast_img.value().pixels.size() == ref_img.value().pixels.size());
    int max_diff = 0;
    for (std::size_t i = 0; i < fast_img.value().pixels.size(); ++i) {
        max_diff = std::max(
            max_diff, std::abs(int{fast_img.value().pixels[i]} - int{ref_img.value().pixels[i]}));
    }
    CHECK(max_diff <= 1);

    const auto blend = [](std::array<double, 3> dst, std::array<double, 4> src) {
        return std::array<double, 3>{
            (src[0] * src[3]) + (dst[0] * (1.0 - src[3])),
            (src[1] * src[3]) + (dst[1] * (1.0 - src[3])),
            (src[2] * src[3]) + (dst[2] * (1.0 - src[3])),
        };
    };
    const double a = 128.0 / 255.0;
    std::array<double, 3> want_over_red{0.0, 0.0, 0.0};
    want_over_red = blend(want_over_red, {255.0, 0.0, 0.0, a});
    want_over_red = blend(want_over_red, {0.0, 0.0, 255.0, a});
    const std::size_t at_rb = ((std::size_t{15} * 120) + 65) * 4;
    CHECK(std::abs(int{fast_img.value().pixels[at_rb]} -
                   static_cast<int>(std::lround(want_over_red[0]))) <= 2);
    CHECK(std::abs(int{fast_img.value().pixels[at_rb + 1]} -
                   static_cast<int>(std::lround(want_over_red[1]))) <= 2);
    CHECK(std::abs(int{fast_img.value().pixels[at_rb + 2]} -
                   static_cast<int>(std::lround(want_over_red[2]))) <= 2);

    const std::size_t at_glyph = ((std::size_t{glyph_y} * 120) + glyph_x) * 4;
    const auto g_alpha = static_cast<double>(best_luma) / 255.0;
    std::array<double, 3> want_glyph = blend({0.0, 0.0, 0.0}, {255.0, 0.0, 0.0, a});
    want_glyph = blend(want_glyph, {255.0, 255.0, 255.0, g_alpha});
    want_glyph = blend(want_glyph, {0.0, 0.0, 255.0, a});
    if (glyph_x < 40 && glyph_y < 40) {
        want_glyph = blend(want_glyph, {0.0, 255.0, 0.0, a});
    }
    std::array<double, 3> want_no_glyph = want_over_red;
    if (glyph_x < 40 && glyph_y < 40) {
        want_no_glyph = blend(want_no_glyph, {0.0, 255.0, 0.0, a});
    }
    CHECK(std::abs(int{fast_img.value().pixels[at_glyph]} -
                   static_cast<int>(std::lround(want_glyph[0]))) <= 2);
    CHECK(std::abs(int{fast_img.value().pixels[at_glyph + 1]} -
                   static_cast<int>(std::lround(want_glyph[1]))) <= 2);
    CHECK(std::abs(int{fast_img.value().pixels[at_glyph + 2]} -
                   static_cast<int>(std::lround(want_glyph[2]))) <= 2);
    CHECK(std::abs(int{fast_img.value().pixels[at_glyph + 1]} -
                   static_cast<int>(std::lround(want_no_glyph[1]))) > 10);

    std::array<double, 3> want_over_all = want_over_red;
    want_over_all = blend(want_over_all, {0.0, 255.0, 0.0, a});
    const std::size_t at_tip = ((std::size_t{15} * 120) + 15) * 4;
    CHECK(std::abs(int{fast_img.value().pixels[at_tip]} -
                   static_cast<int>(std::lround(want_over_all[0]))) <= 2);
    CHECK(std::abs(int{fast_img.value().pixels[at_tip + 1]} -
                   static_cast<int>(std::lround(want_over_all[1]))) <= 2);
    CHECK(std::abs(int{fast_img.value().pixels[at_tip + 2]} -
                   static_cast<int>(std::lround(want_over_all[2]))) <= 2);

    std::array<double, 3> want_under_tooltip = want_over_red;
    want_under_tooltip = blend(want_under_tooltip, {0.0, 0.0, 0.0, a});
    const std::size_t at_tooltip = ((std::size_t{55} * 120) + 55) * 4;
    CHECK(std::abs(int{fast_img.value().pixels[at_tooltip]} -
                   static_cast<int>(std::lround(want_under_tooltip[0]))) <= 2);
    CHECK(std::abs(int{fast_img.value().pixels[at_tooltip + 1]} -
                   static_cast<int>(std::lround(want_under_tooltip[1]))) <= 2);
    CHECK(std::abs(int{fast_img.value().pixels[at_tooltip + 2]} -
                   static_cast<int>(std::lround(want_under_tooltip[2]))) <= 2);

    const entt::entity scroll_box = scene.world.find("scroll_box");
    const entt::entity scroll_child = scene.world.find("scroll_child");
    REQUIRE((scroll_box != entt::null));
    REQUIRE((scroll_child != entt::null));
    const ui::Placed* box_placed = built.find(scroll_box);
    REQUIRE(box_placed != nullptr);
    constexpr double kBarX = 111.0;
    constexpr double kBarY = 21.0;
    const std::array<double, 3> want_no_bar = blend({0.0, 0.0, 0.0}, {255.0, 255.0, 0.0, a});
    std::array<double, 3> want_bar = want_no_bar;
    std::array<double, 3> want_bar_early{0.0, 0.0, 0.0};
    std::size_t covering_boxes = 0;
    for (const ui::Box& box : built.over_children.at(scroll_box)) {
        const double x0 = box_placed->position.x + box.position.x;
        const double y0 = box_placed->position.y + box.position.y;
        const double x1 = x0 + box.size.x;
        const double y1 = y0 + box.size.y;
        if (kBarX >= x0 && kBarX < x1 && kBarY >= y0 && kBarY < y1) {
            const std::array<double, 4> src{
                std::round(static_cast<double>(box.style.bg_color.x) * 255.0),
                std::round(static_cast<double>(box.style.bg_color.y) * 255.0),
                std::round(static_cast<double>(box.style.bg_color.z) * 255.0),
                std::round(static_cast<double>(box.style.bg_color.w) * 255.0) / 255.0};
            want_bar = blend(want_bar, src);
            want_bar_early = blend(want_bar_early, src);
            ++covering_boxes;
        }
    }
    want_bar_early = blend(want_bar_early, {255.0, 255.0, 0.0, a});
    REQUIRE(covering_boxes > 0);
    const std::size_t at_bar = ((std::size_t{21} * 120) + 111) * 4;
    CHECK(std::abs(int{fast_img.value().pixels[at_bar]} -
                   static_cast<int>(std::lround(want_bar[0]))) <= 2);
    CHECK(std::abs(int{fast_img.value().pixels[at_bar + 1]} -
                   static_cast<int>(std::lround(want_bar[1]))) <= 2);
    CHECK(std::abs(int{fast_img.value().pixels[at_bar + 2]} -
                   static_cast<int>(std::lround(want_bar[2]))) <= 2);
    CHECK(std::abs(int{fast_img.value().pixels[at_bar + 2]} -
                   static_cast<int>(std::lround(want_bar_early[2]))) > 10);
    CHECK(std::abs(int{fast_img.value().pixels[at_bar + 2]} -
                   static_cast<int>(std::lround(want_no_bar[2]))) > 10);

    const ui::DrawList drawn = ui::draw_calls(built, scene.world, *f, true);
    const std::size_t none = drawn.spans.size();
    std::size_t child_span = none;
    std::size_t bar_span = none;
    for (std::size_t i = 0; i < drawn.spans.size(); ++i) {
        if (drawn.spans[i].entity == scroll_child) {
            child_span = i;
        } else if (drawn.spans[i].entity == scroll_box) {
            bar_span = i;
        }
    }
    REQUIRE(child_span < none);
    REQUIRE(bar_span < none);
    CHECK(bar_span > child_span);
    const ui::DrawSpan& child_entry = drawn.spans[child_span];
    const ui::DrawSpan& bar_entry = drawn.spans[bar_span];
    CHECK((bar_entry.call > child_entry.call ||
           (bar_entry.call == child_entry.call && bar_entry.first > child_entry.first)));

    device->destroy_texture(target_glyph.value());
    device->destroy_texture(target_fast.value());
    device->destroy_texture(target_ref.value());
}
