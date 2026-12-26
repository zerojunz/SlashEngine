#include "devices.hpp"

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/input/input.hpp"
#include "slash/text/text.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace asset = slash::asset;
namespace command = slash::command;
namespace input = slash::input;
namespace json = slash::json;
namespace text = slash::text;
namespace ui = slash::ui;
namespace world = slash::world;
using slash::Vec2;

namespace {

constexpr double kTick = 1.0 / 60.0;

struct MemoryFiles {
    std::map<std::string, std::string, std::less<>> files;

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
                return asset::FileStamp{.modified = 1, .size = it->second.size()};
            },
        };
    }
};

json::Value parse(std::string_view source) {
    auto parsed = json::parse(source);
    REQUIRE_MESSAGE(parsed.ok(), std::string(source));
    return std::move(parsed).value();
}

std::string compact(const json::Value& value) {
    return json::write(value, json::Style::Compact);
}

std::string number(double value) {
    if (value == std::floor(value) && std::abs(value) < 1e15) {
        return std::to_string(static_cast<std::int64_t>(value));
    }
    return compact(json::Value(value));
}
std::string numbers(std::initializer_list<double> values) {
    std::string out = "[";
    for (const double value : values) {
        out += (out.size() > 1 ? "," : "") + number(value);
    }
    return out + "]";
}

std::string point(int x, int y) {
    return "[" + std::to_string(x) + ", " + std::to_string(y) + "]";
}
std::string motion(int x, int y) {
    return R"({"type": "mouse_motion", "position": )" + point(x, y) + "}";
}
std::string click(int x, int y, bool pressed, std::string_view button = "left",
                  bool shift = false) {
    return R"({"type": "mouse_button", "button": ")" + std::string(button) + R"(", "position": )" +
           point(x, y) + ", \"pressed\": " + (pressed ? "true" : "false") +
           (shift ? ", \"shift\": true" : "") + "}";
}
std::string touch(int x, int y, bool pressed) {
    return R"({"type": "screen_touch", "index": 0, "position": )" + point(x, y) +
           ", \"pressed\": " + (pressed ? "true" : "false") + "}";
}
std::string drag(int x, int y, int dx, int dy) {
    return R"({"type": "screen_drag", "index": 0, "position": )" + point(x, y) +
           ", \"relative\": " + point(dx, dy) + "}";
}

struct Gui {
    MemoryFiles files;
    asset::Assets assets{files.source()};
    world::ComponentRegistry components;
    world::World world{components};

    Gui() {
        world::register_builtin_components(components);
        ui::install(world, assets, {.viewport = {400.0F, 300.0F}, .theme = ""});
        input::install(world, input::Map::with_defaults(), {});
    }

    entt::entity create(std::string_view id, std::string_view components_json) {
        const entt::entity entity = world.create(id).value();
        set(id, components_json);
        return entity;
    }

    void set(std::string_view id, std::string_view components_json) {
        const json::Value values = parse(components_json);
        for (const auto& [name, fields] : values.as_object()) {
            std::string path;
            auto assigned = components.find(name)->assign(world, world.find(id), fields, path);
            REQUIRE_MESSAGE(assigned.ok(), assigned.error().message);
        }
    }

    void scroll_box(Vec2 content, std::string_view box_fields = "",
                    std::string_view content_components = R"("ColorFill": {})",
                    std::string_view box_control = "", std::string_view content_control = "") {
        create("content", R"({"Widget": {"custom_minimum_size": )" +
                              numbers({content.x, content.y}) +
                              (content_control.empty() ? "" : ", " + std::string(content_control)) +
                              "}, " + std::string(content_components) + "}");
        create("box", R"({"Widget": {"offset_right": 100, "offset_bottom": 100, )" +
                          (box_control.empty() ? "" : std::string(box_control) + ", ") +
                          R"("children": ["content"]}, "ScrollBox": {)" + std::string(box_fields) +
                          "}}");
    }

    void push(std::string_view event_json) {
        auto parsed = input::parse_event(parse(event_json), input::Use::Event);
        REQUIRE_MESSAGE(parsed.ok(), parsed.error().message);
        input::push(world, std::move(parsed).value());
    }

    std::string send(std::initializer_list<std::string_view> events) {
        for (const std::string_view event : events) {
            push(event);
        }
        return step();
    }
    std::string send(std::string_view event) { return send({event}); }
    std::string wheel(int x, int y, std::string_view button, bool shift = false) {
        return send({click(x, y, true, button, shift), click(x, y, false, button, shift)});
    }

    std::string step() {
        world.step(kTick);
        return events();
    }

    [[nodiscard]] std::string events() const {
        std::string out;
        for (const ui::UiEvent& event : ui::events(world)) {
            if (!out.empty()) {
                out += ", ";
            }
            out += event.kind + " " + event.id;
            if (event.kind == "value_changed") {
                out += " " + number(event.value);
            }
        }
        return out;
    }

    text::Fonts& fonts() { return *ui::fonts(world); }
    ui::Layout layout() { return ui::layout(world, fonts(), ui::settings(world).viewport); }

    [[nodiscard]] std::string scroll(std::string_view id = "box") const {
        const auto& box = world.ecs().get<world::ScrollBox>(world.find(id));
        return numbers(
            {static_cast<double>(box.scroll_horizontal), static_cast<double>(box.scroll_vertical)});
    }

    [[nodiscard]] double value(std::string_view id) const {
        return world.ecs().get<world::ScrollBar>(world.find(id)).value;
    }

    std::string rect(std::string_view id) {
        const ui::Layout placed = layout();
        const ui::Placed* found = placed.find(world.find(id));
        if (found == nullptr) {
            return "none";
        }
        const Vec2 origin = found->transform.apply({0.0F, 0.0F});
        return numbers({origin.x, origin.y, found->size.x, found->size.y});
    }

    static std::string boxes(const std::vector<ui::Box>& list) {
        std::string out;
        for (const ui::Box& box : list) {
            if (box.style.type == ui::StyleBox::Type::Empty) {
                continue;
            }
            if (!out.empty()) {
                out += ", ";
            }
            out += box.style.type == ui::StyleBox::Type::Texture ? box.style.texture : "flat";
            out += " " + numbers({box.position.x, box.position.y, box.size.x, box.size.y});
        }
        return out;
    }
    std::string boxes(std::string_view id) {
        const ui::Layout placed = layout();
        const auto found = placed.boxes.find(world.find(id));
        return found != placed.boxes.end() ? boxes(found->second) : std::string();
    }
    std::string over_children(std::string_view id) {
        const ui::Layout placed = layout();
        const auto found = placed.over_children.find(world.find(id));
        return found != placed.over_children.end() ? boxes(found->second) : std::string();
    }

    static std::string bar(const ui::ScrollBarView& view) {
        if (!view.visible) {
            return "hidden";
        }
        return numbers({view.position.x, view.position.y, view.size.x, view.size.y});
    }
    std::string bars(std::string_view id = "box") {
        const ui::Layout placed = layout();
        const ui::ScrollView& view = placed.scrolls.at(world.find(id));
        return "h " + bar(view.h) + ", v " + bar(view.v);
    }

    std::string grabber_color(std::string_view id) {
        const ui::Layout placed = layout();
        const ui::Box& grabber = placed.boxes.at(world.find(id)).back();
        const slash::Vec4 c = grabber.style.bg_color;
        return numbers({c.x, c.y, c.z, c.w});
    }
};

struct Session {
    world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;

    Session() {
        world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        command::SessionOptions options;
        options.capture_logs = false;
        session = std::make_unique<command::Session>(components, commands, options);
    }

    json::Value ok(std::string_view name, std::string_view params = "{}") const {
        command::Reply reply = session->call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return std::move(reply.value);
    }
};

}

TEST_CASE("a scroll bar sizes its grabber by its page and places it by its value") {
    Gui gui;
    gui.create("bar", R"({"Widget": {"offset_left": 10, "offset_top": 20, "offset_right": 210,
                          "offset_bottom": 32}, "ScrollBar": {"page": 25, "value": 50}})");
    const ui::Layout layout = gui.layout();
    const ui::ScrollBarView& view = layout.scroll_bars.at(gui.world.find("bar"));
    CHECK(view.area == 192.0);
    CHECK(view.grabber_size == 56.0);
    CHECK(view.grabber_offset == 96.0);
    CHECK(view.ratio == 0.5);
    CHECK(gui.boxes("bar") == "flat [0,0,200,12], flat [96,0,56,12]");

    gui.create("h", R"({"Widget": {}, "ScrollBar": {}})");
    gui.create("v", R"({"Widget": {}, "ScrollBar": {"vertical": true}})");
    CHECK(gui.rect("h") == "[0,0,8,8]");
    CHECK(gui.rect("v") == "[0,0,8,8]");
    CHECK(gui.boxes("v") == "flat [0,0,8,8], flat [0,0,8,8]");
    CHECK(ui::control_class(gui.world, gui.world.find("v")) == "VScrollBar");
}

TEST_CASE("clicks page a scroll bar, its grabber drags, and the wheel moves it") {
    Gui gui;
    gui.create("bar", R"({"Widget": {"offset_left": 10, "offset_top": 20, "offset_right": 210,
                          "offset_bottom": 32}, "ScrollBar": {"page": 25, "value": 50}})");
    CHECK(gui.step().empty());
    CHECK(gui.send({click(50, 26, true), click(50, 26, false)}) ==
          "mouse_entered bar, value_changed bar 25, scrolling bar");
    CHECK(gui.send({click(68, 26, true), motion(116, 26)}) ==
          "value_changed bar 50, scrolling bar");
    CHECK(gui.send(click(116, 26, false)).empty());
    CHECK(gui.send({click(200, 26, true), click(200, 26, false)}) ==
          "value_changed bar 75, scrolling bar");
    CHECK(gui.send({click(200, 26, true), click(200, 26, false)}).empty());
    CHECK(gui.wheel(100, 26, "wheel_up") == "value_changed bar 71.875, scrolling bar");
    gui.world.ecs().get<world::ScrollBar>(gui.world.find("bar")).value = 300.0;
    CHECK(gui.step() == "value_changed bar 75");
    CHECK(gui.value("bar") == 75.0);
}

TEST_CASE("a scroll bar's grabber lights up under the pointer and while dragged") {
    Gui gui;
    gui.create("bar", R"({"Widget": {"offset_right": 200, "offset_bottom": 12},
                          "ScrollBar": {"page": 25}})");
    gui.step();
    const std::string normal = gui.grabber_color("bar");
    gui.send(motion(100, 6));
    const std::string highlight = gui.grabber_color("bar");
    CHECK(highlight != normal);
    gui.send(click(20, 6, true));
    const std::string pressed = gui.grabber_color("bar");
    CHECK(pressed != highlight);
    CHECK(pressed != normal);
    gui.send(click(20, 6, false));
    CHECK(gui.grabber_color("bar") == highlight);
    gui.send(motion(300, 200));
    CHECK(gui.grabber_color("bar") == normal);
}

TEST_CASE("a scroll container shows bars when its child doesn't fit, and moves it by its scroll") {
    Gui gui;
    gui.scroll_box({300.0F, 150.0F});
    CHECK(gui.bars() == "h [0,92,92,8], v [92,0,8,92]");
    const ui::Layout layout = gui.layout();
    const ui::ScrollView& view = layout.scrolls.at(gui.world.find("box"));
    CHECK(view.h.page == 92.0);
    CHECK(view.v.page == 92.0);
    CHECK(view.scroll_max == Vec2{208.0F, 58.0F});
    CHECK(view.visible_size == Vec2{92.0F, 92.0F});
    CHECK(gui.rect("content") == "[0,0,300,150]");
    gui.set("box", R"({"ScrollBox": {"scroll_horizontal": 30, "scroll_vertical": 40}})");
    CHECK(gui.rect("content") == "[-30,-40,300,150]");
    CHECK_FALSE(gui.over_children("box").empty());
}

TEST_CASE("scroll modes hide, show and keep room for the bars") {
    SUBCASE("a child that fits needs no bars") {
        Gui gui;
        gui.scroll_box({80.0F, 60.0F});
        CHECK(gui.bars() == "h hidden, v hidden");
    }
    SUBCASE("always shows a bar, and never hides one that would show") {
        Gui gui;
        gui.scroll_box({80.0F, 150.0F},
                       R"("horizontal_scroll_mode": "always", "vertical_scroll_mode": "never")");
        CHECK(gui.bars() == "h [0,92,100,8], v hidden");
    }
    SUBCASE("reserve keeps the bar's room even while it is hidden") {
        Gui gui;
        gui.scroll_box({80.0F, 60.0F}, R"("vertical_scroll_mode": "reserve")", R"("ColorFill": {})",
                       "", R"("size_flags_horizontal": "expand_fill")");
        CHECK(gui.bars() == "h hidden, v hidden");
        CHECK(gui.rect("content") == "[0,0,92,60]");
    }
    SUBCASE("disabled takes the child's whole size into its own minimum") {
        Gui gui;
        gui.scroll_box({300.0F, 150.0F}, R"("horizontal_scroll_mode": "disabled")");
        CHECK(gui.rect("box") == "[0,0,308,100]");
        CHECK(gui.bars() == "h hidden, v [300,0,8,100]");
    }
    SUBCASE("right to left, the vertical bar goes on the left and the child after it") {
        Gui gui;
        gui.scroll_box({300.0F, 150.0F}, "", R"("ColorFill": {})", R"("layout_direction": "rtl")");
        CHECK(gui.bars() == "h [8,92,92,8], v [0,0,8,92]");
        CHECK(gui.rect("content") == "[308,0,300,150]");
    }
}

TEST_CASE("the wheel scrolls a scroll container an eighth of a page, Shift sideways") {
    Gui gui;
    gui.scroll_box({300.0F, 150.0F});
    gui.step();
    gui.wheel(50, 50, "wheel_down");
    CHECK(gui.scroll() == "[0,11]");
    gui.wheel(50, 50, "wheel_down");
    CHECK(gui.scroll() == "[0,23]");
    gui.wheel(50, 50, "wheel_down", true);
    CHECK(gui.scroll() == "[11,23]");
    gui.wheel(50, 50, "wheel_right");
    CHECK(gui.scroll() == "[23,23]");
    gui.wheel(50, 50, "wheel_up");
    CHECK(gui.scroll() == "[23,11]");
    CHECK(gui.rect("content") == "[-23,-11,300,150]");
    gui.set("box", R"({"ScrollBox": {"scroll_horizontal_by_default": true}})");
    gui.wheel(50, 50, "wheel_up");
    CHECK(gui.scroll() == "[11,11]");
    gui.wheel(50, 50, "wheel_up", true);
    CHECK(gui.scroll() == "[11,0]");
}

TEST_CASE("a wheel turn a scroll container can't take goes on to the one around it") {
    Gui gui;
    gui.create("inner_content",
               R"({"Widget": {"custom_minimum_size": [80, 200]}, "ColorFill": {}})");
    gui.create("inner", R"({"Widget": {"custom_minimum_size": [92, 100],
                            "children": ["inner_content"]}, "ScrollBox": {}})");
    gui.create("spacer", R"({"Widget": {"custom_minimum_size": [80, 200]}})");
    gui.create("column", R"({"Widget": {"children": ["inner", "spacer"]},
                             "StackBox": {"vertical": true}})");
    gui.create("outer", R"({"Widget": {"offset_right": 100, "offset_bottom": 100,
                            "children": ["column"]}, "ScrollBox": {}})");
    gui.step();
    gui.wheel(40, 40, "wheel_down");
    CHECK(gui.scroll("inner") == "[0,12]");
    CHECK(gui.scroll("outer") == "[0,0]");
    gui.set("inner", R"({"ScrollBox": {"scroll_vertical": 100}})");
    gui.wheel(40, 40, "wheel_down");
    CHECK(gui.scroll("inner") == "[0,100]");
    CHECK(gui.scroll("outer") == "[0,12]");
}

TEST_CASE("a scroll container's bars page and drag it") {
    Gui gui;
    gui.scroll_box({300.0F, 150.0F});
    gui.step();
    gui.send({click(96, 80, true), click(96, 80, false)});
    CHECK(gui.scroll() == "[0,58]");
    gui.set("box", R"({"ScrollBox": {"scroll_vertical": 0}})");
    gui.step();
    gui.send({click(96, 10, true), motion(96, 31)});
    CHECK(gui.scroll() == "[0,37]");
    gui.send(click(96, 31, false));
    CHECK(gui.rect("content") == "[0,-37,300,150]");
}

TEST_CASE("a finger drags a scroll container past its deadzone, and it glides when let go") {
    Gui gui;
    gui.scroll_box({300.0F, 150.0F}, R"("scroll_deadzone": 10)", R"("ColorFill": {})", "",
                   R"("mouse_filter": "pass")");
    gui.step();
    CHECK(gui.send(touch(50, 50, true)) == "mouse_entered box, mouse_entered content");
    CHECK(gui.send(drag(50, 45, 0, -5)).empty());
    CHECK(gui.scroll() == "[0,0]");
    CHECK(gui.send(drag(50, 30, 0, -15)) == "scroll_started box");
    CHECK(gui.scroll() == "[0,15]");
    CHECK(gui.send(touch(50, 30, false)).empty());
    CHECK(gui.scroll() == "[0,30]");
    CHECK(gui.step().empty());
    CHECK(gui.scroll() == "[0,44]");
    CHECK(gui.step() == "scroll_ended box");
    CHECK(gui.scroll() == "[0,58]");
}

TEST_CASE("a touch on a control that stops the pointer doesn't drag the scroll container") {
    Gui gui;
    gui.scroll_box({300.0F, 150.0F});
    gui.step();
    gui.send(touch(50, 50, true));
    CHECK(gui.send(drag(50, 20, 0, -30)).empty());
    CHECK(gui.scroll() == "[0,0]");
}

TEST_CASE("follow_focus scrolls a control that gets focus into view") {
    Gui gui;
    std::string children;
    for (int i = 0; i < 6; ++i) {
        const std::string id = "b" + std::to_string(i);
        gui.create(id, R"({"Widget": {"custom_minimum_size": [80, 40]}, "Button": {}})");
        children += (children.empty() ? "\"" : ", \"") + id + "\"";
    }
    gui.create("list", R"({"Widget": {"children": [)" + children + R"(]},
                           "StackBox": {"vertical": true}})");
    gui.create("box", R"({"Widget": {"offset_right": 100, "offset_bottom": 100,
                          "children": ["list"]}, "ScrollBox": {"follow_focus": true}})");
    gui.step();
    REQUIRE(ui::grab_focus(gui.world, gui.world.find("b4")));
    gui.step();
    CHECK(gui.scroll() == "[0,116]");
    CHECK(gui.rect("b4") == "[0,60,80,40]");
    REQUIRE(ui::grab_focus(gui.world, gui.world.find("b1")));
    gui.step();
    CHECK(gui.scroll() == "[0,44]");
    gui.set("box", R"({"ScrollBox": {"follow_focus": false}})");
    REQUIRE(ui::grab_focus(gui.world, gui.world.find("b5")));
    gui.step();
    CHECK(gui.scroll() == "[0,44]");
}

TEST_CASE("draw_focus_border draws the focus style over the children while one has focus") {
    Gui gui;
    gui.scroll_box({80.0F, 60.0F}, R"("draw_focus_border": true)", R"("Button": {})");
    gui.step();
    CHECK(gui.over_children("box").empty());
    REQUIRE(ui::grab_focus(gui.world, gui.world.find("content")));
    CHECK_FALSE(gui.over_children("box").empty());
}

TEST_CASE("a clip cuts a control's drawing and the clicks its children get at its rect") {
    Gui gui;
    gui.scroll_box({300.0F, 150.0F}, "", R"("Button": {"text": "Wide"})");
    gui.step();
    const ui::Layout layout = gui.layout();
    const ui::Placed* content = layout.find(gui.world.find("content"));
    REQUIRE(content->clip.has_value());
    CHECK(*content->clip == slash::Vec4{0.0F, 0.0F, 100.0F, 100.0F});
    const ui::DrawList drawn = ui::draw_calls(layout, gui.world, gui.fonts());
    float right = 0.0F;
    for (const ui::DrawSpan& span : drawn.spans) {
        if (span.entity != gui.world.find("content")) {
            continue;
        }
        const auto& vertices = drawn.calls[span.call].vertices;
        for (std::size_t i = span.first; i < span.first + span.count; ++i) {
            right = std::max(right, vertices[i].x);
        }
    }
    CHECK(right == 100.0F);
    const auto uncut = std::ranges::find_if(drawn.uncut, [&](const ui::UncutDraw& each) {
        return each.entity == gui.world.find("content");
    });
    REQUIRE(uncut != drawn.uncut.end());
    CHECK(drawn.spans.back().entity == gui.world.find("box"));
    CHECK(gui.send({click(150, 50, true), click(150, 50, false)}).empty());
    CHECK(gui.send({click(50, 50, true), click(50, 50, false)}) ==
          "mouse_entered content, focus_entered content, button_down content, pressed content, "
          "button_up content");
}

TEST_CASE("clip_contents clips any control") {
    Gui gui;
    gui.create("inside",
               R"({"Widget": {"offset_left": 20, "offset_right": 120, "offset_bottom": 10},
                             "ColorFill": {}})");
    gui.create("frame", R"({"Widget": {"offset_right": 50, "offset_bottom": 50,
                            "clip_contents": true, "children": ["inside"]}})");
    const ui::Layout layout = gui.layout();
    CHECK(*layout.find(gui.world.find("inside"))->clip == slash::Vec4{0.0F, 0.0F, 50.0F, 50.0F});
    CHECK(layout.find(gui.world.find("frame"))->clips);
}

TEST_CASE("a scroll set from outside is kept in range and written back in whole pixels") {
    Gui gui;
    gui.scroll_box({300.0F, 150.0F});
    gui.set("box", R"({"ScrollBox": {"scroll_horizontal": -20, "scroll_vertical": 9999}})");
    gui.step();
    CHECK(gui.scroll() == "[0,58]");
}

TEST_CASE("ui.layout reports scrolls and clips, and frame.summary what clips cut away") {
    const Session session;
    session.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "top", "components": {
            "Widget": {"custom_minimum_size": [80, 40]}, "Label": {"text": "Top"}}}},
        {"command": "entity.create", "params": {"id": "bottom", "components": {
            "Widget": {"custom_minimum_size": [80, 40]}, "Label": {"text": "Bottom"}}}},
        {"command": "entity.create", "params": {"id": "list", "components": {
            "Widget": {"children": ["top", "bottom"],
                        "theme_override_constants": {"separation": 200}},
            "StackBox": {"vertical": true}}}},
        {"command": "entity.create", "params": {"id": "box", "components": {
            "Widget": {"offset_right": 100, "offset_bottom": 100, "children": ["list"]},
            "ScrollBox": {}}}},
        {"command": "entity.create", "params": {"id": "bar", "components": {
            "Widget": {"offset_left": 200, "offset_right": 400, "offset_bottom": 12},
            "ScrollBar": {"page": 50, "value": 25}}}}]})");
    session.ok("step", R"({"ticks": 1})");
    CHECK(compact(session.ok("ui.layout", R"({"ids": ["box", "top", "bottom", "bar"]})")) ==
          R"({"controls":[{"id":"box","rect":[0,0,100,100],"scroll":[0,0],)"
          R"("scroll_bars":["vertical"],"scroll_max":[0,180]},)"
          R"({"id":"top","lines":["Top"],"rect":[0,0,80,40]},)"
          R"({"clipped":true,"id":"bottom","lines":["Bottom"],"rect":[0,240,80,40]},)"
          R"({"id":"bar","ratio":0.25,"rect":[200,0,200,12],"value":25}],"viewport":[1280,720]})");
    const json::Value summary = session.ok("frame.summary", R"({"ids": ["top", "bottom"]})");
    CHECK(compact(*summary.find("clipped")) == R"(["bottom"])");
}

namespace {

class ScissorTrackingDevice final : public slash::render::RenderDevice {
public:
    explicit ScissorTrackingDevice(std::unique_ptr<slash::render::RenderDevice> inner)
        : inner_(std::move(inner)) {}

    std::vector<std::array<std::int32_t, 4>> scissors;
    std::vector<slash::render::TextureId> first_pass_textures;
    slash::render::TextureId final_target = slash::render::TextureId::None;
    bool in_intermediate = false;
    bool zero_texture_size = false;

    [[nodiscard]] slash::render::Backend backend() const override { return inner_->backend(); }
    [[nodiscard]] bool supports(slash::render::TextureFormat format) const override {
        return inner_->supports(format);
    }
    slash::Result<slash::render::TextureId>
    create_texture(const slash::render::TextureDesc& desc,
                   std::span<const std::uint8_t> texels = {}) override {
        return inner_->create_texture(desc, texels);
    }
    slash::Result<void> update_texture(slash::render::TextureId texture,
                                       std::span<const std::uint8_t> texels) override {
        return inner_->update_texture(texture, texels);
    }
    slash::Result<void> update_texture_region(slash::render::TextureId texture, std::uint32_t x,
                                              std::uint32_t y, std::uint32_t width,
                                              std::uint32_t height,
                                              std::span<const std::uint8_t> texels) override {
        return inner_->update_texture_region(texture, x, y, width, height, texels);
    }
    void destroy_texture(slash::render::TextureId texture) override {
        inner_->destroy_texture(texture);
    }
    slash::Result<slash::render::ShaderId>
    create_shader(const slash::render::CompiledShader& shader) override {
        return inner_->create_shader(shader);
    }
    void destroy_shader(slash::render::ShaderId shader) override { inner_->destroy_shader(shader); }
    slash::Result<slash::render::ParticlesId> create_particles(std::uint32_t amount,
                                                               std::uint32_t trail) override {
        return inner_->create_particles(amount, trail);
    }
    void destroy_particles(slash::render::ParticlesId particles) override {
        inner_->destroy_particles(particles);
    }
    slash::Result<void>
    process_particle_chain(std::span<const slash::render::ParticleRun> chain) override {
        return inner_->process_particle_chain(chain);
    }
    slash::Result<void> draw_particles(slash::render::ParticlesId particles,
                                       slash::render::TextureId texture,
                                       const slash::render::ParticleDraw& look,
                                       const slash::render::Material& material) override {
        return inner_->draw_particles(particles, texture, look, material);
    }
    slash::Result<std::vector<slash::render::Particle>>
    read_particles(slash::render::ParticlesId particles) override {
        return inner_->read_particles(particles);
    }
    slash::Result<slash::render::MeshId>
    create_mesh(std::span<const slash::render::Vertex3D> vertices,
                std::span<const std::uint32_t> indices,
                std::span<const std::span<const std::uint32_t>> lods,
                std::span<const float> lod_distances) override {
        return inner_->create_mesh(vertices, indices, lods, lod_distances);
    }
    slash::Result<void> update_mesh(slash::render::MeshId mesh,
                                    std::span<const slash::render::Vertex3D> vertices) override {
        return inner_->update_mesh(mesh, vertices);
    }
    slash::Result<void> update_mesh_indices(slash::render::MeshId mesh,
                                            std::span<const std::uint32_t> indices) override {
        return inner_->update_mesh_indices(mesh, indices);
    }
    void destroy_mesh(slash::render::MeshId mesh) override { inner_->destroy_mesh(mesh); }
    slash::Result<bool> begin_frame(const slash::render::Frame& frame) override {
        in_intermediate = final_target != slash::render::TextureId::None &&
                          frame.target != final_target &&
                          frame.target != slash::render::TextureId::None;
        return inner_->begin_frame(frame);
    }
    slash::Result<void> draw(slash::render::TextureId texture,
                             std::span<const slash::render::Vertex2D> vertices,
                             const slash::render::Material& material) override {
        if (material.scissor) {
            scissors.push_back(*material.scissor);
        }
        if (in_intermediate) {
            first_pass_textures.push_back(texture);
        }
        return inner_->draw(texture, vertices, material);
    }
    slash::Result<void> draw_mesh(slash::render::MeshId mesh, const slash::render::Mat4& transform,
                                  const slash::render::Material3D& material, std::uint32_t layers,
                                  slash::render::ShadowCasting shadows,
                                  const std::optional<slash::render::Mat4>& previous,
                                  std::uint32_t lod, float lod_bias) override {
        return inner_->draw_mesh(mesh, transform, material, layers, shadows, previous, lod,
                                 lod_bias);
    }
    slash::Result<void> end_frame() override { return inner_->end_frame(); }
    slash::Result<slash::render::Image> read_texture(slash::render::TextureId texture) override {
        return inner_->read_texture(texture);
    }
    slash::render::VsyncMode set_vsync(slash::render::VsyncMode mode) override {
        return inner_->set_vsync(mode);
    }
    [[nodiscard]] slash::render::VsyncMode vsync() const override { return inner_->vsync(); }
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t>
    texture_size(slash::render::TextureId texture) const override {
        if (zero_texture_size) {
            return {0, 0};
        }
        return inner_->texture_size(texture);
    }
    [[nodiscard]] slash::render::Stats stats() const override { return inner_->stats(); }

private:
    std::unique_ptr<slash::render::RenderDevice> inner_;
};

bool has_lit_pixel(const slash::render::Image& img) {
    for (std::size_t i = 0; i + 3 < img.pixels.size(); i += 4) {
        if (img.pixels[i] > 0 || img.pixels[i + 1] > 0 || img.pixels[i + 2] > 0) {
            return true;
        }
    }
    return false;
}

}

TEST_CASE("hardware scissor UI scrolling matches CPU clipping across backends and DPR") {
    std::map<float, std::vector<std::uint8_t>> hw_reference;
    for (auto& raw_device : slash::test::drawing_devices()) {
        ScissorTrackingDevice device(std::move(raw_device));
        CAPTURE(slash::render::backend_name(device.backend()));
        for (const float dpr : {1.0F, 1.5F}) {
            CAPTURE(dpr);
            constexpr std::uint32_t kViewW = 120;
            constexpr std::uint32_t kViewH = 100;
            const auto pixel_w =
                static_cast<std::uint32_t>(std::lround(static_cast<float>(kViewW) * dpr));
            const auto pixel_h =
                static_cast<std::uint32_t>(std::lround(static_cast<float>(kViewH) * dpr));

            Gui gui;
            ui::set_viewport(gui.world, {static_cast<float>(kViewW), static_cast<float>(kViewH)});
            gui.create("sibling",
                       R"({"Widget": {"offset_left": 92, "offset_top": 12,
                                      "offset_right": 112, "offset_bottom": 42},
                           "ColorFill": {"color": [0.2, 0.8, 0.3, 1.0]}})");
            gui.create("marker",
                       R"({"Widget": {"offset_left": 20, "offset_top": 20,
                                      "offset_right": 44, "offset_bottom": 36},
                           "ColorFill": {"color": [0.1, 0.5, 1.0, 1.0]}})");
            gui.create("inside",
                       R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                      "offset_right": 180, "offset_bottom": 160,
                                      "custom_minimum_size": [180, 160],
                                      "children": ["marker"]},
                           "ColorFill": {"color": [0.9, 0.2, 0.3, 1.0]}})");
            gui.create("inner_scroll",
                       R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                      "offset_right": 90, "offset_bottom": 80,
                                      "custom_minimum_size": [90, 80],
                                      "children": ["inside"]},
                           "ScrollBox": {"scroll_vertical": 11}})");
            gui.create("outer_scroll",
                       R"({"Widget": {"offset_left": 17, "offset_top": 13,
                                      "offset_right": 83, "offset_bottom": 57,
                                      "children": ["inner_scroll"]},
                           "ScrollBox": {"scroll_horizontal": 7, "scroll_vertical": 5}})");
            gui.step();

            const ui::Layout built =
                ui::layout(gui.world, *ui::fonts(gui.world),
                           {static_cast<float>(kViewW), static_cast<float>(kViewH)});
            const ui::DrawList hw_list =
                ui::draw_calls(built, gui.world, *ui::fonts(gui.world), false);
            CHECK(hw_list.uncut.empty());

            auto target_hw = device.create_texture({.width = pixel_w,
                                                    .height = pixel_h,
                                                    .filter = slash::render::Filter::Nearest,
                                                    .render_target = true});
            auto target_cpu = device.create_texture({.width = pixel_w,
                                                     .height = pixel_h,
                                                     .filter = slash::render::Filter::Nearest,
                                                     .render_target = true});
            REQUIRE(target_hw.ok());
            REQUIRE(target_cpu.ok());

            slash::canvas::CanvasRenderer renderer(device, gui.assets);
            slash::canvas::CanvasOptions opts_hw;
            opts_hw.target = target_hw.value();
            opts_hw.width = static_cast<float>(kViewW);
            opts_hw.height = static_cast<float>(kViewH);
            opts_hw.pixel_width = pixel_w;
            opts_hw.pixel_height = pixel_h;
            opts_hw.clear = {0.0F, 0.0F, 0.0F, 1.0F};
            device.scissors.clear();
            REQUIRE(renderer.draw(gui.world, opts_hw).ok());
            CHECK_FALSE(device.scissors.empty());

            slash::canvas::FrameContents contents;
            slash::canvas::CanvasOptions opts_cpu = opts_hw;
            opts_cpu.target = target_cpu.value();
            opts_cpu.contents = &contents;
            device.scissors.clear();
            REQUIRE(renderer.draw(gui.world, opts_cpu).ok());
            CHECK(device.scissors.empty());

            auto img_hw = device.read_texture(target_hw.value());
            auto img_cpu = device.read_texture(target_cpu.value());
            REQUIRE(img_hw.ok());
            REQUIRE(img_cpu.ok());
            CHECK(has_lit_pixel(img_hw.value()));
            const auto max_diff = [&]() -> int {
                const auto& a = img_hw.value().pixels;
                const auto& b = img_cpu.value().pixels;
                if (a.size() != b.size()) {
                    return 255;
                }
                int worst = 0;
                for (std::size_t i = 0; i < a.size(); ++i) {
                    worst =
                        std::max(worst, std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])));
                }
                return worst;
            }();
            CHECK(max_diff <= 1);
            if (const auto ref = hw_reference.find(dpr); ref == hw_reference.end()) {
                hw_reference.emplace(dpr, img_hw.value().pixels);
            } else {
                int ref_worst = 0;
                for (std::size_t i = 0; i < img_hw.value().pixels.size(); ++i) {
                    ref_worst =
                        std::max(ref_worst, std::abs(static_cast<int>(img_hw.value().pixels[i]) -
                                                     static_cast<int>(ref->second[i])));
                }
                CHECK(ref_worst <= 1);
            }

            const auto px_at = [](const slash::render::Image& img, std::uint32_t x,
                                  std::uint32_t y) {
                const std::size_t off = (static_cast<std::size_t>(y) * img.width + x) * 4;
                return std::array<std::uint8_t, 4>{img.pixels[off], img.pixels[off + 1],
                                                   img.pixels[off + 2], img.pixels[off + 3]};
            };
            const auto sx = static_cast<std::uint32_t>(std::lround(100.0F * dpr));
            const auto sy = static_cast<std::uint32_t>(std::lround(25.0F * dpr));
            const auto mx = static_cast<std::uint32_t>(std::lround(40.0F * dpr));
            const auto my = static_cast<std::uint32_t>(std::lround(20.0F * dpr));
            const auto sibling_before = px_at(img_hw.value(), sx, sy);
            const auto feature_before = px_at(img_hw.value(), mx, my);
            CHECK(sibling_before[1] > 180);
            CHECK(feature_before[2] > 200);

            const entt::entity inner = gui.world.find("inner_scroll");
            REQUIRE((inner != entt::null));
            gui.world.ecs().get<world::ScrollBox>(inner).scroll_vertical = 27;
            gui.step();
            device.scissors.clear();
            REQUIRE(renderer.draw(gui.world, opts_hw).ok());
            CHECK_FALSE(device.scissors.empty());
            auto img_scrolled = device.read_texture(target_hw.value());
            REQUIRE(img_scrolled.ok());
            const auto sibling_after = px_at(img_scrolled.value(), sx, sy);
            const auto feature_after = px_at(img_scrolled.value(), mx, my);
            CHECK(sibling_after == sibling_before);
            CHECK(feature_after[0] > 180);
            CHECK(feature_after[2] < 120);

            device.destroy_texture(target_hw.value());
            device.destroy_texture(target_cpu.value());
        }
    }
}

TEST_CASE("target-only and mismatched-size UI draws clip accurately") {
    constexpr std::uint32_t kViewW = 120;
    constexpr std::uint32_t kViewH = 80;

    Gui gui;
    ui::set_viewport(gui.world, {static_cast<float>(kViewW), static_cast<float>(kViewH)});
    gui.create("inside",
               R"({"Widget": {"offset_left": 0, "offset_top": 0,
                              "offset_right": 140, "offset_bottom": 100},
                   "ColorFill": {"color": [1.0, 0.25, 0.25, 1.0]}})");
    gui.create("frame",
               R"({"Widget": {"offset_left": 17, "offset_top": 13,
                              "offset_right": 83, "offset_bottom": 57,
                              "clip_contents": true, "children": ["inside"]}})");
    gui.step();

    auto device = slash::render::create_software_device();
    auto target_hw = device->create_texture({.width = kViewW,
                                             .height = kViewH,
                                             .filter = slash::render::Filter::Nearest,
                                             .render_target = true});
    auto target_cpu = device->create_texture({.width = kViewW,
                                              .height = kViewH,
                                              .filter = slash::render::Filter::Nearest,
                                              .render_target = true});
    REQUIRE(target_hw.ok());
    REQUIRE(target_cpu.ok());

    slash::canvas::CanvasRenderer renderer(*device, gui.assets);
    slash::canvas::CanvasOptions opts_only;
    opts_only.target = target_hw.value();
    opts_only.clear = {0.0F, 0.0F, 0.0F, 1.0F};
    REQUIRE(renderer.draw(gui.world, opts_only).ok());

    slash::canvas::FrameContents contents;
    slash::canvas::CanvasOptions opts_cpu = opts_only;
    opts_cpu.target = target_cpu.value();
    opts_cpu.contents = &contents;
    REQUIRE(renderer.draw(gui.world, opts_cpu).ok());

    auto img_hw = device->read_texture(target_hw.value());
    auto img_cpu = device->read_texture(target_cpu.value());
    REQUIRE(img_hw.ok());
    REQUIRE(img_cpu.ok());
    CHECK(img_hw.value().pixels == img_cpu.value().pixels);
    const auto pixel_r = [](const slash::render::Image& img, std::uint32_t x, std::uint32_t y) {
        return img.pixels[(static_cast<std::size_t>(y) * img.width + x) * 4];
    };
    CHECK(pixel_r(img_hw.value(), 40, 30) > 200);
    CHECK(pixel_r(img_hw.value(), 10, 30) == 0);
    CHECK(pixel_r(img_hw.value(), 95, 30) == 0);

    constexpr std::uint32_t kScaledW = 180;
    constexpr std::uint32_t kScaledH = 120;
    for (auto& raw_device : slash::test::drawing_devices()) {
        ScissorTrackingDevice tracked(std::move(raw_device));
        CAPTURE(slash::render::backend_name(tracked.backend()));
        auto scaled_hw = tracked.create_texture({.width = kScaledW,
                                                 .height = kScaledH,
                                                 .filter = slash::render::Filter::Nearest,
                                                 .render_target = true});
        auto scaled_cpu = tracked.create_texture({.width = kScaledW,
                                                  .height = kScaledH,
                                                  .filter = slash::render::Filter::Nearest,
                                                  .render_target = true});
        REQUIRE(scaled_hw.ok());
        REQUIRE(scaled_cpu.ok());

        slash::canvas::CanvasRenderer tracked_renderer(tracked, gui.assets);
        slash::canvas::CanvasOptions opts_scaled;
        opts_scaled.target = scaled_hw.value();
        opts_scaled.width = static_cast<float>(kViewW);
        opts_scaled.height = static_cast<float>(kViewH);
        opts_scaled.clear = {0.0F, 0.0F, 0.0F, 1.0F};
        tracked.scissors.clear();
        REQUIRE(tracked_renderer.draw(gui.world, opts_scaled).ok());
        REQUIRE_FALSE(tracked.scissors.empty());
        const std::array<std::int32_t, 4> expected_scissor{25, 19, 99, 66};
        CHECK(tracked.scissors.front() == expected_scissor);

        slash::canvas::FrameContents scaled_contents;
        slash::canvas::CanvasOptions opts_scaled_cpu = opts_scaled;
        opts_scaled_cpu.target = scaled_cpu.value();
        opts_scaled_cpu.contents = &scaled_contents;
        tracked.scissors.clear();
        REQUIRE(tracked_renderer.draw(gui.world, opts_scaled_cpu).ok());
        CHECK(tracked.scissors.empty());

        auto scaled_img_hw = tracked.read_texture(scaled_hw.value());
        auto scaled_img_cpu = tracked.read_texture(scaled_cpu.value());
        REQUIRE(scaled_img_hw.ok());
        REQUIRE(scaled_img_cpu.ok());
        CHECK(scaled_img_hw.value().pixels == scaled_img_cpu.value().pixels);
        CHECK(pixel_r(scaled_img_hw.value(), 24, 50) == 0);
        CHECK(pixel_r(scaled_img_hw.value(), 25, 50) > 200);
        CHECK(pixel_r(scaled_img_hw.value(), 123, 50) > 200);
        CHECK(pixel_r(scaled_img_hw.value(), 124, 50) == 0);
        CHECK(pixel_r(scaled_img_hw.value(), 60, 18) == 0);
        CHECK(pixel_r(scaled_img_hw.value(), 60, 19) > 200);
        CHECK(pixel_r(scaled_img_hw.value(), 60, 84) > 200);
        CHECK(pixel_r(scaled_img_hw.value(), 60, 85) == 0);

        tracked.destroy_texture(scaled_hw.value());
        tracked.destroy_texture(scaled_cpu.value());
    }

    {
        ScissorTrackingDevice unknown_size(slash::render::create_software_device());
        unknown_size.zero_texture_size = true;
        auto unknown_hw = unknown_size.create_texture({.width = kScaledW,
                                                       .height = kScaledH,
                                                       .filter = slash::render::Filter::Nearest,
                                                       .render_target = true});
        auto unknown_cpu = unknown_size.create_texture({.width = kScaledW,
                                                        .height = kScaledH,
                                                        .filter = slash::render::Filter::Nearest,
                                                        .render_target = true});
        REQUIRE(unknown_hw.ok());
        REQUIRE(unknown_cpu.ok());

        slash::canvas::CanvasRenderer unknown_renderer(unknown_size, gui.assets);
        slash::canvas::CanvasOptions opts_unknown;
        opts_unknown.target = unknown_hw.value();
        opts_unknown.width = static_cast<float>(kViewW);
        opts_unknown.height = static_cast<float>(kViewH);
        opts_unknown.clear = {0.0F, 0.0F, 0.0F, 1.0F};
        unknown_size.scissors.clear();
        REQUIRE(unknown_renderer.draw(gui.world, opts_unknown).ok());
        CHECK(unknown_size.scissors.empty());

        slash::canvas::FrameContents unknown_contents;
        slash::canvas::CanvasOptions opts_unknown_cpu = opts_unknown;
        opts_unknown_cpu.target = unknown_cpu.value();
        opts_unknown_cpu.contents = &unknown_contents;
        REQUIRE(unknown_renderer.draw(gui.world, opts_unknown_cpu).ok());

        auto unknown_img_hw = unknown_size.read_texture(unknown_hw.value());
        auto unknown_img_cpu = unknown_size.read_texture(unknown_cpu.value());
        REQUIRE(unknown_img_hw.ok());
        REQUIRE(unknown_img_cpu.ok());
        CHECK(unknown_img_hw.value().pixels == unknown_img_cpu.value().pixels);
        CHECK(pixel_r(unknown_img_hw.value(), 25, 50) > 200);
        CHECK(pixel_r(unknown_img_hw.value(), 123, 50) > 200);
        CHECK(pixel_r(unknown_img_hw.value(), 124, 50) == 0);

        unknown_size.destroy_texture(unknown_hw.value());
        unknown_size.destroy_texture(unknown_cpu.value());
    }

    {
        auto partial_hw = device->create_texture({.width = kScaledW,
                                                  .height = kScaledH,
                                                  .filter = slash::render::Filter::Nearest,
                                                  .render_target = true});
        auto partial_cpu = device->create_texture({.width = kScaledW,
                                                   .height = kScaledH,
                                                   .filter = slash::render::Filter::Nearest,
                                                   .render_target = true});
        REQUIRE(partial_hw.ok());
        REQUIRE(partial_cpu.ok());

        slash::canvas::CanvasOptions opts_partial;
        opts_partial.target = partial_hw.value();
        opts_partial.width = static_cast<float>(kViewW);
        opts_partial.height = 0.0F;
        opts_partial.clear = {0.0F, 0.0F, 0.0F, 1.0F};
        REQUIRE(renderer.draw(gui.world, opts_partial).ok());

        slash::canvas::FrameContents partial_contents;
        slash::canvas::CanvasOptions opts_partial_cpu = opts_partial;
        opts_partial_cpu.target = partial_cpu.value();
        opts_partial_cpu.contents = &partial_contents;
        REQUIRE(renderer.draw(gui.world, opts_partial_cpu).ok());

        auto partial_img_hw = device->read_texture(partial_hw.value());
        auto partial_img_cpu = device->read_texture(partial_cpu.value());
        REQUIRE(partial_img_hw.ok());
        REQUIRE(partial_img_cpu.ok());
        CHECK(partial_img_hw.value().pixels == partial_img_cpu.value().pixels);
        CHECK(pixel_r(partial_img_hw.value(), 82, 30) > 200);
        CHECK(pixel_r(partial_img_hw.value(), 83, 30) == 0);
        CHECK(pixel_r(partial_img_hw.value(), 123, 30) == 0);

        device->destroy_texture(partial_hw.value());
        device->destroy_texture(partial_cpu.value());
    }

    device->destroy_texture(target_hw.value());
    device->destroy_texture(target_cpu.value());
}

TEST_CASE("conflicting pixel hints never corrupt direct texture target UI scissors") {
    constexpr std::uint32_t kW = 32;
    constexpr std::uint32_t kH = 16;

    Gui gui;
    ui::set_viewport(gui.world, {static_cast<float>(kW), static_cast<float>(kH)});
    gui.create("red_left", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                          "offset_right": 2, "offset_bottom": 16},
                               "ColorFill": {"color": [1.0, 0.0, 0.0, 1.0]}})");
    gui.create("blue_wide", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                           "offset_right": 60, "offset_bottom": 16},
                                "ColorFill": {"color": [0.0, 0.0, 1.0, 1.0]}})");
    gui.create("clip_parent", R"({"Widget": {"offset_left": 4, "offset_top": 0,
                                             "offset_right": 16, "offset_bottom": 16,
                                             "clip_contents": true,
                                             "children": ["blue_wide"]}})");
    gui.create("red_right", R"({"Widget": {"offset_left": 20, "offset_top": 0,
                                           "offset_right": 28, "offset_bottom": 16},
                                "ColorFill": {"color": [1.0, 0.0, 0.0, 1.0]}})");
    gui.step();

    for (auto& raw_device : slash::test::drawing_devices()) {
        ScissorTrackingDevice device(std::move(raw_device));
        CAPTURE(slash::render::backend_name(device.backend()));
        for (const std::uint32_t hint_w : {std::uint32_t{64}, std::uint32_t{16}}) {
            CAPTURE(hint_w);
            auto target_hw = device.create_texture({.width = kW,
                                                    .height = kH,
                                                    .filter = slash::render::Filter::Nearest,
                                                    .render_target = true});
            auto target_cpu = device.create_texture({.width = kW,
                                                     .height = kH,
                                                     .filter = slash::render::Filter::Nearest,
                                                     .render_target = true});
            REQUIRE(target_hw.ok());
            REQUIRE(target_cpu.ok());

            slash::canvas::CanvasRenderer renderer(device, gui.assets);
            slash::canvas::CanvasOptions opts;
            opts.target = target_hw.value();
            opts.width = static_cast<float>(kW);
            opts.height = static_cast<float>(kH);
            opts.pixel_width = hint_w;
            opts.pixel_height = kH;
            opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
            device.scissors.clear();
            REQUIRE(renderer.draw(gui.world, opts).ok());
            REQUIRE_FALSE(device.scissors.empty());
            CHECK(device.scissors.front() == std::array<std::int32_t, 4>{4, 0, 12, 16});

            slash::canvas::FrameContents contents;
            slash::canvas::CanvasOptions opts_cpu = opts;
            opts_cpu.target = target_cpu.value();
            opts_cpu.contents = &contents;
            REQUIRE(renderer.draw(gui.world, opts_cpu).ok());

            auto img_hw = device.read_texture(target_hw.value());
            auto img_cpu = device.read_texture(target_cpu.value());
            REQUIRE(img_hw.ok());
            REQUIRE(img_cpu.ok());
            CHECK(img_hw.value().pixels == img_cpu.value().pixels);
            const std::size_t at = ((std::size_t{5} * kW) + 21) * 4;
            CHECK(img_hw.value().pixels[at] == 255);
            CHECK(img_hw.value().pixels[at + 2] == 0);

            device.destroy_texture(target_hw.value());
            device.destroy_texture(target_cpu.value());
        }
    }
}

TEST_CASE("fractional scaling preserves UI clip edge and painter order parity") {
    constexpr float kViewW = 590.0F;
    constexpr float kViewH = 16.0F;
    constexpr std::uint32_t kTargetW = 886;
    constexpr std::uint32_t kTargetH = 16;

    const auto run_case = [&](float right_x0, float right_x1) {
        Gui gui;
        ui::set_viewport(gui.world, {kViewW, kViewH});
        gui.create("red_left", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                              "offset_right": 2, "offset_bottom": 16},
                                   "ColorFill": {"color": [1.0, 0.0, 0.0, 1.0]}})");
        gui.create("blue_wide", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                               "offset_right": 560, "offset_bottom": 16},
                                    "ColorFill": {"color": [0.0, 0.0, 1.0, 1.0]}})");
        gui.create("clip_parent", R"({"Widget": {"offset_left": 4, "offset_top": 0,
                                                 "offset_right": 296, "offset_bottom": 16,
                                                 "clip_contents": true,
                                                 "children": ["blue_wide"]}})");
        gui.create("red_right",
                   R"({"Widget": {"offset_left": )" + std::to_string(right_x0) +
                       R"(, "offset_top": 0, "offset_right": )" + std::to_string(right_x1) +
                       R"(, "offset_bottom": 16}, "ColorFill": {"color": [1.0, 0.0, 0.0, 1.0]}})");
        gui.step();

        for (auto& raw_device : slash::test::drawing_devices()) {
            ScissorTrackingDevice device(std::move(raw_device));
            CAPTURE(right_x0);
            CAPTURE(slash::render::backend_name(device.backend()));
            auto target_hw = device.create_texture({.width = kTargetW,
                                                    .height = kTargetH,
                                                    .filter = slash::render::Filter::Nearest,
                                                    .render_target = true});
            auto target_cpu = device.create_texture({.width = kTargetW,
                                                     .height = kTargetH,
                                                     .filter = slash::render::Filter::Nearest,
                                                     .render_target = true});
            REQUIRE(target_hw.ok());
            REQUIRE(target_cpu.ok());

            slash::canvas::CanvasRenderer renderer(device, gui.assets);
            slash::canvas::CanvasOptions opts;
            opts.target = target_hw.value();
            opts.width = kViewW;
            opts.height = kViewH;
            opts.pixel_width = kTargetW;
            opts.pixel_height = kTargetH;
            opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
            device.scissors.clear();
            REQUIRE(renderer.draw(gui.world, opts).ok());
            CHECK(device.scissors.empty());

            slash::canvas::FrameContents contents;
            slash::canvas::CanvasOptions opts_cpu = opts;
            opts_cpu.target = target_cpu.value();
            opts_cpu.contents = &contents;
            REQUIRE(renderer.draw(gui.world, opts_cpu).ok());

            auto img_hw = device.read_texture(target_hw.value());
            auto img_cpu = device.read_texture(target_cpu.value());
            REQUIRE(img_hw.ok());
            REQUIRE(img_cpu.ok());
            CHECK(img_hw.value().pixels == img_cpu.value().pixels);

            device.destroy_texture(target_hw.value());
            device.destroy_texture(target_cpu.value());
        }
    };

    run_case(296.0001F, 320.0F);
    run_case(500.0F, 520.0F);
}

TEST_CASE("distortion passes preserve UI clipping parity across final, intermediate, and overlay "
          "layers") {
    {
        Gui gui;
        ui::set_viewport(gui.world, {32.0F, 16.0F});
        gui.create("blue_wide", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                               "offset_right": 60, "offset_bottom": 16},
                                    "ColorFill": {"color": [0.0, 0.0, 1.0, 1.0]}})");
        gui.create("clip_parent", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                                 "offset_right": 16, "offset_bottom": 16,
                                                 "clip_contents": true,
                                                 "children": ["blue_wide"]}})");
        gui.create("lens", R"({"Transform2D": {"position": [1, 1]},
                               "ScreenDistortion2D": {"mode": "lens", "radius": 1,
                                                      "strength": 1}})");
        gui.step();

        Gui overlay;
        ui::set_viewport(overlay.world, {32.0F, 16.0F});
        overlay.create("ov_blue", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                                 "offset_right": 60, "offset_bottom": 16},
                                      "ColorFill": {"color": [0.0, 1.0, 0.0, 1.0]}})");
        overlay.create("ov_clip", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                                 "offset_right": 16, "offset_bottom": 16,
                                                 "clip_contents": true,
                                                 "children": ["ov_blue"]}})");
        overlay.step();

        for (auto& raw_device : slash::test::drawing_devices()) {
            ScissorTrackingDevice device(std::move(raw_device));
            CAPTURE(slash::render::backend_name(device.backend()));
            for (const bool with_overlay : {false, true}) {
                CAPTURE(with_overlay);
                auto target_hw = device.create_texture({.width = 32,
                                                        .height = 16,
                                                        .filter = slash::render::Filter::Nearest,
                                                        .render_target = true});
                auto target_cpu = device.create_texture({.width = 32,
                                                         .height = 16,
                                                         .filter = slash::render::Filter::Nearest,
                                                         .render_target = true});
                REQUIRE(target_hw.ok());
                REQUIRE(target_cpu.ok());

                slash::canvas::CanvasRenderer renderer(device, gui.assets);
                slash::canvas::CanvasOptions opts;
                opts.target = target_hw.value();
                opts.width = 0.0F;
                opts.height = 0.0F;
                opts.pixel_width = 64;
                opts.pixel_height = 16;
                opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
                if (with_overlay) {
                    opts.overlay = &overlay.world;
                }
                device.scissors.clear();
                REQUIRE(renderer.draw(gui.world, opts).ok());
                CHECK(device.scissors.empty());

                slash::canvas::FrameContents contents;
                slash::canvas::CanvasOptions opts_cpu = opts;
                opts_cpu.target = target_cpu.value();
                opts_cpu.contents = &contents;
                REQUIRE(renderer.draw(gui.world, opts_cpu).ok());

                auto img_hw = device.read_texture(target_hw.value());
                auto img_cpu = device.read_texture(target_cpu.value());
                REQUIRE(img_hw.ok());
                REQUIRE(img_cpu.ok());
                CHECK(img_hw.value().pixels == img_cpu.value().pixels);

                device.destroy_texture(target_hw.value());
                device.destroy_texture(target_cpu.value());
            }
        }
    }

    {
        Gui gui;
        ui::set_viewport(gui.world, {590.0F, 16.0F});
        gui.create("blue_wide", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                               "offset_right": 560, "offset_bottom": 16},
                                    "ColorFill": {"color": [0.0, 0.0, 1.0, 1.0]}})");
        gui.create("clip_parent", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                                 "offset_right": 296, "offset_bottom": 16,
                                                 "clip_contents": true,
                                                 "children": ["blue_wide"]}})");
        gui.create("back", R"({"ScreenLayer": {"layer": -1, "children": ["clip_parent"]}})");
        gui.create("lens", R"({"Transform2D": {"position": [1, 1]},
                               "ScreenDistortion2D": {"mode": "lens", "radius": 1,
                                                      "strength": 1}})");
        gui.step();

        for (auto& raw_device : slash::test::drawing_devices()) {
            ScissorTrackingDevice device(std::move(raw_device));
            CAPTURE(slash::render::backend_name(device.backend()));
            auto target_hw = device.create_texture({.width = 590,
                                                    .height = 16,
                                                    .filter = slash::render::Filter::Nearest,
                                                    .render_target = true});
            auto target_cpu = device.create_texture({.width = 590,
                                                     .height = 16,
                                                     .filter = slash::render::Filter::Nearest,
                                                     .render_target = true});
            REQUIRE(target_hw.ok());
            REQUIRE(target_cpu.ok());

            slash::canvas::CanvasRenderer renderer(device, gui.assets);
            slash::canvas::CanvasOptions opts;
            opts.target = target_hw.value();
            opts.width = 590.0F;
            opts.height = 16.0F;
            opts.pixel_width = 886;
            opts.pixel_height = 16;
            opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
            device.scissors.clear();
            REQUIRE(renderer.draw(gui.world, opts).ok());
            CHECK(device.scissors.empty());

            slash::canvas::FrameContents contents;
            slash::canvas::CanvasOptions opts_cpu = opts;
            opts_cpu.target = target_cpu.value();
            opts_cpu.contents = &contents;
            REQUIRE(renderer.draw(gui.world, opts_cpu).ok());

            auto img_hw = device.read_texture(target_hw.value());
            auto img_cpu = device.read_texture(target_cpu.value());
            REQUIRE(img_hw.ok());
            REQUIRE(img_cpu.ok());
            CHECK(img_hw.value().pixels == img_cpu.value().pixels);

            device.destroy_texture(target_hw.value());
            device.destroy_texture(target_cpu.value());
        }
    }

    {
        Gui gui;
        ui::set_viewport(gui.world, {128.0F, 32.0F});
        gui.create("fill_a", R"({"Widget": {"offset_left": 0, "offset_top": 0,
                                            "offset_right": 4, "offset_bottom": 32},
                                 "ColorFill": {"color": [1, 0, 0, 1]}})");
        gui.create("glyph", R"({"Widget": {"offset_left": 14, "offset_top": 2,
                                           "offset_right": 48, "offset_bottom": 30},
                                "Label": {"text": "X"}})");
        gui.create("fill_b", R"({"Widget": {"offset_left": 28, "offset_top": 0,
                                            "offset_right": 92, "offset_bottom": 32},
                                 "ColorFill": {"color": [1, 0, 0, 1]}})");
        gui.create("back",
                   R"({"ScreenLayer": {"layer": -1, "children": ["fill_a", "glyph", "fill_b"]}})");
        gui.create("lens", R"({"Transform2D": {"position": [1, 1]},
                               "ScreenDistortion2D": {"mode": "lens", "radius": 1,
                                                      "strength": 1}})");
        gui.step();

        ScissorTrackingDevice device(slash::render::create_software_device());
        auto target_hw = device.create_texture({.width = 128,
                                                .height = 32,
                                                .filter = slash::render::Filter::Nearest,
                                                .render_target = true});
        auto target_cpu = device.create_texture({.width = 128,
                                                 .height = 32,
                                                 .filter = slash::render::Filter::Nearest,
                                                 .render_target = true});
        REQUIRE(target_hw.ok());
        REQUIRE(target_cpu.ok());

        device.final_target = target_hw.value();
        device.first_pass_textures.clear();
        slash::canvas::CanvasRenderer renderer(device, gui.assets);
        slash::canvas::CanvasOptions opts;
        opts.target = target_hw.value();
        opts.width = 128.0F;
        opts.height = 32.0F;
        opts.pixel_width = 64;
        opts.pixel_height = 32;
        opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
        REQUIRE(renderer.draw(gui.world, opts).ok());
        REQUIRE(device.first_pass_textures.size() == 3);
        CHECK(device.first_pass_textures[0] == device.first_pass_textures[2]);
        CHECK(device.first_pass_textures[0] != device.first_pass_textures[1]);

        slash::canvas::FrameContents contents;
        slash::canvas::CanvasOptions opts_cpu = opts;
        opts_cpu.target = target_cpu.value();
        opts_cpu.contents = &contents;
        REQUIRE(renderer.draw(gui.world, opts_cpu).ok());
        auto img_hw = device.read_texture(target_hw.value());
        auto img_cpu = device.read_texture(target_cpu.value());
        REQUIRE(img_hw.ok());
        REQUIRE(img_cpu.ok());
        CHECK(img_hw.value().pixels == img_cpu.value().pixels);

        device.destroy_texture(target_hw.value());
        device.destroy_texture(target_cpu.value());
    }
}

TEST_CASE("exact half-pixel clip edges preserve wide-child parity") {
    const auto run_case = [](bool vertical) {
        const std::uint32_t view_w = vertical ? 16 : 1024;
        const std::uint32_t view_h = vertical ? 1024 : 16;
        const std::uint32_t target_w = vertical ? 16 : 1536;
        const std::uint32_t target_h = vertical ? 1536 : 16;
        const std::uint32_t child_w = vertical ? 16 : 33197;
        const std::uint32_t child_h = vertical ? 33197 : 16;
        const std::uint32_t clip_w = vertical ? 16 : 515;
        const std::uint32_t clip_h = vertical ? 515 : 16;

        Gui gui;
        ui::set_viewport(gui.world, {static_cast<float>(view_w), static_cast<float>(view_h)});
        gui.create("blue_wide",
                   R"({"Widget": {"offset_left": 0, "offset_top": 0, "offset_right": )" +
                       std::to_string(child_w) + R"(, "offset_bottom": )" +
                       std::to_string(child_h) +
                       R"(}, "ColorFill": {"color": [0.0, 0.0, 1.0, 1.0]}})");
        gui.create("clip_parent",
                   R"({"Widget": {"offset_left": 0, "offset_top": 0, "offset_right": )" +
                       std::to_string(clip_w) + R"(, "offset_bottom": )" + std::to_string(clip_h) +
                       R"(, "clip_contents": true, "children": ["blue_wide"]}})");
        gui.step();

        for (auto& raw_device : slash::test::drawing_devices()) {
            ScissorTrackingDevice device(std::move(raw_device));
            CAPTURE(vertical);
            CAPTURE(slash::render::backend_name(device.backend()));
            auto target_hw = device.create_texture({.width = target_w,
                                                    .height = target_h,
                                                    .filter = slash::render::Filter::Nearest,
                                                    .render_target = true});
            auto target_cpu = device.create_texture({.width = target_w,
                                                     .height = target_h,
                                                     .filter = slash::render::Filter::Nearest,
                                                     .render_target = true});
            REQUIRE(target_hw.ok());
            REQUIRE(target_cpu.ok());

            slash::canvas::CanvasRenderer renderer(device, gui.assets);
            slash::canvas::CanvasOptions opts;
            opts.target = target_hw.value();
            opts.width = static_cast<float>(view_w);
            opts.height = static_cast<float>(view_h);
            opts.pixel_width = target_w;
            opts.pixel_height = target_h;
            opts.clear = {0.0F, 0.0F, 0.0F, 1.0F};
            device.scissors.clear();
            REQUIRE(renderer.draw(gui.world, opts).ok());

            slash::canvas::FrameContents contents;
            slash::canvas::CanvasOptions opts_cpu = opts;
            opts_cpu.target = target_cpu.value();
            opts_cpu.contents = &contents;
            REQUIRE(renderer.draw(gui.world, opts_cpu).ok());

            auto img_hw = device.read_texture(target_hw.value());
            auto img_cpu = device.read_texture(target_cpu.value());
            REQUIRE(img_hw.ok());
            REQUIRE(img_cpu.ok());
            CHECK(img_hw.value().pixels == img_cpu.value().pixels);
            const std::uint32_t px = vertical ? 8 : 772;
            const std::uint32_t py = vertical ? 772 : 8;
            const std::size_t off = (std::size_t{py} * target_w + px) * 4;
            CHECK(img_hw.value().pixels[off + 2] == img_cpu.value().pixels[off + 2]);

            device.destroy_texture(target_hw.value());
            device.destroy_texture(target_cpu.value());
        }
    };

    run_case(false);
    run_case(true);
}
