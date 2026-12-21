#include "../engine/editor/src/colors.hpp"

#include "slash/ai/provider.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/history.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/debug/placement.hpp"
#include "slash/editor/editor.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/input/input.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace canvas = slash::canvas;
namespace command = slash::command;
namespace editor = slash::editor;
namespace input = slash::input;
namespace json = slash::json;
namespace render = slash::render;
namespace ui = slash::ui;
namespace world = slash::world;
using slash::Vec2;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

constexpr Vec2 kWindow{1280.0F, 720.0F};
constexpr double kTick = 1.0 / 60.0;

struct Editing {
    world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;
    std::unique_ptr<editor::Editor> panels;

    explicit Editing(std::string root = {}, slash::history::Recorder* history = nullptr) {
        world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        command::register_run_commands(commands);
        command::SessionOptions options;
        options.capture_logs = false;
        options.history = history;
        options.write_files = !root.empty();
        if (!root.empty()) {
            options.project_root = std::move(root);
        }
        session = std::make_unique<command::Session>(components, commands, options);
        panels = std::make_unique<editor::Editor>(*session);
        editor::register_commands(commands, *panels);
    }

    json::Value ok(std::string_view name, std::string_view params = "{}") {
        command::Reply reply = session->call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return std::move(reply.value);
    }

    void tick() {
        panels->update(kWindow, kTick);
        if (session->playing()) {
            session->world().step(kTick);
        }
    }

    [[nodiscard]] Vec2 center_of(std::string_view id) const {
        const world::World& shown = *panels->world();
        const ui::Layout placed = ui::layout(shown, *ui::fonts(shown), kWindow);
        const ui::Placed* control = placed.find(shown.find(id));
        REQUIRE_MESSAGE(control != nullptr, id);
        return control->transform.apply(control->size * 0.5F);
    }

    bool click(Vec2 at) {
        input::Event press;
        press.type = input::EventType::MouseButton;
        press.button = input::MouseButton::Left;
        press.position = at;
        press.pressed = true;
        const bool took = panels->handle(press);
        input::Event release = press;
        release.pressed = false;
        CHECK(panels->handle(release) == took);
        return took;
    }

    void key(input::Key key, char32_t unicode = 0) {
        input::Event event;
        event.type = input::EventType::Key;
        event.key = key;
        event.unicode = unicode;
        event.pressed = true;
        CHECK(panels->handle(event));
        event.pressed = false;
        event.unicode = 0;
        CHECK(panels->handle(event));
    }

    void type(std::string_view text) {
        for (const char c : text) {
            key(input::Key::None, static_cast<char32_t>(c));
            tick();
        }
    }

    [[nodiscard]] std::vector<std::string> row_ids() const {
        std::vector<std::string> ids;
        for (const editor::Editor::SceneRow& row : panels->scene_rows()) {
            ids.push_back(std::string(static_cast<std::size_t>(row.depth), '>') + row.id);
        }
        return ids;
    }

    [[nodiscard]] const editor::Editor::FieldRow* field(std::string_view component,
                                                        std::string_view name) const {
        for (const editor::Editor::FieldRow& row : panels->fields()) {
            if (row.component == component && row.field == name) {
                return &row;
            }
        }
        return nullptr;
    }
};

}

TEST_CASE("the editor starts in edit mode and lists the scene's entities under their parents") {
    Editing editing;
    editing.ok("entity.create", R"({"id": "ship", "components": {"Transform2D": {}}})");
    editing.ok("entity.create", R"({"id": "mast", "components": {"Transform2D": {}}})");
    editing.ok("entity.create", R"({"id": "flag", "components": {"Transform2D": {}}})");
    editing.ok("entity.create", R"({"id": "anchor"})");
    editing.ok("component.set",
               R"({"id": "ship", "components": {"Transform2D": {"children": ["mast"]}}})");
    editing.ok("component.set",
               R"({"id": "mast", "components": {"Transform2D": {"children": ["flag"]}}})");
    editing.tick();

    CHECK(editing.panels->mode() == editor::Mode::Edit);
    CHECK_FALSE(editing.session->playing());
    CHECK(editing.row_ids() == std::vector<std::string>{"anchor", "ship", ">mast", ">>flag"});

    const editor::Rect viewport = editing.panels->viewport();
    CHECK(viewport.position.x == doctest::Approx(240.0));
    CHECK(viewport.position.y == doctest::Approx(40.0));
    CHECK(viewport.size.x == doctest::Approx(1280.0 - 240.0 - 360.0));
    CHECK(viewport.size.y == doctest::Approx(720.0 - 40.0 - 180.0));
    CHECK(ui::settings(editing.session->world()).viewport.x == doctest::Approx(viewport.size.x));

    const json::Value state = editing.ok("editor.state");
    CHECK(json::write(state, json::Style::Compact) ==
          R"({"entities":4,"mode":"edit","playing":false,"selection":[],"tool":"select",)"
          R"("viewport":{"position":[240.0,40.0],"size":[680.0,500.0]}})");
}

TEST_CASE("clicking a scene row selects it, and the inspector shows every field") {
    Editing editing;
    editing.ok("entity.create",
               R"({"id": "crate", "components": {"Transform2D": {"position": [64, 32]}}})");
    editing.tick();
    REQUIRE(editing.panels->scene_rows().size() == 1);
    CHECK(editing.click(editing.center_of("scene_row_0")));
    editing.tick();
    editing.tick();
    CHECK(editing.panels->selection() == std::vector<std::string>{"crate"});

    const editor::Editor::FieldRow* position = editing.field("Transform2D", "position");
    REQUIRE(position != nullptr);
    CHECK(position->text == "[64.0,32.0]");
    CHECK(editing.field("Transform2D", "rotation") != nullptr);
    CHECK(editing.field("Transform2D", "scale") != nullptr);
    CHECK(editing.ok("editor.state")["inspector"]["Transform2D"]["position"].as_string() ==
          "[64.0,32.0]");
}

TEST_CASE("typing in an inspector field sets it through component.set, and undo reverts it") {
    Editing editing;
    editing.ok("entity.create",
               R"({"id": "crate", "components": {"Transform2D": {"position": [64, 32]}}})");
    editing.ok("editor.select", R"({"ids": ["crate"]})");
    editing.tick();
    const editor::Editor::FieldRow* position = editing.field("Transform2D", "position");
    REQUIRE(position != nullptr);
    const std::string control = position->control;

    CHECK(editing.click(editing.center_of(control)));
    editing.tick();
    editing.type("[10, 20]");
    editing.key(input::Key::Enter);
    editing.tick();

    json::Value got = editing.ok("entity.get", R"({"id": "crate"})");
    CHECK(json::write(got["components"]["Transform2D"]["position"], json::Style::Compact) ==
          "[10.0,20.0]");
    CHECK(editing.panels->console().size() >= 2);
    CHECK(editing.panels->console()[editing.panels->console().size() - 2].text.starts_with(
        "> component.set"));

    slash::ui::release_focus(editing.panels->ui());
    input::Event undo;
    undo.type = input::EventType::Key;
    undo.key = input::Key::Z;
    undo.modifiers.ctrl = true;
    undo.pressed = true;
    CHECK(editing.panels->handle(undo));
    editing.tick();
    json::Value back = editing.ok("entity.get", R"({"id": "crate"})");
    CHECK(json::write(back["components"]["Transform2D"]["position"], json::Style::Compact) ==
          "[64.0,32.0]");
    CHECK(editing.field("Transform2D", "position")->text == "[64.0,32.0]");
}

TEST_CASE("a string field takes its text as it is, and a bad JSON value is an error line") {
    Editing editing;
    editing.ok("entity.create", R"({"id": "title", "components": {"Label": {"text": "Hi"}}})");
    editing.ok("editor.select", R"({"ids": ["title"]})");
    editing.tick();
    REQUIRE(editing.field("Label", "text") != nullptr);
    CHECK(editing.field("Label", "text")->text == "Hi");
    CHECK(editing.click(editing.center_of(editing.field("Label", "text")->control)));
    editing.tick();
    editing.type("Hello there");
    editing.key(input::Key::Enter);
    editing.tick();
    CHECK(
        editing.ok("entity.get", R"({"id": "title"})")["components"]["Label"]["text"].as_string() ==
        "Hello there");

    REQUIRE(editing.field("Label", "max_lines_visible") != nullptr);
    CHECK(editing.click(editing.center_of(editing.field("Label", "max_lines_visible")->control)));
    editing.tick();
    editing.type("three");
    editing.key(input::Key::Enter);
    editing.tick();
    CHECK(editing.panels->console().back().error);
    CHECK(editing.panels->console().back().text.starts_with("Label.max_lines_visible needs JSON"));
}

TEST_CASE("the command bar runs any command, and components are added and removed") {
    Editing editing;
    CHECK(editing.panels->run_line(R"(entity.create {"id": "crate"})").ok);
    CHECK((editing.session->world().find("crate") != entt::null));
    const command::Reply bad = editing.panels->run_line("entity.create {oops");
    CHECK_FALSE(bad.ok);
    CHECK(editing.panels->console().back().error);
    CHECK_FALSE(editing.panels->run_line("entity.get").ok);
    CHECK(editing.panels->console().back().error);
    CHECK(editing.panels->run_line("undo").ok);
    CHECK((editing.session->world().find("crate") == entt::null));
    CHECK(editing.panels->run_line("redo").ok);

    editing.tick();
    CHECK(editing.click(editing.center_of("command_bar")));
    editing.tick();
    editing.type(R"(entity.create {"id": "barrel"})");
    editing.key(input::Key::Enter);
    editing.tick();
    CHECK((editing.session->world().find("barrel") != entt::null));

    editing.ok("editor.select", R"({"ids": ["crate"]})");
    editing.tick();
    CHECK(editing.click(editing.center_of("add_component")));
    editing.tick();
    editing.type("Transform2D");
    editing.key(input::Key::Enter);
    editing.tick();
    CHECK(editing.field("Transform2D", "position") != nullptr);
    CHECK(editing.click(editing.center_of("component_remove_0")));
    editing.tick();
    editing.tick();
    CHECK(editing.field("Transform2D", "position") == nullptr);
}

TEST_CASE("Play runs the game, and Stop puts the world back as it was") {
    Editing editing;
    editing.ok("entity.create",
               R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})");
    editing.tick();
    CHECK(editing.click(editing.center_of("play")));
    editing.tick();
    CHECK(editing.panels->mode() == editor::Mode::Play);
    CHECK(editing.session->playing());
    const std::uint64_t tick = editing.session->world().tick();
    editing.tick();
    CHECK(editing.session->world().tick() == tick + 1);

    editing.ok("component.set",
               R"({"id": "crate", "components": {"Transform2D": {"position": [9, 9]}}})");
    editing.ok("entity.create", R"({"id": "spark"})");
    json::Value stopped = editing.ok("editor.stop");
    CHECK(stopped["mode"].as_string() == "edit");
    CHECK_FALSE(editing.session->playing());
    CHECK((editing.session->world().find("spark") == entt::null));
    CHECK(json::write(editing.ok("entity.get",
                                 R"({"id": "crate"})")["components"]["Transform2D"]["position"],
                      json::Style::Compact) == "[1.0,2.0]");

    CHECK(editing.ok("editor.play")["mode"].as_string() == "play");
    CHECK_FALSE(editing.session->call("editor.play", json::Object{}).ok);
    editing.ok("editor.stop");
    CHECK_FALSE(editing.session->call("editor.stop", json::Object{}).ok);
}

TEST_CASE("while playing, input over the viewport goes to the game in the viewport's pixels") {
    Editing editing;
    editing.tick();
    const editor::Rect viewport = editing.panels->viewport();
    input::Event move;
    move.type = input::EventType::MouseMotion;
    move.position = viewport.position + Vec2{100.0F, 50.0F};
    CHECK(editing.panels->handle(move));
    editing.ok("editor.play");
    CHECK(editing.panels->handle(move));
    editing.tick();
    CHECK(input::mouse_position(editing.session->world()).x == doctest::Approx(100.0));
    CHECK(input::mouse_position(editing.session->world()).y == doctest::Approx(50.0));

    input::Event space;
    space.type = input::EventType::Key;
    space.key = input::Key::Space;
    space.pressed = true;
    CHECK(editing.panels->handle(space));
    editing.tick();
    CHECK(input::is_key_pressed(editing.session->world(), input::Key::Space));
}

TEST_CASE("editor.select names an ID no entity has, and Delete removes the selection") {
    Editing editing;
    editing.ok("entity.create", R"({"id": "crate"})");
    const command::Reply missing =
        editing.session->call("editor.select", parse(R"({"ids": ["crate", "crat"]})"));
    CHECK_FALSE(missing.ok);
    CHECK(missing.message == R"(/ids/1: no entity has the id "crat")");
    CHECK(editing.panels->selection().empty());
    editing.ok("editor.select", R"({"ids": ["crate", "crate"]})");
    CHECK(editing.panels->selection() == std::vector<std::string>{"crate"});
    editing.tick();
    CHECK(editing.click(editing.center_of("delete_entity")));
    editing.tick();
    editing.tick();
    CHECK((editing.session->world().find("crate") == entt::null));
    CHECK(editing.panels->selection().empty());
}

TEST_CASE("undo after Stop goes on from the last edit before Play") {
    Editing editing;
    editing.ok("entity.create", R"({"id": "crate"})");
    editing.ok("entity.create", R"({"id": "barrel"})");
    editing.tick();
    editing.ok("editor.play");
    editing.ok("entity.create", R"({"id": "spark"})");
    CHECK(editing.ok("undo")["can_undo"] == json::Value(0));
    editing.ok("entity.create", R"({"id": "spark"})");
    editing.ok("editor.stop");
    CHECK((editing.session->world().find("spark") == entt::null));
    json::Value undone = editing.ok("undo");
    CHECK((editing.session->world().find("barrel") == entt::null));
    CHECK((editing.session->world().find("crate") != entt::null));
    CHECK(undone["can_undo"] == json::Value(1));
}

TEST_CASE("an agent's play and pause play in the editor as its buttons do") {
    Editing editing;
    editing.ok("entity.create",
               R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})");
    editing.tick();
    editing.ok("play");
    editing.tick();
    CHECK(editing.panels->mode() == editor::Mode::Play);
    editing.ok("component.set",
               R"({"id": "crate", "components": {"Transform2D": {"position": [9, 9]}}})");
    editing.ok("pause");
    editing.tick();
    CHECK(editing.panels->mode() == editor::Mode::Play);
    editing.ok("editor.stop");
    CHECK(json::write(editing.ok("entity.get",
                                 R"({"id": "crate"})")["components"]["Transform2D"]["position"],
                      json::Style::Compact) == "[1.0,2.0]");
}

TEST_CASE("Delete removes every selected entity as one step, but not while a field has focus") {
    Editing editing;
    editing.ok("entity.create", R"({"id": "mast", "components": {"Transform2D": {}}})");
    editing.ok("entity.create",
               R"({"id": "ship", "components": {"Transform2D": {"children": ["mast"]}}})");
    editing.ok("entity.create", R"({"id": "crate"})");
    editing.ok("editor.select", R"({"ids": ["ship", "mast", "crate"]})");
    editing.tick();

    CHECK(editing.click(editing.center_of("command_bar")));
    editing.tick();
    editing.key(input::Key::Enter);
    editing.tick();
    editing.key(input::Key::Delete);
    editing.tick();
    CHECK((editing.session->world().find("crate") != entt::null));

    input::Event composing;
    composing.type = input::EventType::Ime;
    composing.text = "ka";
    CHECK(editing.panels->handle(composing));
    composing.text.clear();
    CHECK(editing.panels->handle(composing));

    CHECK(editing.click(editing.center_of("scene_add") + Vec2{0.0F, 200.0F}));
    editing.tick();
    editing.key(input::Key::Backspace);
    editing.tick();
    for (const char* id : {"ship", "mast", "crate"}) {
        CHECK((editing.session->world().find(id) == entt::null));
    }
    editing.ok("undo");
    for (const char* id : {"ship", "mast", "crate"}) {
        CHECK((editing.session->world().find(id) != entt::null));
    }
}

TEST_CASE("Enter on an unchanged inspector field sets nothing") {
    Editing editing;
    editing.ok("entity.create",
               R"({"id": "crate", "components": {"Transform2D": {"position": [1, 2]}}})");
    editing.ok("editor.select", R"({"ids": ["crate"]})");
    editing.tick();
    const std::size_t lines = editing.panels->console().size();
    const editor::Editor::FieldRow* position = editing.field("Transform2D", "position");
    REQUIRE(position != nullptr);
    CHECK(editing.click(editing.center_of(position->control)));
    editing.tick();
    editing.key(input::Key::Enter);
    editing.tick();
    CHECK(editing.panels->console().size() == lines);
}

TEST_CASE("the editor draws the game into its viewport") {
    Editing editing;
    editing.ok("entity.create", R"({"id": "top", "components": {
        "Widget": {"anchor_right": 1, "anchor_bottom": 0.5},
        "ColorFill": {"color": [1, 0, 0, 1]}}})");
    editing.tick();

    const std::unique_ptr<render::RenderDevice> device = render::create_software_device();
    canvas::CanvasRenderer game_canvas(*device, editing.session->assets());
    editor::Frame frame(*device, editing.session->assets());
    auto window = device->create_texture({.width = static_cast<std::uint32_t>(kWindow.x),
                                          .height = static_cast<std::uint32_t>(kWindow.y),
                                          .render_target = true});
    REQUIRE(window.ok());
    canvas::CanvasOptions window_options;
    window_options.target = window.value();
    window_options.width = kWindow.x;
    window_options.height = kWindow.y;
    REQUIRE(frame.draw(*editing.panels, editing.session->world(), game_canvas, {}, window_options)
                .ok());
    CHECK(frame.viewport_target() != render::TextureId::None);
    auto pixels = device->read_texture(window.value());
    REQUIRE(pixels.ok());
    const render::Image& image = pixels.value();
    const auto at = [&](Vec2 point) {
        const std::size_t index = ((static_cast<std::size_t>(point.y) * image.width) +
                                   static_cast<std::size_t>(point.x)) *
                                  4;
        return std::vector<int>{image.pixels[index], image.pixels[index + 1],
                                image.pixels[index + 2]};
    };
    const editor::Rect viewport = editing.panels->viewport();
    const Vec2 middle = viewport.position + viewport.size * 0.5F;
    CHECK(at(middle - Vec2{0.0F, viewport.size.y * 0.25F}) == std::vector<int>{255, 0, 0});
    CHECK(at(middle + Vec2{0.0F, viewport.size.y * 0.25F}) != std::vector<int>{255, 0, 0});
    CHECK(at({600.0F, 5.0F}) != std::vector<int>{255, 0, 0});
    device->destroy_texture(window.value());
}

namespace {

struct Drawing {
    std::unique_ptr<render::RenderDevice> device = render::create_software_device();
    std::unique_ptr<canvas::CanvasRenderer> game_canvas;
    std::unique_ptr<editor::Frame> frame;
    render::TextureId window = render::TextureId::None;
    Editing* editing;

    explicit Drawing(Editing& e) : editing(&e) {
        game_canvas = std::make_unique<canvas::CanvasRenderer>(*device, e.session->assets());
        frame = std::make_unique<editor::Frame>(*device, e.session->assets());
        auto made = device->create_texture({.width = static_cast<std::uint32_t>(kWindow.x),
                                            .height = static_cast<std::uint32_t>(kWindow.y),
                                            .render_target = true});
        REQUIRE(made.ok());
        window = made.value();
    }
    ~Drawing() {
        frame.reset();
        game_canvas.reset();
        device->destroy_texture(window);
    }
    Drawing(const Drawing&) = delete;
    Drawing& operator=(const Drawing&) = delete;
    Drawing(Drawing&&) = delete;
    Drawing& operator=(Drawing&&) = delete;

    void draw() {
        editing->tick();
        canvas::CanvasOptions options;
        options.target = window;
        options.width = kWindow.x;
        options.height = kWindow.y;
        REQUIRE(frame->draw(*editing->panels, editing->session->world(), *game_canvas, {}, options)
                    .ok());
    }
};

Vec2 in_window(const Editing& editing, Vec2 point) {
    return editing.panels->viewport().position + point;
}

void mouse(Editing& editing, input::MouseButton button, Vec2 at, bool pressed,
           input::Modifiers held = {}) {
    input::Event event;
    event.type = input::EventType::MouseButton;
    event.button = button;
    event.position = at;
    event.pressed = pressed;
    event.modifiers = held;
    CHECK(editing.panels->handle(event));
}

void move_to(Editing& editing, Vec2 at) {
    input::Event event;
    event.type = input::EventType::MouseMotion;
    event.position = at;
    CHECK(editing.panels->handle(event));
}

void drag(Editing& editing, Vec2 from, Vec2 to) {
    mouse(editing, input::MouseButton::Left, in_window(editing, from), true);
    move_to(editing, in_window(editing, (from + to) * 0.5F));
    move_to(editing, in_window(editing, to));
    mouse(editing, input::MouseButton::Left, in_window(editing, to), false);
}

const editor::Editor::Handle* handle(const Editing& editing, editor::Editor::Part part) {
    for (const editor::Editor::Handle& h : editing.panels->handles()) {
        if (h.part == part) {
            return &h;
        }
    }
    return nullptr;
}

json::Value transform(Editing& editing, std::string_view id, std::string_view component) {
    json::Value got = editing.ok("entity.get", R"({"id": ")" + std::string(id) + R"("})");
    return got["components"][component];
}

}

TEST_CASE("the viewport picks and outlines what it shows, and its tools move, turn and scale") {
    Editing editing;
    editing.ok("entity.create", R"({"id": "box", "components": {
        "Transform2D": {"position": [100, 100]},
        "Polygon2D": {"polygon": [[-20, -20], [20, -20], [20, 20], [-20, 20]]}}})");
    const command::Reply headless =
        editing.session->call("editor.pick", parse(R"({"at": [100, 100]})"));
    CHECK_FALSE(headless.ok);
    CHECK(headless.message.find("Headless Mode") != std::string::npos);

    Drawing drawing(editing);
    drawing.draw();
    CHECK(editing.ok("editor.pick", R"({"at": [100, 100]})")["id"] == json::Value("box"));
    CHECK(editing.ok("editor.pick", R"({"at": [300, 300]})")["id"].is_null());

    editing.click(in_window(editing, {105.0F, 95.0F}));
    CHECK(editing.panels->selection() == std::vector<std::string>{"box"});
    drawing.draw();
    const std::vector<slash::debug::ScreenRect> outlined = editing.panels->outlines();
    REQUIRE(outlined.size() == 1);
    CHECK(outlined[0].min_x == doctest::Approx(80.0));
    CHECK(outlined[0].max_y == doctest::Approx(120.0));
    CHECK(editing.panels->handles().empty());
    editing.click(in_window(editing, {300.0F, 300.0F}));
    CHECK(editing.panels->selection().empty());
    editing.click(in_window(editing, {100.0F, 100.0F}));

    editing.key(input::Key::W);
    CHECK(editing.panels->tool() == editor::Tool::Move);
    drawing.draw();
    const auto* x_axis = handle(editing, editor::Editor::Part::X);
    REQUIRE(x_axis != nullptr);
    CHECK(x_axis->at.x == doctest::Approx(172.0));
    CHECK(x_axis->at.y == doctest::Approx(100.0));
    drag(editing, x_axis->at, x_axis->at + Vec2{30.0F, 25.0F});
    CHECK(transform(editing, "box", "Transform2D")["position"] == parse("[130, 100]"));
    editing.ok("undo");
    CHECK(transform(editing, "box", "Transform2D")["position"] == parse("[100, 100]"));
    drawing.draw();
    drag(editing, {100.0F, 100.0F}, {110.0F, 87.0F});
    CHECK(transform(editing, "box", "Transform2D")["position"] == parse("[110, 87]"));
    input::Event ctrl;
    ctrl.type = input::EventType::Key;
    ctrl.key = input::Key::Ctrl;
    ctrl.pressed = true;
    CHECK(editing.panels->handle(ctrl));
    drawing.draw();
    drag(editing, {110.0F, 87.0F}, {123.0F, 90.0F});
    CHECK(transform(editing, "box", "Transform2D")["position"] == parse("[126, 87]"));
    ctrl.pressed = false;
    CHECK(editing.panels->handle(ctrl));

    editing.ok("editor.tool", R"({"tool": "rotate"})");
    drawing.draw();
    const auto* ring = handle(editing, editor::Editor::Part::Ring);
    REQUIRE(ring != nullptr);
    CHECK(editing.panels->handles().size() == 1);
    drag(editing, ring->at + Vec2{56.0F, 0.0F}, ring->at + Vec2{0.0F, 56.0F});
    CHECK(transform(editing, "box", "Transform2D")["rotation"].as_double() ==
          doctest::Approx(1.5708).epsilon(0.001));

    editing.key(input::Key::R);
    drawing.draw();
    const auto* scale_x = handle(editing, editor::Editor::Part::X);
    REQUIRE(scale_x != nullptr);
    CHECK(scale_x->direction.y == doctest::Approx(1.0).epsilon(0.001));
    drag(editing, scale_x->at, scale_x->at + (scale_x->direction * 72.0F));
    const json::Value scaled = transform(editing, "box", "Transform2D")["scale"];
    CHECK(scaled.as_array()[0].as_double() == doctest::Approx(2.0).epsilon(0.001));
    CHECK(scaled.as_array()[1].as_double() == doctest::Approx(1.0));
    CHECK(editing.ok("editor.state")["tool"] == json::Value("scale"));

    drawing.draw();
    const auto* middle = handle(editing, editor::Editor::Part::Center);
    REQUIRE(middle != nullptr);
    const std::uint64_t revision = editing.session->revision();
    mouse(editing, input::MouseButton::Left, in_window(editing, middle->at), true);
    move_to(editing, in_window(editing, middle->at + Vec2{40.0F, -40.0F}));
    CHECK(editing.session->world()
              .ecs()
              .get<world::Transform2D>(editing.session->world().find("box"))
              .scale.x > 2.5F);
    editing.key(input::Key::Escape);
    mouse(editing, input::MouseButton::Left, in_window(editing, middle->at), false);
    CHECK(editing.session->revision() == revision);
    CHECK(transform(editing, "box", "Transform2D")["scale"] == scaled);
}

TEST_CASE("the editor camera zooms and pans the 2D view and orbits the 3D one") {
    Editing editing;
    editing.ok("entity.create", R"({"id": "box", "components": {
        "Transform2D": {"position": [100, 100]},
        "Polygon2D": {"polygon": [[-20, -20], [20, -20], [20, 20], [-20, 20]]}}})");
    Drawing drawing(editing);
    drawing.draw();
    CHECK_FALSE(editing.ok("editor.camera")["active"].as_bool());
    CHECK_FALSE(editing.panels->view2d().has_value());

    mouse(editing, input::MouseButton::WheelUp, in_window(editing, {100.0F, 100.0F}), true);
    const editor::EditorCamera& camera = editing.panels->camera();
    CHECK(camera.active);
    CHECK(camera.zoom == doctest::Approx(1.1));
    drawing.draw();
    CHECK(editing.ok("editor.pick", R"({"at": [100, 100]})")["id"] == json::Value("box"));
    CHECK(editing.ok("editor.pick", R"({"at": [119, 119]})")["id"] == json::Value("box"));
    CHECK(editing.ok("editor.pick", R"({"at": [121.5, 121.5]})")["id"] == json::Value("box"));

    const Vec2 center = camera.center;
    const std::uint64_t revision = editing.session->revision();
    mouse(editing, input::MouseButton::Right, in_window(editing, {200.0F, 200.0F}), true);
    move_to(editing, in_window(editing, {255.0F, 200.0F}));
    mouse(editing, input::MouseButton::Right, in_window(editing, {255.0F, 200.0F}), false);
    CHECK(camera.center.x == doctest::Approx(center.x - (55.0 / 1.1)));
    CHECK(camera.center.y == doctest::Approx(center.y));
    CHECK(editing.session->revision() == revision);

    editing.ok("editor.select", R"({"ids": ["box"]})");
    editing.key(input::Key::F);
    CHECK(camera.center == Vec2{100.0F, 100.0F});
    json::Value set = editing.ok("editor.camera", R"({"center": [0, 0], "zoom": 2, "yaw": 1})");
    CHECK(set["zoom"].as_double() == doctest::Approx(2.0));
    CHECK(editing.ok("editor.state")["camera"]["yaw"].as_double() == doctest::Approx(1.0));
    drawing.draw();
    const Vec2 middle = editing.panels->viewport().size * 0.5F;
    CHECK(editing.ok("editor.pick", "{\"at\": [" + std::to_string(middle.x + 200.0F) + ", " +
                                        std::to_string(middle.y + 200.0F) + "]}")["id"] ==
          json::Value("box"));
    CHECK_FALSE(editing.ok("editor.camera", R"({"reset": true})")["active"].as_bool());
    const command::Reply missing =
        editing.session->call("editor.camera", parse(R"({"focus": "nobody"})"));
    CHECK_FALSE(missing.ok);

    editing.ok("editor.camera", R"({"zoom": 3})");
    editing.ok("editor.play");
    CHECK_FALSE(editing.panels->view2d().has_value());
    editing.ok("editor.stop");
    CHECK(editing.panels->view2d().has_value());
}

TEST_CASE("the viewport picks, moves and turns 3D entities") {
    Editing editing;
    editing.ok("entity.create", R"({"id": "eye", "components": {
        "Transform3D": {"position": [0, 0, 5]}, "Camera3D": {"current": true}}})");
    editing.ok("entity.create", R"({"id": "cube", "components": {
        "Transform3D": {}, "Model3D": {}, "BoxGeometry": {}}})");
    Drawing drawing(editing);
    drawing.draw();
    const Vec2 middle = editing.panels->viewport().size * 0.5F;
    editing.click(in_window(editing, middle));
    CHECK(editing.panels->selection() == std::vector<std::string>{"cube"});

    editing.ok("editor.tool", R"({"tool": "move"})");
    drawing.draw();
    const auto* y_axis = handle(editing, editor::Editor::Part::Y);
    REQUIRE(y_axis != nullptr);
    CHECK(y_axis->direction.y == doctest::Approx(-1.0).epsilon(0.001));
    CHECK(handle(editing, editor::Editor::Part::Z) == nullptr);
    drag(editing, y_axis->at, y_axis->at + (y_axis->direction * y_axis->units));
    const json::Value moved = transform(editing, "cube", "Transform3D")["position"];
    CHECK(moved.as_array()[0].as_double() == doctest::Approx(0.0));
    CHECK(moved.as_array()[1].as_double() == doctest::Approx(1.0).epsilon(0.001));
    editing.ok("undo");

    editing.key(input::Key::E);
    drawing.draw();
    const auto* ring = handle(editing, editor::Editor::Part::Ring);
    REQUIRE(ring != nullptr);
    drag(editing, ring->at + Vec2{56.0F, 0.0F}, ring->at + Vec2{0.0F, 56.0F});
    const json::Value turned = transform(editing, "cube", "Transform3D")["rotation"];
    CHECK(turned.as_array()[0].as_double() == doctest::Approx(0.0).epsilon(0.001));
    CHECK(turned.as_array()[2].as_double() == doctest::Approx(-1.5708).epsilon(0.001));

    editing.key(input::Key::F);
    mouse(editing, input::MouseButton::Middle, in_window(editing, middle), true);
    move_to(editing, in_window(editing, middle + Vec2{100.0F, 0.0F}));
    mouse(editing, input::MouseButton::Middle, in_window(editing, middle + Vec2{100.0F, 0.0F}),
          false);
    const editor::EditorCamera& camera = editing.panels->camera();
    CHECK(camera.active);
    CHECK(camera.yaw == doctest::Approx(-1.0));
    CHECK(camera.target.z == doctest::Approx(0.0));
    REQUIRE(editing.panels->view3d().has_value());
    drawing.draw();
    CHECK(editing.ok("editor.pick", "{\"at\": [" + std::to_string(middle.x) + ", " +
                                        std::to_string(middle.y) + "]}")["id"] ==
          json::Value("cube"));
}

TEST_CASE("3D picks take what the ray meets first; drags end on a tool change or a command") {
    Editing editing;
    editing.ok("entity.create", R"({"id": "eye", "components": {
        "Transform3D": {"position": [0, 10, 0], "rotation": [-1.5707963, 0, 0]},
        "Camera3D": {"current": true}}})");
    editing.ok("entity.create", R"({"id": "floor", "components": {
        "Transform3D": {"position": [0, -0.5, 0]}, "Model3D": {},
        "BoxGeometry": {"size": [20, 1, 20]}}})");
    editing.ok("entity.create", R"({"id": "crate", "components": {
        "Transform3D": {"position": [0, 0.5, 0]}, "Model3D": {}, "BoxGeometry": {}}})");
    Drawing drawing(editing);
    drawing.draw();
    const Vec2 middle = editing.panels->viewport().size * 0.5F;
    const auto pick = [&](Vec2 at) {
        return editing.ok("editor.pick", "{\"at\": [" + std::to_string(at.x) + ", " +
                                             std::to_string(at.y) + "]}")["id"];
    };
    CHECK(pick(middle) == json::Value("crate"));
    CHECK(pick(middle + Vec2{150.0F, 100.0F}) == json::Value("floor"));

    editing.click(in_window(editing, middle));
    editing.ok("editor.tool", R"({"tool": "move"})");
    drawing.draw();
    const auto* x_axis = handle(editing, editor::Editor::Part::X);
    REQUIRE(x_axis != nullptr);
    mouse(editing, input::MouseButton::Left, in_window(editing, x_axis->at), true);
    move_to(editing, in_window(editing, x_axis->at + Vec2{120.0F, 0.0F}));
    drawing.draw();
    editing.key(input::Key::Escape);
    mouse(editing, input::MouseButton::Left, in_window(editing, x_axis->at + Vec2{120.0F, 0.0F}),
          false);
    drawing.draw();
    CHECK(transform(editing, "crate", "Transform3D")["position"] == parse("[0.0, 0.5, 0.0]"));
    CHECK(pick(middle) == json::Value("crate"));

    for (const bool by_command : {false, true}) {
        CAPTURE(by_command);
        editing.ok("editor.tool", R"({"tool": "move"})");
        drawing.draw();
        const auto* axis = handle(editing, editor::Editor::Part::X);
        REQUIRE(axis != nullptr);
        mouse(editing, input::MouseButton::Left, in_window(editing, axis->at), true);
        move_to(editing, in_window(editing, axis->at + Vec2{120.0F, 0.0F}));
        if (by_command) {
            (void)editing.panels->run("world.query", json::Object{});
        } else {
            editing.ok("editor.tool", R"({"tool": "rotate"})");
        }
        CHECK(transform(editing, "crate", "Transform3D")["position"] == parse("[0.0, 0.5, 0.0]"));
        mouse(editing, input::MouseButton::Left, in_window(editing, axis->at + Vec2{140.0F, 0.0F}),
              false);
        CHECK(transform(editing, "crate", "Transform3D")["position"] == parse("[0.0, 0.5, 0.0]"));
    }

    editing.ok("editor.camera", R"({"reset": true})");
    json::Value turned = editing.ok("editor.camera", R"({"yaw": 0.5})");
    CHECK(turned["active"] == json::Value(true));
    CHECK(turned["distance"].as_double() > 0.0);
    CHECK(turned["target"].as_array()[1].as_double() < 9.0);
    drawing.draw();
    CHECK(pick(middle) == json::Value("crate"));
}

namespace {

class Scripted : public slash::ai::Provider {
public:
    explicit Scripted(std::vector<slash::ai::Message> replies) : replies_(std::move(replies)) {}

    [[nodiscard]] const slash::ai::Capabilities& capabilities() const override {
        return capabilities_;
    }

    [[nodiscard]] slash::Result<slash::ai::Response>
    complete(const slash::ai::Request& request, const slash::ai::StreamSink& sink = nullptr,
             const slash::ai::CancelFlag* /*cancel*/ = nullptr) override {
        while (gated.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const std::scoped_lock lock(mutex_);
        asked_.push_back(request);
        if (next_ >= replies_.size()) {
            return slash::make_error(slash::ErrorCode::InvalidArgument, "no more replies");
        }
        slash::ai::Response response;
        response.message = replies_[next_++];
        response.stop = response.message.tool_calls.empty() ? slash::ai::StopReason::End
                                                            : slash::ai::StopReason::ToolCalls;
        if (sink && !response.message.text.empty()) {
            sink(response.message.text);
        }
        return response;
    }

    [[nodiscard]] std::vector<slash::ai::Request> asked() const {
        const std::scoped_lock lock(mutex_);
        return asked_;
    }

    std::atomic<bool> gated = false;

private:
    slash::ai::Capabilities capabilities_;
    std::vector<slash::ai::Message> replies_;
    std::size_t next_ = 0;
    std::vector<slash::ai::Request> asked_;
    mutable std::mutex mutex_;
};

slash::ai::Message calls(std::vector<slash::ai::ToolCall> tool_calls) {
    return {.role = slash::ai::Role::Assistant, .tool_calls = std::move(tool_calls)};
}

slash::ai::Message says(std::string text) {
    return {.role = slash::ai::Role::Assistant, .text = std::move(text)};
}

void finish(Editing& editing) {
    for (int i = 0; i < 2000 && editing.panels->prompting(); ++i) {
        editing.tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE_FALSE(editing.panels->prompting());
}

std::vector<editor::PromptLine::Kind> kinds(const Editing& editing) {
    std::vector<editor::PromptLine::Kind> out;
    for (const editor::PromptLine& line : editing.panels->prompt_log()) {
        out.push_back(line.kind);
    }
    return out;
}

}

TEST_CASE("a prompt edits the world through commands, as one undo step") {
    Editing editing;
    editing.ok("entity.create", R"({"id": "crate", "components": {
        "Transform2D": {"position": [0, 0]}}})");
    editing.ok("editor.select", R"({"ids": ["crate"]})");
    auto model = std::make_shared<Scripted>(std::vector<slash::ai::Message>{
        calls({{.id = "1",
                .name = "entity_create",
                .arguments = parse(R"({"id": "lamp", "components": {
                    "Transform2D": {"position": [10, 20]}}})")},
               {.id = "2",
                .name = "component_set",
                .arguments = parse(R"({"id": "crate", "components": {
                    "Transform2D": {"position": [50, 0]}}})")}}),
        calls({{.id = "3", .name = "entity_destroy", .arguments = parse(R"({"id": "nobody"})")}}),
        says("Added a lamp and moved the crate.")});
    editing.panels->set_assistant(model, "scripted");

    REQUIRE(editing.panels->prompt("add a lamp, and move this right").ok());
    CHECK(editing.panels->prompting());
    CHECK_FALSE(editing.panels->prompt("again").ok());
    finish(editing);

    CHECK((editing.session->world().find("lamp") != entt::null));
    CHECK(transform(editing, "crate", "Transform2D")["position"] == parse("[50, 0]"));
    using Kind = editor::PromptLine::Kind;
    CHECK(kinds(editing) == std::vector<Kind>{Kind::Person, Kind::Command, Kind::Command,
                                              Kind::Command, Kind::Error, Kind::Reply});
    CHECK(editing.panels->prompt_log()[1].text.starts_with("entity.create {"));
    CHECK(editing.panels->prompt_log().back().text == "Added a lamp and moved the crate.");
    CHECK(editing.ok("editor.state")["prompt"]["last"] ==
          json::Value("Added a lamp and moved the crate."));

    const std::vector<slash::ai::Request> asked = model->asked();
    REQUIRE(asked.size() == 3);
    const slash::ai::Message& system = asked[0].messages.front();
    CHECK(system.role == slash::ai::Role::System);
    CHECK(system.text.find(R"("id":"crate")") != std::string::npos);
    const auto has_tool = [&](std::string_view name) {
        return std::ranges::any_of(asked[0].tools,
                                   [&](const slash::ai::ToolSpec& t) { return t.name == name; });
    };
    CHECK(has_tool("entity_create"));
    CHECK(has_tool("editor_select"));
    CHECK(has_tool("code_edit"));
    CHECK_FALSE(has_tool("play"));
    CHECK_FALSE(has_tool("scene_open"));
    CHECK(asked[1].messages.size() == 5);
    CHECK(asked[1].messages.back().role == slash::ai::Role::Tool);

    json::Value undone = editing.ok("undo");
    CHECK(undone["undone"] == json::Value("prompt: add a lamp, and move this right"));
    CHECK((editing.session->world().find("lamp") == entt::null));
    CHECK(transform(editing, "crate", "Transform2D")["position"] == parse("[0, 0]"));
    editing.ok("redo");
    CHECK((editing.session->world().find("lamp") != entt::null));
}

TEST_CASE("a prompt runs only the tools it offers, sends only the project's images, and keeps "
          "undo straight") {
    Editing editing;
    editing.ok("entity.create", R"({"id": "crate", "components": {
        "Transform2D": {"position": [0, 0]}}})");
    auto model = std::make_shared<Scripted>(std::vector<slash::ai::Message>{
        calls({{.id = "1", .name = "scene_new", .arguments = parse("{}")},
               {.id = "2", .name = "undo", .arguments = parse("{}")},
               {.id = "3",
                .name = "component_set",
                .arguments = parse(R"({"id": "crate", "components": {
                    "Transform2D": {"position": [9, 0]}}})")}}),
        says("Moved it."),
        calls({{.id = "4",
                .name = "component_set",
                .arguments = parse(R"({"id": "crate", "components": {
                    "Transform2D": {"position": [20, 0]}}})")}}),
        says("Waited."), says("Late."), says("Again.")});
    editing.panels->set_assistant(model, "scripted");

    REQUIRE(editing.panels->prompt("move it").ok());
    finish(editing);
    CHECK((editing.session->world().find("crate") != entt::null));
    CHECK(transform(editing, "crate", "Transform2D")["position"] == parse("[9, 0]"));
    std::vector<slash::ai::Request> asked = model->asked();
    REQUIRE(asked.size() == 2);
    const std::vector<slash::ai::Message>& round = asked[1].messages;
    REQUIRE(round.size() == 6);
    CHECK(round[3].tool_call_id == "1");
    CHECK(round[3].is_error);
    CHECK(round[3].text.find("not a tool here") != std::string::npos);
    CHECK(round[4].is_error);
    CHECK_FALSE(round[5].is_error);
    CHECK(editing.ok("undo")["undone"] == json::Value("prompt: move it"));

    CHECK_FALSE(editing.panels->prompt("look at @../secret.png").ok());
    CHECK_FALSE(editing.panels->prompt("look", {.images = {"/etc/secret.png"}}).ok());
    CHECK_FALSE(editing.panels->prompting());

    model->gated = true;
    REQUIRE(editing.panels->prompt("wait").ok());
    CHECK_FALSE(editing.panels->run("entity.create", parse(R"({"id": "mine"})")).ok);
    CHECK((editing.session->world().find("mine") == entt::null));
    CHECK_FALSE(editing.panels->play().ok());
    editing.ok("redo");
    model->gated = false;
    finish(editing);
    CHECK(transform(editing, "crate", "Transform2D")["position"] == parse("[20, 0]"));
    CHECK(editing.panels->prompt_log().back().text.find("history changed") != std::string::npos);
    CHECK(editing.ok("undo")["undone"] == json::Value("component.set"));

    model->gated = true;
    REQUIRE(editing.panels->prompt("stop me").ok());
    editing.panels->stop_prompt();
    model->gated = false;
    REQUIRE(editing.panels->prompt("again").ok());
    finish(editing);
    asked = model->asked();
    const auto again = std::ranges::find_if(asked, [](const slash::ai::Request& request) {
        return request.messages.back().text == "again";
    });
    REQUIRE(again != asked.end());
    const std::vector<slash::ai::Message>& last = again->messages;
    REQUIRE(last.size() >= 3);
    CHECK(last[last.size() - 1].role == slash::ai::Role::User);
    CHECK(last[last.size() - 2].role == slash::ai::Role::Assistant);
    CHECK(last[last.size() - 3].role == slash::ai::Role::User);
}

TEST_CASE("a prompt's rounds are one history change, however long the model takes") {
    const std::string root = "editor_prompt_history";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    std::unique_ptr<slash::history::Recorder> recorder;
    {
        auto now = std::make_shared<std::int64_t>(1795352703120);
        slash::history::RecorderOptions options;
        options.project_root = root;
        options.writer = {"m1", "s1"};
        options.clock = [now] { return *now += 4000; };
        auto opened = slash::history::Recorder::open(std::move(options));
        REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
        recorder = std::move(opened).value();
    }
    {
        Editing editing(root, recorder.get());
        auto model = std::make_shared<Scripted>(std::vector<slash::ai::Message>{
            calls({{.id = "1", .name = "entity_create", .arguments = parse(R"({"id": "lamp"})")}}),
            calls({{.id = "2",
                    .name = "component_set",
                    .arguments = parse(R"({"id": "lamp", "components": {
                        "Transform2D": {"position": [5, 0]}}})")}}),
            says("Added a lamp.")});
        editing.panels->set_assistant(model, "scripted");
        REQUIRE(editing.panels->prompt("add a lamp").ok());
        finish(editing);
    }
    auto changes = slash::history::read_changes(recorder->store());
    REQUIRE(changes.ok());
    REQUIRE(changes.value().size() == 1);
    CHECK(changes.value()[0].entries.size() == 2);
    CHECK(changes.value()[0].label == "prompt: add a lamp");
    recorder.reset();
    std::filesystem::remove_all(root);
}

TEST_CASE("an editor closed mid-prompt lets go of the history change") {
    const std::string root = "editor_prompt_history_closed";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    std::unique_ptr<slash::history::Recorder> recorder;
    {
        auto now = std::make_shared<std::int64_t>(1795352703120);
        slash::history::RecorderOptions options;
        options.project_root = root;
        options.writer = {"m1", "s1"};
        options.clock = [now] { return *now += 4000; };
        auto opened = slash::history::Recorder::open(std::move(options));
        REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
        recorder = std::move(opened).value();
    }
    {
        Editing editing(root, recorder.get());
        auto model = std::make_shared<Scripted>(std::vector<slash::ai::Message>{says("Later.")});
        editing.panels->set_assistant(model, "scripted");
        REQUIRE(editing.panels->prompt("add a lamp").ok());
        REQUIRE(editing.panels->prompting());
        editing.panels.reset();
        editing.ok("entity.create", R"({"id": "lamp"})");
        editing.ok("entity.create", R"({"id": "post"})");
    }
    auto changes = slash::history::read_changes(recorder->store());
    REQUIRE(changes.ok());
    CHECK(changes.value().size() == 2);
    recorder.reset();
    std::filesystem::remove_all(root);
}

TEST_CASE("prompts send images and the view, and hold undo while they run") {
    Editing editing;
    auto model = std::make_shared<Scripted>(
        std::vector<slash::ai::Message>{says("It is blue."), says("Done."), says("Later.")});
    editing.panels->set_assistant(model, "scripted");

    const command::Reply missing =
        editing.session->call("editor.prompt", parse(R"({"text": "like @no/such.png"})"));
    CHECK_FALSE(missing.ok);
    CHECK(missing.message.starts_with("/images/0: "));

    editing.ok("entity.create", R"({"id": "sky", "components": {
        "Widget": {"anchor_right": 1, "anchor_bottom": 1},
        "ColorFill": {"color": [0, 0, 1, 1]}}})");
    Drawing drawing(editing);
    drawing.draw();
    editing.ok("editor.prompt", R"({"text": "what color is it?", "view": true})");
    CHECK(editing.panels->wants_view());
    drawing.draw();
    CHECK_FALSE(editing.panels->wants_view());
    finish(editing);
    std::vector<slash::ai::Request> asked = model->asked();
    REQUIRE(asked.size() == 1);
    const slash::ai::Message& person = asked[0].messages.back();
    REQUIRE(person.images.size() == 1);
    CHECK(person.images[0].media_type == "image/png");
    CHECK(person.images[0].data.starts_with("\x89PNG"));
    CHECK(editing.panels->prompt_log().front().text == "what color is it? [the view]");

    editing.ok("editor.prompt", R"({"text": "thanks"})");
    finish(editing);
    asked = model->asked();
    REQUIRE(asked.size() == 2);
    CHECK(asked[1].messages.size() == 4);

    model->gated = true;
    editing.panels->new_chat();
    CHECK(editing.panels->prompt_log().empty());
    editing.ok("editor.prompt", R"({"text": "one more"})");
    CHECK(editing.panels->prompting());
    const std::uint64_t revision = editing.session->revision();
    editing.click(editing.center_of("undo"));
    editing.tick();
    CHECK(editing.session->revision() == revision);
    CHECK(editing.panels->console().back().text.starts_with("wait for the prompt"));
    editing.click(editing.center_of("prompt_stop"));
    editing.tick();
    CHECK_FALSE(editing.panels->prompting());
    CHECK(editing.panels->prompt_log().back().text == "stopped");
    model->gated = false;

    editing.ok("editor.play");
    const command::Reply playing =
        editing.session->call("editor.prompt", parse(R"({"text": "x"})"));
    CHECK_FALSE(playing.ok);
    CHECK(playing.message.starts_with("the game is playing"));
}

TEST_CASE("the code panel opens, saves and marks the game's C++") {
    const std::string root = "editor_code_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/src").ok());
    REQUIRE(slash::platform::write_file(root + "/project.json",
                                        R"({"name": "Code", "gameplay": {"sources": ["src"]}})")
                .ok());
    REQUIRE(
        slash::platform::write_file(root + "/src/game.cpp", "int score() { return 1; }\n").ok());
    {
        Editing editing(root);
        editing.tick();
        CHECK_FALSE(editing.panels->code_shown());

        CHECK(editing.click(editing.center_of("code_toggle")));
        editing.tick();
        CHECK(editing.panels->code_shown());
        CHECK_FALSE(editing.panels->world()
                        ->ecs()
                        .get<world::Widget>(editing.panels->world()->find("viewport"))
                        .visible);
        CHECK(editing.click(editing.center_of("code_file_0")));
        editing.tick();
        CHECK(editing.panels->code_path() == "src/game.cpp");
        CHECK(editing.panels->code_text() == "int score() { return 1; }\n");
        CHECK_FALSE(editing.panels->code_dirty());

        editing.panels->set_code_text("int score() { return 2; }\n");
        CHECK(editing.panels->code_dirty());
        editing.tick();
        CHECK(editing.panels->world()
                  ->ecs()
                  .get<world::Label>(editing.panels->world()->find("code_title"))
                  .text == "src/game.cpp (unsaved)");
        input::Event save;
        save.type = input::EventType::Key;
        save.key = input::Key::S;
        save.modifiers.ctrl = true;
        save.pressed = true;
        CHECK(editing.panels->handle(save));
        CHECK_FALSE(editing.panels->code_dirty());
        CHECK(slash::platform::read_file(root + "/src/game.cpp").value() ==
              "int score() { return 2; }\n");
        CHECK(editing.panels->console()[editing.panels->console().size() - 2].text.starts_with(
            "> code.write"));
        CHECK(editing.ok("editor.state")["code"] ==
              parse(R"({"dirty": false, "errors": 0, "path": "src/game.cpp", "shown": true,
                        "warnings": 0})"));

        editing.ok("code.edit", R"({"path": "src/game.cpp",
                                   "edits": [{"find": "2", "replace": "3"}]})");
        editing.tick();
        CHECK(editing.panels->code_text() == "int score() { return 3; }\n");
        editing.ok("undo");
        editing.tick();
        CHECK(editing.panels->code_text() == "int score() { return 2; }\n");

        bool broken = true;
        int built = 0;
        json::Value no_params;
        no_params["type"] = "object";
        editing.commands.add({
            .name = "build.check",
            .description = "Stands in for the compiler.",
            .capabilities = {command::Capability::Read},
            .effect = command::Effect::Read,
            .params = no_params,
            .handler =
                [&](command::Session&, const json::Value&) {
                    return command::Reply::success(
                        broken ? parse(R"({"ok": false, "checked": ["src/game.cpp"],
                        "errors": [{"file": "src/game.cpp", "line": 1, "column": 27,
                                    "message": "expected ';'"}],
                        "warnings": [{"file": "src/other.cpp", "line": 4, "column": 1,
                                      "message": "unused"}]})")
                               : parse(R"({"ok": true, "checked": ["src/game.cpp"]})"));
                },
        });
        editing.commands.add({
            .name = "gameplay.build",
            .description = "Stands in for the build.",
            .capabilities = {command::Capability::Read},
            .effect = command::Effect::Read,
            .params = no_params,
            .handler =
                [&](command::Session&, const json::Value&) {
                    ++built;
                    return command::Reply::success(parse(R"({"reload": {}})"));
                },
        });
        editing.panels->set_code_text("int score() { return 2 }\n");
        REQUIRE(editing.panels->save_code().ok());
        REQUIRE(editing.panels->code_problems().size() == 2);
        CHECK(editing.panels->code_problems()[0] == editor::CodeProblem{.file = "src/game.cpp",
                                                                        .line = 1,
                                                                        .column = 27,
                                                                        .message = "expected ';'",
                                                                        .error = true});
        CHECK(built == 0);
        const auto& area = editing.panels->world()->ecs().get<world::TextArea>(
            editing.panels->world()->find("code_text"));
        REQUIRE(area.gutters.size() == 1);
        REQUIRE(area.gutters[0].lines.size() == 1);
        CHECK(area.gutters[0].lines[0].line == 0);
        CHECK(editing.panels->world()
                  ->ecs()
                  .get<world::Label>(editing.panels->world()->find("code_problems"))
                  .text == "src/game.cpp:1:27: expected ';'\nsrc/other.cpp:4:1: warning: unused");
        CHECK(editing.ok("editor.state")["code"]["errors"] == json::Value(1));
        broken = false;
        editing.panels->set_code_text("int score() { return 2; }\n");
        REQUIRE(editing.panels->save_code().ok());
        CHECK(editing.panels->code_problems().empty());
        CHECK(built == 1);
        CHECK(editing.panels->world()
                  ->ecs()
                  .get<world::Label>(editing.panels->world()->find("code_problems"))
                  .text == "Compiles; swapped into the world");

        editing.ok("editor.code", R"({"shown": false})");
        CHECK_FALSE(editing.panels->code_shown());
        const command::Reply missing =
            editing.session->call("editor.code", parse(R"({"path": "src/none.cpp"})"));
        CHECK_FALSE(missing.ok);
        editing.ok("editor.code", R"({"path": "src/game.cpp"})");
        CHECK(editing.panels->code_shown());

        REQUIRE(slash::platform::write_file(root + "/src/other.cpp", "int other;\n").ok());
        editing.panels->set_code_text("int score() { return 9; }\n");
        CHECK_FALSE(editing.panels->open_code("src/other.cpp").ok());
        CHECK_FALSE(editing.session->call("editor.code", parse(R"({"path": "src/other.cpp"})")).ok);
        CHECK(editing.panels->code_path() == "src/game.cpp");
        CHECK(editing.panels->code_text() == "int score() { return 9; }\n");

        REQUIRE(slash::platform::write_file(root + "/src/game.cpp", "int score() { return 7; }\n")
                    .ok());
        CHECK_FALSE(editing.panels->save_code().ok());
        CHECK(slash::platform::read_file(root + "/src/game.cpp").value() ==
              "int score() { return 7; }\n");
        REQUIRE(editing.panels->save_code().ok());
        CHECK(slash::platform::read_file(root + "/src/game.cpp").value() ==
              "int score() { return 9; }\n");
        editing.panels->set_code_text("int score() { return 10; }\n");
        editing.ok("editor.code", R"({"path": "src/other.cpp", "discard": true})");
        CHECK(editing.panels->code_path() == "src/other.cpp");
    }
    std::filesystem::remove_all(root);
}

namespace {

void palette_keys(Editing& editing) {
    input::Event event;
    event.type = input::EventType::Key;
    event.key = input::Key::P;
    event.modifiers.ctrl = true;
    event.modifiers.shift = true;
    event.pressed = true;
    CHECK(editing.panels->handle(event));
    event.pressed = false;
    CHECK(editing.panels->handle(event));
}

std::vector<std::string> field_names(const Editing& editing) {
    std::vector<std::string> names;
    for (const editor::PaletteField& field : editing.panels->palette_fields()) {
        names.push_back(field.name + (field.required ? "*" : "") + ":" + field.type);
    }
    return names;
}

const std::string& field_text(const Editing& editing, std::string_view param) {
    for (const editor::PaletteField& field : editing.panels->palette_fields()) {
        if (field.name == param) {
            return editing.panels->world()
                ->ecs()
                .get<world::TextField>(editing.panels->world()->find(field.control))
                .text;
        }
    }
    FAIL("no such field");
    static const std::string kNone;
    return kNone;
}

}

TEST_CASE("the command palette finds any command and runs it from a form") {
    Editing editing;
    editing.tick();
    CHECK_FALSE(editing.panels->palette_open());

    palette_keys(editing);
    editing.tick();
    REQUIRE(editing.panels->palette_open());
    CHECK(editing.panels->palette_matches().size() == 50);
    editing.type("entity.cr");
    editing.tick();
    REQUIRE_FALSE(editing.panels->palette_matches().empty());
    CHECK(editing.panels->palette_matches().front() == "entity.create");
    editing.panels->set_palette_query("restore snapshot");
    CHECK(std::find(editing.panels->palette_matches().begin(),
                    editing.panels->palette_matches().end(),
                    "world.restore") != editing.panels->palette_matches().end());
    editing.panels->set_palette_query("entity.cr");

    editing.key(input::Key::Enter);
    editing.tick();
    CHECK(editing.panels->palette_command() == "entity.create");
    CHECK(field_names(editing) ==
          std::vector<std::string>{"components:object", "extends:string", "id:string"});

    editing.panels->set_palette_value("id", "crate");
    editing.panels->set_palette_value("components", R"({"Transform2D": {"position": [5, 6]}})");
    CHECK(editing.click(editing.center_of("palette_run")));
    editing.tick();
    json::Value made = editing.ok("entity.get", R"({"id": "crate"})");
    CHECK(made["components"]["Transform2D"]["position"] == parse("[5.0, 6.0]"));
    CHECK(editing.panels->console()[editing.panels->console().size() - 2].text.starts_with(
        "> entity.create"));
    CHECK(editing.ok("editor.state")["palette"] ==
          parse(R"({"command": "entity.create", "matches": 1, "query": "entity.cr",
                    "result": "{\"id\":\"crate\"}"})"));

    editing.panels->set_palette_value("id", "barrel");
    editing.panels->set_palette_value("components", "{oops");
    const command::Reply bad = editing.panels->palette_run();
    CHECK_FALSE(bad.ok);
    CHECK(bad.message.starts_with("components isn't JSON"));
    CHECK((editing.session->world().find("barrel") == entt::null));

    editing.ok("editor.select", R"({"ids": ["crate"]})");
    REQUIRE(editing.panels->palette_pick("entity.get").ok());
    CHECK(field_names(editing).front() == "id*:string");
    CHECK(field_text(editing, "id") == "crate");
    CHECK(editing.panels->palette_run().ok);
    CHECK_FALSE(editing.panels->palette_pick("no.such").ok());
    CHECK(editing.click(editing.center_of("palette_back")));
    editing.tick();
    CHECK(editing.panels->palette_command().empty());
    editing.key(input::Key::Escape);
    editing.tick();
    CHECK_FALSE(editing.panels->palette_open());
    CHECK(editing.ok("editor.state").find("palette") == nullptr);

    CHECK(editing.click(editing.center_of("palette_toggle")));
    editing.tick();
    CHECK(editing.panels->palette_open());

    json::Value seen;
    editing.commands.add({
        .name = "thing.use",
        .description = "Stands in for a command about something other than entities.",
        .capabilities = {command::Capability::Read},
        .effect = command::Effect::Read,
        .params = parse(R"({"type": "object", "properties": {"id": {"type": "string"},
                           "mode": {"enum": ["fast", "slow"]}}})"),
        .handler =
            [&](command::Session&, const json::Value& params) {
                seen = params;
                return command::Reply::success(json::Object{});
            },
    });
    REQUIRE(editing.panels->palette_pick("thing.use").ok());
    CHECK(field_text(editing, "id").empty());
    editing.panels->set_palette_value("mode", "slow");
    REQUIRE(editing.panels->palette_run().ok);
    CHECK(seen == parse(R"({"mode": "slow"})"));

    editing.panels->open_palette(false);
    editing.panels->open_palette(true);
    editing.tick();
    CHECK(editing.panels->palette_command().empty());
}

TEST_CASE("the asset library panel finds assets and places them in the viewport, one undo each") {
    const std::string root = "editor_assets_project";
    std::filesystem::remove_all(root);
    REQUIRE(std::filesystem::create_directories(root));
    Editing editing(root);
    const json::Value library = parse(R"([
        {"id": "a1b2c3d4e5f6", "type": "image", "format": "png", "description": "Red heart icon"},
        {"id": "0123456789ab", "type": "model", "format": "glb", "description": "Wooden crate"},
        {"id": "fedcba987654", "type": "sound", "format": "wav", "description": "Coin pickup"}])");
    std::vector<std::string> used;
    json::Value open;
    open["type"] = "object";
    const auto find = [&](const std::string& start) -> const json::Value* {
        for (const json::Value& asset : library.as_array()) {
            if (asset.find("id")->as_string().starts_with(start)) {
                return &asset;
            }
        }
        return nullptr;
    };
    editing.commands.add({
        .name = "asset.search",
        .description = "Stands in for the library's search.",
        .capabilities = {command::Capability::Read},
        .effect = command::Effect::Read,
        .params = open,
        .handler =
            [&](command::Session&, const json::Value& params) {
                const json::Value* text = params.find("text");
                json::Array found;
                for (const json::Value& asset : library.as_array()) {
                    const std::string& about = asset.find("description")->as_string();
                    if (text == nullptr || about.find(text->as_string()) != std::string::npos) {
                        found.push_back(asset);
                    }
                }
                json::Value out;
                out["assets"] = std::move(found);
                return command::Reply::success(std::move(out));
            },
    });
    editing.commands.add({
        .name = "asset.info",
        .description = "Stands in for the library's records.",
        .capabilities = {command::Capability::Read},
        .effect = command::Effect::Read,
        .params = open,
        .handler =
            [&](command::Session&, const json::Value& params) {
                const json::Value* asset = find(params.find("id")->as_string());
                return asset != nullptr ? command::Reply::success(*asset)
                                        : command::Reply::failure(-32001, "no such asset");
            },
    });
    editing.commands.add({
        .name = "asset.use",
        .description = "Stands in for copying an asset into the project, which, as the "
                       "library's does, leaves no undo step.",
        .capabilities = {command::Capability::Read},
        .effect = command::Effect::Read,
        .params = open,
        .handler =
            [&](command::Session&, const json::Value& params) {
                used.push_back(params.find("id")->as_string() + " " +
                               params.find("path")->as_string());
                REQUIRE(slash::platform::create_directories(root + "/assets").ok());
                REQUIRE(slash::platform::write_file(root + "/" + params.find("path")->as_string(),
                                                    "asset bytes")
                            .ok());
                json::Value out;
                out["path"] = *params.find("path");
                return command::Reply::success(std::move(out));
            },
    });
    editing.ok("entity.create", R"({"id": "marker"})");
    editing.tick();

    CHECK(editing.click(editing.center_of("assets_tab")));
    editing.tick();
    REQUIRE(editing.panels->assets_shown());
    CHECK(editing.panels->asset_rows().size() == 3);
    CHECK(editing.click(editing.center_of("asset_query")));
    editing.tick();
    editing.type("heart");
    editing.tick();
    REQUIRE(editing.panels->asset_rows().size() == 1);
    CHECK(editing.panels->asset_rows()[0] ==
          editor::AssetRow{.id = "a1b2c3d4e5f6", .type = "image", .description = "Red heart icon"});

    CHECK(editing.click(editing.center_of("asset_row_0")));
    editing.tick();
    CHECK(editing.panels->armed_asset() == "a1b2c3d4e5f6");
    CHECK(editing.ok("editor.state")["assets"] ==
          parse(R"({"armed": "a1b2c3d4e5f6", "listed": 1, "shown": true})"));
    const Vec2 corner = editing.panels->viewport().position;
    CHECK(editing.click(corner + Vec2{100.0F, 80.0F}));
    editing.tick();
    CHECK(editing.panels->armed_asset().empty());
    CHECK(used == std::vector<std::string>{"a1b2c3d4e5f6 assets/red-heart-icon-a1b2c3.png"});
    REQUIRE(editing.panels->selection().size() == 1);
    const std::string sprite = editing.panels->selection().front();
    json::Value placed = editing.ok("entity.get", R"({"id": ")" + sprite + R"("})");
    CHECK(placed["components"]["Sprite2D"]["texture"] ==
          json::Value("assets/red-heart-icon-a1b2c3.png"));
    CHECK(placed["components"]["Transform2D"]["position"] == parse("[100.0, 80.0]"));

    CHECK(std::filesystem::exists(root + "/assets/red-heart-icon-a1b2c3.png"));
    editing.ok("undo");
    CHECK((editing.session->world().find(sprite) == entt::null));
    CHECK_FALSE(std::filesystem::exists(root + "/assets/red-heart-icon-a1b2c3.png"));
    CHECK((editing.session->world().find("marker") != entt::null));
    editing.ok("redo");
    CHECK(std::filesystem::exists(root + "/assets/red-heart-icon-a1b2c3.png"));
    REQUIRE(slash::platform::write_file(root + "/assets/red-heart-icon-a1b2c3.png", "edited").ok());
    editing.ok("editor.place", R"({"id": "a1b2"})");
    CHECK(used.size() == 1);
    CHECK(slash::platform::read_file(root + "/assets/red-heart-icon-a1b2c3.png").value() ==
          "edited");
    editing.ok("undo");
    CHECK(std::filesystem::exists(root + "/assets/red-heart-icon-a1b2c3.png"));

    json::Value model = editing.ok("editor.place", R"({"id": "0123", "at": [10, 10]})");
    CHECK(model["path"] == json::Value("assets/wooden-crate-012345.glb"));
    json::Value crate =
        editing.ok("entity.get", R"({"id": ")" + model["entity"].as_string() + R"("})");
    CHECK(crate["components"]["Model3D"]["mesh"] == json::Value("assets/wooden-crate-012345.glb"));
    CHECK(crate["components"]["Transform3D"]["position"] == parse("[0.0, 0.0, 0.0]"));
    json::Value sound = editing.ok("editor.place", R"({"id": "fedcba"})");
    CHECK(sound["path"] == json::Value("assets/coin-pickup-fedcba.wav"));
    CHECK(sound.find("entity") == nullptr);
    editing.ok("undo");
    CHECK_FALSE(std::filesystem::exists(root + "/assets/coin-pickup-fedcba.wav"));
    CHECK_FALSE(editing.session->call("editor.place", parse(R"({"id": "nope"})")).ok);

    editing.ok("entity.create", R"({"id": "eye", "components": {
        "Transform3D": {"position": [0, 10, 10], "rotation": [-0.7853982, 0, 0]},
        "Camera3D": {"current": true}}})");
    Drawing drawing(editing);
    drawing.draw();
    const Vec2 lower = (editing.panels->viewport().size * 0.5F) + Vec2{0.0F, 100.0F};
    json::Value grounded =
        editing.ok("editor.place", "{\"id\": \"0123\", \"at\": [" + std::to_string(lower.x) + ", " +
                                       std::to_string(lower.y) + "]}");
    json::Value spot = editing.ok("entity.get", R"({"id": ")" + grounded["entity"].as_string() +
                                                    R"(", "components": ["Transform3D"]})");
    const json::Array& at = spot["components"]["Transform3D"]["position"].as_array();
    CHECK(at[1].as_double() == doctest::Approx(0.0));
    CHECK(at[2].as_double() > 0.5);
    CHECK(at[2].as_double() < 10.0);

    editing.ok("editor.play");
    CHECK_FALSE(editing.session->call("editor.place", parse(R"({"id": "a1b2"})")).ok);
    editing.ok("editor.stop");
    std::filesystem::remove_all(root);
}

TEST_CASE("the Scenes tab lists the project's scenes and opens one here or in a new window") {
    const std::string root = "editor_test_scenes";
    std::filesystem::remove_all(root);
    REQUIRE(std::filesystem::create_directories(root));
    Editing editing(root);
    editing.ok("entity.create", R"({"id": "hero"})");
    editing.ok("scene.save", R"({"path": "main.scene.json"})");
    editing.ok("scene.new");
    editing.ok("entity.create", R"({"id": "rock"})");
    CHECK(editing.session->unsaved());
    editing.ok("scene.save", R"({"path": "levels/cave.scene.json"})");
    CHECK_FALSE(editing.session->unsaved());
    std::vector<std::string> windows;
    editing.panels->set_window_opener([&](const std::string& path) -> slash::Result<void> {
        windows.push_back(path);
        return {};
    });
    editing.tick();

    CHECK(editing.click(editing.center_of("scenes_tab")));
    editing.tick();
    REQUIRE(editing.panels->scenes_shown());
    CHECK_FALSE(editing.panels->assets_shown());
    CHECK(editing.panels->scene_files() ==
          std::vector<std::string>{"levels/cave.scene.json", "main.scene.json"});

    CHECK(editing.click(editing.center_of("scene_file_1")));
    editing.tick();
    CHECK(editing.session->scene_path() == "main.scene.json");
    CHECK((editing.session->world().find("hero") != entt::null));
    CHECK(windows.empty());

    editing.ok("entity.create", R"({"id": "torch"})");
    CHECK(editing.session->unsaved());
    CHECK(editing.click(editing.center_of("scene_file_0")));
    editing.tick();
    CHECK(windows == std::vector<std::string>{"levels/cave.scene.json"});
    CHECK(editing.session->scene_path() == "main.scene.json");
    CHECK((editing.session->world().find("torch") != entt::null));
    editing.ok("undo");
    CHECK(editing.session->unsaved());
    editing.ok("scene.save");
    CHECK_FALSE(editing.session->unsaved());
    editing.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "lamp"}},
        {"command": "scene.save", "params": {}}]})");
    CHECK_FALSE(editing.session->unsaved());
    editing.ok("editor.play");
    editing.ok("entity.create", R"({"id": "spark"})");
    CHECK(editing.session->unsaved());
    editing.ok("editor.stop");
    CHECK_FALSE(editing.session->unsaved());

    editing.panels->set_attached("20261207-120000-agent");
    CHECK(editing.panels->state().find("attached")->as_string() == "20261207-120000-agent");
    REQUIRE(editing.panels->open_scene_file("main.scene.json").ok());
    CHECK(windows.size() == 2);
    editing.panels->set_attached({});

    CHECK(editing.click(editing.center_of("scene_tab")));
    editing.tick();
    CHECK_FALSE(editing.panels->scenes_shown());
    CHECK(editing.panels->world()
              ->ecs()
              .get<world::Widget>(editing.panels->world()->find("scene_scroll"))
              .visible);
    CHECK_FALSE(editing.panels->world()
                    ->ecs()
                    .get<world::Widget>(editing.panels->world()->find("scenes_scroll"))
                    .visible);
    std::filesystem::remove_all(root);
}

TEST_CASE("a 3D pick between identical boxes takes the smaller ID whatever the creation order") {
    const std::vector<std::vector<std::string>> orders = {
        {"a", "b", "c", "d"}, {"d", "c", "b", "a"}, {"c", "a", "d", "b"}, {"b", "d", "a", "c"}};
    for (const std::vector<std::string>& order : orders) {
        Editing editing;
        editing.ok("entity.create", R"({"id": "eye", "components": {
            "Transform3D": {"position": [0, 0, 5]}, "Camera3D": {"current": true}}})");
        for (const std::string& id : order) {
            editing.ok("entity.create",
                       "{\"id\": \"" + id +
                           "\", \"components\": {"
                           "\"Transform3D\": {}, \"Model3D\": {}, \"BoxGeometry\": {}}}");
        }
        Drawing drawing(editing);
        drawing.draw();
        const Vec2 middle = editing.panels->viewport().size * 0.5F;
        CHECK(editing.ok("editor.pick", "{\"at\": [" + std::to_string(middle.x) + ", " +
                                            std::to_string(middle.y) + "]}")["id"] ==
              json::Value("a"));
    }
}

TEST_CASE("starting a new chat removes the old chat's lines from the panel") {
    Editing editing;
    auto model = std::make_shared<Scripted>(std::vector<slash::ai::Message>{says("Hello.")});
    editing.panels->set_assistant(model, "scripted");
    editing.ok("editor.prompt", R"({"text": "hi"})");
    finish(editing);
    editing.tick();
    const world::World& shown = *editing.panels->world();
    CHECK((shown.find("prompt_line_0") != entt::null));

    editing.panels->new_chat();
    editing.tick();
    CHECK((shown.find("prompt_line_0") == entt::null));
    CHECK((shown.find("prompt_line_1") == entt::null));
    CHECK(shown.ecs().get<world::Widget>(shown.find("prompt_list")).children.empty());
}

TEST_CASE("the code panel's file list drops the rows of files that are gone") {
    const std::string root = "editor_code_rows_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/src").ok());
    REQUIRE(slash::platform::write_file(root + "/project.json",
                                        R"({"name": "Rows", "gameplay": {"sources": ["src"]}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/src/a.cpp", "int a() { return 1; }\n").ok());
    REQUIRE(slash::platform::write_file(root + "/src/b.cpp", "int b() { return 2; }\n").ok());
    {
        Editing editing(root);
        editing.tick();
        editing.panels->show_code(true);
        editing.tick();
        const world::World& shown = *editing.panels->world();
        CHECK((shown.find("code_file_1") != entt::null));
        CHECK(shown.ecs().get<world::Widget>(shown.find("code_files")).children.size() == 2);

        REQUIRE(slash::platform::remove_file(root + "/src/b.cpp").ok());
        editing.ok("entity.create", R"({"id": "marker"})");
        editing.tick();
        CHECK((shown.find("code_file_0") != entt::null));
        CHECK((shown.find("code_file_1") == entt::null));
        CHECK(shown.ecs().get<world::Widget>(shown.find("code_files")).children.size() == 1);
    }
    std::filesystem::remove_all(root);
}

TEST_CASE("Ctrl+S saves the code panel's file while its text has focus") {
    const std::string root = "editor_code_focus_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/src").ok());
    REQUIRE(slash::platform::write_file(root + "/project.json",
                                        R"({"name": "Focus", "gameplay": {"sources": ["src"]}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/src/a.cpp", "int a() { return 1; }\n").ok());
    {
        Editing editing(root);
        editing.tick();
        editing.panels->show_code(true);
        editing.tick();
        CHECK(editing.click(editing.center_of("code_file_0")));
        editing.tick();
        REQUIRE(editing.panels->code_path() == "src/a.cpp");

        CHECK(editing.click(editing.center_of("code_text")));
        editing.tick();
        const world::World& shown = *editing.panels->world();
        REQUIRE(ui::focus_owner(shown) == shown.find("code_text"));

        editing.panels->set_code_text("int a() { return 5; }\n");
        REQUIRE(editing.panels->code_dirty());
        input::Event save;
        save.type = input::EventType::Key;
        save.key = input::Key::S;
        save.modifiers.ctrl = true;
        save.pressed = true;
        CHECK(editing.panels->handle(save));
        CHECK_FALSE(editing.panels->code_dirty());
        CHECK(slash::platform::read_file(root + "/src/a.cpp").value() == "int a() { return 5; }\n");
    }
    std::filesystem::remove_all(root);
}

TEST_CASE("a refused file click needs a second click only while the same edits are unsaved") {
    const std::string root = "editor_code_asked_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/src").ok());
    REQUIRE(slash::platform::write_file(root + "/project.json",
                                        R"({"name": "Asked", "gameplay": {"sources": ["src"]}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/src/a.cpp", "int a() { return 1; }\n").ok());
    REQUIRE(slash::platform::write_file(root + "/src/b.cpp", "int b() { return 2; }\n").ok());
    {
        Editing editing(root);
        editing.tick();
        editing.panels->show_code(true);
        editing.tick();
        CHECK(editing.click(editing.center_of("code_file_0")));
        editing.tick();
        REQUIRE(editing.panels->code_path() == "src/a.cpp");

        editing.panels->set_code_text("int a() { return 2; }\n");
        CHECK(editing.click(editing.center_of("code_file_1")));
        editing.tick();
        CHECK(editing.panels->code_path() == "src/a.cpp");

        REQUIRE(editing.panels->save_code().ok());
        editing.tick();
        editing.panels->set_code_text("int a() { return 3; }\n");
        CHECK(editing.click(editing.center_of("code_file_1")));
        editing.tick();
        CHECK(editing.panels->code_path() == "src/a.cpp");
        CHECK(editing.panels->code_text() == "int a() { return 3; }\n");

        CHECK(editing.click(editing.center_of("code_file_1")));
        editing.tick();
        CHECK(editing.panels->code_path() == "src/b.cpp");
    }
    std::filesystem::remove_all(root);
}

namespace {

struct Recording {
    std::string root;
    std::int64_t step = 4000;
    std::shared_ptr<std::int64_t> now = std::make_shared<std::int64_t>(1795352703120);
    std::unique_ptr<slash::history::Recorder> recorder;

    explicit Recording(std::string folder, std::int64_t clock_step = 4000)
        : root(std::move(folder)), step(clock_step) {
        std::filesystem::remove_all(root);
        REQUIRE(slash::platform::create_directories(root).ok());
        recorder = open({"m1", "s1"});
    }
    ~Recording() {
        recorder.reset();
        std::filesystem::remove_all(root);
    }
    Recording(const Recording&) = delete;
    Recording& operator=(const Recording&) = delete;
    Recording(Recording&&) = delete;
    Recording& operator=(Recording&&) = delete;

    [[nodiscard]] std::unique_ptr<slash::history::Recorder>
    open(slash::history::Writer writer) const {
        slash::history::RecorderOptions options;
        options.project_root = root;
        options.writer = std::move(writer);
        const std::shared_ptr<std::int64_t> clock = now;
        options.clock = [clock, by = step] { return *clock += by; };
        auto opened = slash::history::Recorder::open(std::move(options));
        REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
        return std::move(opened).value();
    }
};

bool exists(const Editing& editing, std::string_view id) {
    return editing.panels->world()->find(id) != entt::null;
}

bool shown(const Editing& editing, std::string_view id) {
    const world::World& panels = *editing.panels->world();
    return panels.ecs().get<world::Widget>(panels.find(id)).visible;
}

std::string text_of(const Editing& editing, std::string_view id) {
    const world::World& panels = *editing.panels->world();
    return panels.ecs().get<world::Button>(panels.find(id)).text;
}

void open_history(Editing& editing) {
    REQUIRE(editing.click(editing.center_of("history_tab")));
    editing.tick();
    REQUIRE(editing.panels->history_shown());
}

}

TEST_CASE("the History tab lists changes newest first with their clients") {
    Recording recording("editor_history_tab");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create", R"({"id": "crate"})");
    editing.ok("entity.create", R"({"id": "barrel"})");
    REQUIRE(slash::platform::write_file(recording.root + "/notes.txt", "hello").ok());
    editing.tick();
    CHECK_FALSE(editing.panels->history_shown());
    CHECK_FALSE(shown(editing, "history_scroll"));
    CHECK(editing.panels->history_rows().empty());

    open_history(editing);
    CHECK_FALSE(editing.panels->scenes_shown());
    CHECK_FALSE(editing.panels->assets_shown());
    CHECK(shown(editing, "history_scroll"));
    CHECK_FALSE(shown(editing, "scene_scroll"));
    CHECK_FALSE(shown(editing, "scene_add"));
    CHECK_FALSE(shown(editing, "scenes_scroll"));
    CHECK_FALSE(shown(editing, "assets_scroll"));
    const auto& rows = editing.panels->history_rows();
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].client == "outside");
    CHECK(rows[0].files == 1);
    CHECK(rows[1].client == "editor");
    CHECK(rows[1].label == "entity.create");
    CHECK(rows[1].added == 1);
    CHECK(rows[2].client == "editor");
    {
        json::Value all;
        all["limit"] = std::int64_t{3};
        const command::Reply logged = editing.session->call("history.log", all);
        REQUIRE(logged.ok);
        const json::Array& changes = logged.value.find("changes")->as_array();
        REQUIRE(changes.size() == 3);
        for (std::size_t i = 0; i < changes.size(); ++i) {
            CHECK(rows[i].id == json::string_at(changes[i], "id"));
            CHECK(rows[i].time == json::string_at(changes[i], "time").substr(11, 8));
        }
    }
    const std::string outside = text_of(editing, "history_row_0");
    CHECK(outside.find("outside \xC2\xB7 " + rows[0].time + " \xC2\xB7 1 entry") !=
          std::string::npos);
    CHECK(outside.find("1 file") != std::string::npos);
    const std::string made = text_of(editing, "history_row_1");
    CHECK(made.starts_with("entity.create\n"));
    CHECK(made.find("editor \xC2\xB7 ") != std::string::npos);
    CHECK(made.find("+1 \xE2\x88\x92"
                    "0 ~0") != std::string::npos);
    CHECK(editing.panels->history_note().empty());
    CHECK_FALSE(shown(editing, "history_more_row"));
    {
        const world::World& shown_world = *editing.panels->world();
        const ui::Layout placed = ui::layout(shown_world, *ui::fonts(shown_world), kWindow);
        const auto right_of = [&](const char* id) {
            const ui::Placed* control = placed.find(shown_world.find(id));
            REQUIRE_MESSAGE(control != nullptr, id);
            return control->transform.apply(control->size).x;
        };
        const float column = right_of("history_scroll");
        CHECK(column <= 240.0F);
        CHECK(right_of("scene_tabs") == doctest::Approx(column));
        for (const char* id : {"history_tab", "history_row_0", "history_line_1"}) {
            CHECK_MESSAGE(right_of(id) <= column + 0.5F, id);
        }
    }
    const world::World& panels = *editing.panels->world();
    CHECK(panels.ecs().get<world::ColorFill>(panels.find("history_strip_1")).color ==
          editor::client_color("editor"));
    CHECK(panels.ecs().get<world::ColorFill>(panels.find("history_strip_0")).color ==
          editor::kOutsideClient);

    CHECK(editing.click(editing.center_of("scenes_tab")));
    editing.tick();
    CHECK_FALSE(editing.panels->history_shown());
    CHECK(editing.panels->scenes_shown());
    CHECK_FALSE(shown(editing, "history_scroll"));
    CHECK(shown(editing, "scenes_scroll"));
    open_history(editing);
    CHECK_FALSE(editing.panels->scenes_shown());
    CHECK(editing.click(editing.center_of("scene_tab")));
    editing.tick();
    CHECK_FALSE(editing.panels->history_shown());
    CHECK(shown(editing, "scene_scroll"));
    CHECK_FALSE(shown(editing, "history_scroll"));
}

TEST_CASE("the History tab shows another session's change without a refresh") {
    Recording recording("editor_history_other");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create", R"({"id": "crate"})");
    open_history(editing);
    REQUIRE(editing.panels->history_rows().size() == 1);

    const std::unique_ptr<slash::history::Recorder> other_recorder = recording.open({"m1", "s2"});
    command::SessionOptions options;
    options.project_root = recording.root;
    options.capture_logs = false;
    options.history = other_recorder.get();
    command::Session other(editing.components, editing.commands, options);
    other.set_client("claude-code");
    REQUIRE(other.call("entity.create", parse(R"({"id": "lamp"})")).ok);
    const std::uint64_t revision = editing.session->revision();

    for (std::uint64_t i = 0; i + 1 < editor::kHistoryPollTicks; ++i) {
        editing.tick();
    }
    CHECK(editing.panels->history_rows().size() == 1);
    editing.tick();
    const auto& rows = editing.panels->history_rows();
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].client == "claude-code");
    CHECK(rows[0].added == 1);
    CHECK(editing.session->revision() == revision);
}

TEST_CASE("the History tab asks for the log only when the history changes") {
    Recording recording("editor_history_calls");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create", R"({"id": "crate"})");
    open_history(editing);

    int statuses = 0;
    int logs = 0;
    editing.session->set_call_listener(
        [&](std::string_view name, const json::Value& /*params*/, std::uint64_t /*tick*/) {
            statuses += name == "history.status" ? 1 : 0;
            logs += name == "history.log" ? 1 : 0;
        });
    for (int i = 0; i < 120; ++i) {
        editing.tick();
    }
    CHECK(statuses == 4);
    CHECK(logs == 0);

    editing.ok("entity.create", R"({"id": "barrel"})");
    statuses = 0;
    logs = 0;
    editing.tick();
    CHECK(logs == 1);
    CHECK(editing.panels->history_rows().size() == 2);

    CHECK(editing.click(editing.center_of("scene_tab")));
    editing.tick();
    statuses = 0;
    logs = 0;
    const std::uint64_t calls = editing.panels->history_calls();
    for (int i = 0; i < 120; ++i) {
        editing.tick();
    }
    CHECK(statuses == 0);
    CHECK(logs == 0);
    CHECK(editing.panels->history_calls() == calls);
}

TEST_CASE("the History tab pages with More") {
    Recording recording("editor_history_more");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    for (int i = 0; i < 60; ++i) {
        editing.ok("entity.create", "{\"id\": \"e" + std::to_string(i) + "\"}");
    }
    open_history(editing);
    CHECK(editing.panels->history_rows().size() == editor::kHistoryRows);
    REQUIRE(shown(editing, "history_more_row"));
    const std::string newest = editing.panels->history_rows().front().id;

    CHECK(editing.click(editing.center_of("history_more_row")));
    editing.tick();
    const auto& rows = editing.panels->history_rows();
    CHECK(rows.size() == 60);
    CHECK(rows.front().id == newest);
    CHECK_FALSE(shown(editing, "history_more_row"));
    std::vector<std::string> ids;
    for (const editor::HistoryRow& row : rows) {
        ids.push_back(row.id);
    }
    std::ranges::sort(ids);
    CHECK(std::ranges::adjacent_find(ids) == ids.end());

    editing.ok("entity.create", R"({"id": "late"})");
    editing.tick();
    CHECK(editing.panels->history_rows().size() == 60);
    CHECK(editing.panels->history_rows().front().id != newest);
    CHECK(editing.panels->history_rows()[1].id == newest);
    CHECK(shown(editing, "history_more_row"));
}

TEST_CASE("a burst of the editor's edits asks the History tab for little") {
    Recording recording("editor_history_burst");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    open_history(editing);
    int statuses = 0;
    int logs = 0;
    editing.session->set_call_listener(
        [&](std::string_view name, const json::Value& /*params*/, std::uint64_t /*tick*/) {
            statuses += name == "history.status" ? 1 : 0;
            logs += name == "history.log" ? 1 : 0;
        });
    for (std::uint64_t i = 0; i < 2 * editor::kHistoryPollTicks; ++i) {
        editing.ok("entity.create", "{\"id\": \"e" + std::to_string(i) + "\"}");
        editing.tick();
    }
    CHECK(statuses == 2);
    CHECK(logs <= 4);
    CHECK(logs >= 2);
    for (std::uint64_t i = 0; i < editor::kHistoryPollTicks; ++i) {
        editing.tick();
    }
    editing.session->set_call_listener({});
    json::Value newest;
    newest["limit"] = std::int64_t{1};
    const command::Reply logged = editing.session->call("history.log", newest);
    REQUIRE(logged.ok);
    REQUIRE_FALSE(editing.panels->history_rows().empty());
    CHECK(editing.panels->history_rows().front().id ==
          json::string_at(logged.value.find("changes")->as_array().front(), "id"));
}

TEST_CASE("the History tab shows another session's label and counts every file of a change") {
    Recording recording("editor_history_label");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    REQUIRE(slash::platform::create_directories(recording.root + "/notes").ok());
    for (int i = 0; i < 25; ++i) {
        REQUIRE(slash::platform::write_file(
                    recording.root + "/notes/n" + std::to_string(i) + ".txt", "hello")
                    .ok());
    }
    open_history(editing);
    REQUIRE(editing.panels->history_rows().size() == 1);
    CHECK(editing.panels->history_rows()[0].files == 25);
    CHECK(text_of(editing, "history_row_0").find("25 files") != std::string::npos);

    const std::unique_ptr<slash::history::Recorder> other_recorder = recording.open({"m1", "s2"});
    command::SessionOptions options;
    options.project_root = recording.root;
    options.capture_logs = false;
    options.history = other_recorder.get();
    command::Session other(editing.components, editing.commands, options);
    other.set_client("claude-code");
    REQUIRE(other.call("entity.create", parse(R"({"id": "lamp"})")).ok);
    for (std::uint64_t i = 0; i < editor::kHistoryPollTicks; ++i) {
        editing.tick();
    }
    REQUIRE(editing.panels->history_rows().size() == 2);
    CHECK(editing.panels->history_rows()[0].label == "entity.create");
    REQUIRE(other.call("history.label", parse(R"({"text": "lamp by the door"})")).ok);
    for (std::uint64_t i = 0; i < editor::kHistoryPollTicks; ++i) {
        editing.tick();
    }
    CHECK(editing.panels->history_rows()[0].label == "lamp by the door");
    const world::World& panels = *editing.panels->world();
    CHECK(panels.ecs()
              .get<world::Widget>(panels.find("history_row_0"))
              .tooltip_text.starts_with("lamp by the door\n"));
}

TEST_CASE("the History tab says when history is off") {
    Editing editing;
    const command::Reply status = editing.session->call("history.status", json::Object{});
    REQUIRE_FALSE(status.ok);
    open_history(editing);
    CHECK(editing.panels->history_note() == status.message);
    CHECK(editing.panels->history_rows().empty());
    CHECK_FALSE(shown(editing, "history_scroll"));
    CHECK(shown(editing, "history_note"));
    const world::World& panels = *editing.panels->world();
    CHECK(panels.ecs().get<world::Button>(panels.find("history_snapshot")).disabled);
    const std::uint64_t calls = editing.panels->history_calls();
    CHECK(calls == 1);

    int asked = 0;
    editing.session->set_call_listener(
        [&](std::string_view name, const json::Value& /*params*/, std::uint64_t /*tick*/) {
            asked += name.starts_with("history.") ? 1 : 0;
        });
    const auto red = [&] {
        return panels.ecs()
            .get<world::Widget>(panels.find("history_note"))
            .theme_colors.contains("font_color");
    };
    for (const char* toggle : {"history_snapshots_mode", "history_changes_mode"}) {
        CHECK(editing.click(editing.center_of(toggle)));
        editing.tick();
        CHECK_MESSAGE(editing.panels->history_note() == status.message, toggle);
        CHECK_MESSAGE(shown(editing, "history_note"), toggle);
        CHECK_FALSE(editing.panels->history_snapshots_shown());
        CHECK_FALSE(shown(editing, "history_scroll"));
        CHECK(panels.ecs().get<world::Button>(panels.find("history_snapshot")).disabled);
    }
    REQUIRE(editing.click(editing.center_of("history_label")));
    editing.type("lunch");
    editing.key(input::Key::Enter);
    editing.tick();
    CHECK(asked == 0);
    CHECK(editing.panels->history_note() == status.message);
    CHECK_FALSE(red());
    CHECK(editing.panels->history_calls() == calls);

    editing.ok("entity.create", R"({"id": "crate"})");
    for (int i = 0; i < 120; ++i) {
        editing.tick();
    }
    CHECK(editing.panels->history_calls() == calls);
    CHECK(editing.panels->history_note() == status.message);

    editing.panels->show_history(true);
    CHECK(editing.panels->history_calls() == calls + 1);
}

TEST_CASE("client colors are fixed for editor, outside and slash-cli and stable for agents") {
    CHECK(editor::client_color("editor") == editor::kEditorClient);
    CHECK(editor::client_color("outside") == editor::kOutsideClient);
    CHECK(editor::client_color("slash-cli") == editor::kCliClient);
    CHECK(editor::kEditorClient == slash::Vec4{0.45F, 0.75F, 1.0F, 1.0F});
    CHECK(editor::kOutsideClient == slash::Vec4{0.6F, 0.6F, 0.6F, 1.0F});
    CHECK(editor::kCliClient == slash::Vec4{0.85F, 0.85F, 0.5F, 1.0F});

    CHECK(editor::client_color("claude-code") == editor::kClientColors.at(1926766163U % 8U));
    CHECK(editor::client_color("agent") == editor::kClientColors.at(1340600742U % 8U));
    CHECK(editor::client_color("codex") == editor::kClientColors.at(3570262116U % 8U));
    CHECK(editor::client_color("claude-code") == editor::client_color("claude-code"));
    CHECK_FALSE(editor::client_color("claude-code") == editor::client_color("agent"));
    for (const slash::Vec4& color : editor::kClientColors) {
        CHECK_FALSE(color == editor::kEditorClient);
        CHECK_FALSE(color == editor::kOutsideClient);
        CHECK_FALSE(color == editor::kCliClient);
    }
}

namespace {

bool has_line(const std::vector<std::string>& lines, std::string_view text) {
    return std::find(lines.begin(), lines.end(), std::string(text)) != lines.end();
}

std::size_t row_labelled(const Editing& editing, std::string_view label) {
    const auto& rows = editing.panels->history_rows();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].label == label) {
            return i;
        }
    }
    FAIL("no change is labelled " << std::string(label));
    return 0;
}

float crate_x(const Editing& editing) {
    const world::World& game = editing.session->world();
    return game.ecs().get<world::Transform2D>(game.find("crate")).position.x;
}

void click_row(Editing& editing, std::size_t row) {
    REQUIRE(editing.click(editing.center_of("history_row_" + std::to_string(row))));
    editing.tick();
}

float right_edge(const Editing& editing, std::string_view id) {
    const world::World& shown_world = *editing.panels->world();
    const ui::Layout placed = ui::layout(shown_world, *ui::fonts(shown_world), kWindow);
    const ui::Placed* control = placed.find(shown_world.find(id));
    REQUIRE_MESSAGE(control != nullptr, id);
    return control->transform.apply(control->size).x;
}

}

TEST_CASE("clicking a change opens its fields' and files' before and after") {
    Recording recording("editor_history_details");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create",
               R"({"id": "crate", "components": {"Transform2D": {"position": [3, 0]}}})");
    editing.ok("component.set",
               R"({"id": "crate", "components": {"Transform2D": {"position": [5, 0]}}})");
    REQUIRE(slash::platform::write_file(recording.root + "/notes.txt", "one\n").ok());
    editing.ok("history.status");
    REQUIRE(slash::platform::write_file(recording.root + "/notes.txt", "two\n").ok());
    editing.ok("component.remove", R"({"id": "crate", "components": ["Transform2D"]})");
    open_history(editing);
    CHECK(shown(editing, "history_details_scroll"));
    for (const char* id :
         {"inspector_title", "inspector_actions", "inspector_scroll", "add_component"}) {
        CHECK_FALSE_MESSAGE(shown(editing, id), id);
    }
    CHECK(editing.panels->history_selected().empty());
    CHECK(editing.panels->history_detail_lines().empty());

    const std::size_t moved = row_labelled(editing, "component.set");
    click_row(editing, moved);
    CHECK(editing.panels->history_selected() == editing.panels->history_rows()[moved].id);
    const std::vector<std::string> lines = editing.panels->history_detail_lines();
    REQUIRE(lines.size() >= 3);
    CHECK(lines[0] == "component.set");
    CHECK(lines[1].starts_with("editor \xC2\xB7 "));
    CHECK(has_line(lines, "crate Transform2D/position: [3.0,0.0] \xE2\x86\x92 [5.0,0.0]"));
    CHECK(shown(editing, "history_revert_change"));
    CHECK(shown(editing, "history_revert_entry_0"));
    CHECK_FALSE(shown(editing, "history_revert_later"));
    CHECK_FALSE(shown(editing, "history_revert_cancel"));
    CHECK(text_of(editing, "history_revert_change") == "Revert change");
    {
        const world::World& panels = *editing.panels->world();
        CHECK(panels.ecs()
                  .get<world::Button>(panels.find("history_row_" + std::to_string(moved)))
                  .pressed);
        CHECK_FALSE(panels.ecs().get<world::Button>(panels.find("history_row_0")).pressed);
    }

    const std::size_t edited = row_labelled(editing, "outside");
    click_row(editing, edited);
    const std::vector<std::string> file_lines = editing.panels->history_detail_lines();
    CHECK(has_line(file_lines, "notes.txt +1 \xE2\x88\x92"
                               "1"));
    CHECK(has_line(file_lines, "+two"));
    CHECK(has_line(file_lines, "-one"));
    click_row(editing, row_labelled(editing, "component.remove"));
    CHECK(has_line(editing.panels->history_detail_lines(),
                   "crate Transform2D: {\"position\":[5.0,0.0]} \xE2\x86\x92 (none)"));
    click_row(editing, row_labelled(editing, "entity.create"));
    CHECK(has_line(editing.panels->history_detail_lines(), "added crate"));

    const std::string selected = editing.panels->history_selected();
    click_row(editing, row_labelled(editing, "entity.create"));
    CHECK(editing.panels->history_selected() == selected);
    CHECK(editing.click(editing.center_of("scene_tab")));
    editing.tick();
    CHECK(editing.panels->history_selected() == selected);
    CHECK_FALSE(shown(editing, "history_details_scroll"));
    CHECK(shown(editing, "inspector_title"));
    CHECK(shown(editing, "inspector_scroll"));
    CHECK(editing.panels->world()
              ->ecs()
              .get<world::Label>(editing.panels->world()->find("inspector_title"))
              .text == "Nothing selected");
    open_history(editing);
    CHECK(has_line(editing.panels->history_detail_lines(), "added crate"));
    CHECK(shown(editing, "history_details_scroll"));
    CHECK_FALSE(shown(editing, "inspector_title"));

    editing.panels->select_history("");
    CHECK(editing.panels->history_selected().empty());
    CHECK(editing.panels->history_detail_lines().empty());
    editing.panels->select_history("zzzz");
    CHECK(editing.panels->history_selected().empty());
    CHECK_FALSE(editing.panels->history_note().empty());
}

TEST_CASE("the selected change stays open when a refresh pushes its row off the page") {
    Recording recording("editor_history_selected");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})");
    open_history(editing);
    click_row(editing, 0);
    const std::string selected = editing.panels->history_selected();
    REQUIRE_FALSE(selected.empty());
    for (std::size_t i = 0; i < editor::kHistoryRows + 2; ++i) {
        editing.ok("entity.create", "{\"id\": \"e" + std::to_string(i) + "\"}");
    }
    for (std::uint64_t i = 0; i < 2 * editor::kHistoryPollTicks; ++i) {
        editing.tick();
    }
    const auto& rows = editing.panels->history_rows();
    CHECK(std::none_of(rows.begin(), rows.end(),
                       [&](const editor::HistoryRow& row) { return row.id == selected; }));
    CHECK(editing.panels->history_selected() == selected);
    CHECK(has_line(editing.panels->history_detail_lines(), "added crate"));
}

TEST_CASE("Revert reverts a change in one click and the feed shows the revert") {
    Recording recording("editor_history_revert");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create",
               R"({"id": "crate", "components": {"Transform2D": {"position": [3, 0]}}})");
    editing.ok("component.set",
               R"({"id": "crate", "components": {"Transform2D": {"position": [5, 0]}}})");
    open_history(editing);
    click_row(editing, row_labelled(editing, "component.set"));
    REQUIRE(crate_x(editing) == doctest::Approx(5.0F));

    CHECK(editing.click(editing.center_of("history_revert_change")));
    editing.tick();
    CHECK(crate_x(editing) == doctest::Approx(3.0F));
    CHECK(editing.panels->history_note() == "Reverted 1 entry");
    CHECK(shown(editing, "history_note"));
    editing.ok("undo");
    CHECK(crate_x(editing) == doctest::Approx(5.0F));
    editing.ok("redo");
    CHECK(crate_x(editing) == doctest::Approx(3.0F));
    const auto& rows = editing.panels->history_rows();
    REQUIRE_FALSE(rows.empty());
    CHECK(rows.front().client == "editor");
    CHECK(rows.front().label == "history.revert");
    CHECK(has_line(editing.panels->history_detail_lines(),
                   "crate Transform2D/position: [3.0,0.0] \xE2\x86\x92 [5.0,0.0]"));
    const auto& console = editing.panels->console();
    CHECK(std::any_of(console.begin(), console.end(), [](const editor::ConsoleLine& line) {
        return line.text.starts_with(R"(> history.revert {"id":")");
    }));

    editing.panels->select_history(rows[row_labelled(editing, "history.revert")].id);
    CHECK(editing.click(editing.center_of("history_revert_entry_0")));
    editing.tick();
    CHECK(crate_x(editing) == doctest::Approx(5.0F));
    CHECK(editing.panels->history_note() == "Reverted 1 entry");
    CHECK(editing.panels->history_rows().front().label == "history.revert");
}

TEST_CASE("the details stop at 200 lines, and only the entries they show have a Revert") {
    Recording recording("editor_history_long", 0);
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("a");
    for (int i = 0; i < 150; ++i) {
        editing.ok("entity.create",
                   "{\"id\": \"e" + std::to_string(i) + R"(", "components": {"Transform2D": {}}})");
    }
    editing.session->set_client("editor");
    const auto row_by = [&](std::string_view client) {
        const auto& rows = editing.panels->history_rows();
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].client == client) {
                return i;
            }
        }
        FAIL("no change by " << std::string(client));
        return std::size_t{0};
    };
    open_history(editing);
    click_row(editing, row_by("a"));
    std::vector<std::string> lines = editing.panels->history_detail_lines();
    REQUIRE_FALSE(lines.empty());
    CHECK(lines.back() == "\xE2\x80\xA6 104 more lines");
    CHECK(has_line(lines, "added e97"));
    CHECK_FALSE(has_line(lines, "added e98"));
    CHECK(exists(editing, "history_revert_entry_97"));
    CHECK_FALSE(exists(editing, "history_revert_entry_98"));

    CHECK(editing.click(editing.center_of("history_revert_entry_0")));
    editing.tick();
    CHECK(editing.panels->history_note() == "Reverted 1 entry");
    const world::World& game = editing.session->world();
    CHECK((game.find("e0") == entt::null));
    CHECK((game.find("e1") != entt::null));
    CHECK((game.find("e149") != entt::null));

    editing.session->set_client("b");
    for (int i = 1; i <= 100; ++i) {
        editing.ok(
            "component.set",
            "{\"id\": \"e" + std::to_string(i) +
                R"(", "components": {"Transform2D": {"position": [1, 2], "rotation": 0.5}}})");
    }
    editing.session->set_client("editor");
    for (std::uint64_t i = 0; i <= editor::kHistoryPollTicks; ++i) {
        editing.tick();
    }
    click_row(editing, row_by("b"));
    lines = editing.panels->history_detail_lines();
    REQUIRE_FALSE(lines.empty());
    CHECK(lines.back() == "\xE2\x80\xA6 104 more lines");
    CHECK(exists(editing, "history_revert_entry_65"));
    for (const char* gone : {"history_revert_entry_66", "history_revert_entry_97"}) {
        CHECK_FALSE_MESSAGE(exists(editing, gone), gone);
    }
}

TEST_CASE("the entity inspector stays behind the details whatever is selected, then comes back") {
    Recording recording("editor_history_inspector");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})");
    editing.ok("entity.create", R"({"id": "lamp", "components": {"Transform2D": {}}})");
    constexpr std::array<const char*, 4> kInspector{"inspector_title", "inspector_actions",
                                                    "inspector_scroll", "add_component"};
    REQUIRE(editing.panels->select({"crate"}).ok());
    editing.tick();
    for (const char* id : kInspector) {
        REQUIRE_MESSAGE(shown(editing, id), id);
    }
    open_history(editing);
    for (const char* id : kInspector) {
        CHECK_FALSE_MESSAGE(shown(editing, id), id);
    }
    REQUIRE(editing.panels->select({"lamp"}).ok());
    editing.tick();
    for (const char* id : kInspector) {
        CHECK_FALSE_MESSAGE(shown(editing, id), id);
    }
    CHECK(shown(editing, "history_details_scroll"));
    CHECK(editing.click(editing.center_of("scene_tab")));
    editing.tick();
    for (const char* id : kInspector) {
        CHECK_MESSAGE(shown(editing, id), id);
    }
    CHECK(editing.panels->world()
              ->ecs()
              .get<world::Label>(editing.panels->world()->find("inspector_title"))
              .text == "lamp");
}

TEST_CASE("a blocked revert lists what blocks it and reverts those too") {
    Recording recording("editor_history_blocked");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create",
               R"({"id": "crate", "components": {"Transform2D": {"position": [3, 0]}}})");
    editing.ok("component.set",
               R"({"id": "crate", "components": {"Transform2D": {"position": [5, 0]}}})");
    editing.session->set_client("agent");
    editing.ok("component.set",
               R"({"id": "crate", "components": {"Transform2D": {"position": [9, 0]}}})");
    editing.session->set_client("editor");
    open_history(editing);
    const auto& rows = editing.panels->history_rows();
    std::size_t first = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].label == "component.set") {
            first = i;
        }
    }
    REQUIRE(first < rows.size());
    click_row(editing, first);
    CHECK(editing.click(editing.center_of("history_revert_change")));
    editing.tick();

    CHECK(crate_x(editing) == doctest::Approx(9.0F));
    const json::Array& conflicts = editing.panels->history_conflicts();
    REQUIRE(conflicts.size() == 1);
    CHECK(json::string_at(conflicts[0], "kind") == "field");
    const json::Value* later = conflicts[0].find("later");
    REQUIRE(later != nullptr);
    REQUIRE(later->is_array());
    REQUIRE(later->as_array().size() == 1);
    CHECK(json::string_at(later->as_array()[0], "client") == "agent");
    CHECK_FALSE(editing.panels->history_note().empty());
    const std::vector<std::string> lines = editing.panels->history_detail_lines();
    CHECK(lines.front() == "Blocked by");
    CHECK(has_line(lines, "field: crate Transform2D/position"));
    CHECK(has_line(lines, "  later: agent \xC2\xB7 component.set"));
    CHECK(shown(editing, "history_revert_later"));
    CHECK(shown(editing, "history_revert_cancel"));
    CHECK_FALSE(shown(editing, "history_revert_change"));

    CHECK(editing.click(editing.center_of("history_revert_cancel")));
    editing.tick();
    CHECK(editing.panels->history_conflicts().empty());
    CHECK(has_line(editing.panels->history_detail_lines(),
                   "crate Transform2D/position: [3.0,0.0] \xE2\x86\x92 [5.0,0.0]"));
    CHECK(shown(editing, "history_revert_change"));
    CHECK_FALSE(shown(editing, "history_revert_later"));
    CHECK(editing.panels->history_note().empty());

    CHECK(editing.click(editing.center_of("history_revert_change")));
    editing.tick();
    REQUIRE(editing.panels->history_conflicts().size() == 1);
    CHECK(editing.click(editing.center_of("history_revert_later")));
    editing.tick();
    CHECK(crate_x(editing) == doctest::Approx(3.0F));
    CHECK(editing.panels->history_conflicts().empty());
    CHECK(editing.panels->history_note() == "Reverted 2 entries");
    CHECK(editing.panels->history_rows().front().label == "history.revert");
    CHECK_FALSE(shown(editing, "history_revert_later"));
}

TEST_CASE("a blocked revert with nothing later offers no Revert those too") {
    Recording recording("editor_history_nolater");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})");
    editing.ok("scene.new", R"({"path": "other.scene.json"})");
    open_history(editing);
    click_row(editing, row_labelled(editing, "entity.create"));
    const command::Reply reply =
        editing.panels->revert_history(editing.panels->history_selected(), false, false);
    editing.tick();
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.code == command::code::kConflict);
    const json::Array& conflicts = editing.panels->history_conflicts();
    REQUIRE(conflicts.size() == 1);
    const json::Value* later = conflicts[0].find("later");
    CHECK((later == nullptr || later->as_array().empty()));
    CHECK(editing.panels->history_note() == reply.message);
    CHECK_FALSE(editing.panels->history_note().empty());
    const world::World& panels = *editing.panels->world();
    CHECK(panels.ecs()
              .get<world::Widget>(panels.find("history_note"))
              .theme_colors.at("font_color") == editor::kErrorColor);
    CHECK_FALSE(shown(editing, "history_revert_later"));
    CHECK(shown(editing, "history_revert_cancel"));
    CHECK(editing.panels->history_detail_lines().front() == "Blocked by");
    const command::Reply refused = editing.panels->revert_history("zzzz", false, false);
    CHECK_FALSE(refused.ok);
    CHECK(editing.panels->history_conflicts().empty());
    CHECK(editing.panels->history_note() == refused.message);
}

TEST_CASE("the details stay within their caps") {
    Recording recording("editor_history_caps");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    std::string before;
    std::string after;
    for (int i = 0; i < 10000; ++i) {
        before += "line " + std::to_string(i) + (i == 0 ? " " + std::string(200, 'y') : "") + "\n";
        after += "LINE " + std::to_string(i) + (i == 0 ? " " + std::string(200, 'x') : "") + "\n";
    }
    REQUIRE(slash::platform::write_file(recording.root + "/big.txt", before).ok());
    editing.ok("history.status");
    REQUIRE(slash::platform::write_file(recording.root + "/big.txt", after).ok());
    editing.ok("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})");
    const std::string long_label(200, 'L');
    editing.ok("history.label", "{\"text\": \"" + long_label + "\"}");
    open_history(editing);
    click_row(editing, row_labelled(editing, "outside"));

    const std::vector<std::string> lines = editing.panels->history_detail_lines();
    CHECK(lines.size() <= 200);
    REQUIRE(lines.size() >= 45);
    CHECK(lines[3].starts_with("big.txt +10000 "));
    CHECK(lines[4].starts_with("@@ "));
    CHECK(lines[43].starts_with("-line 38"));
    CHECK(lines[5].starts_with("-line 0 yyy"));
    CHECK(lines[5].size() == 120 + 3);
    CHECK(lines[5].ends_with("\xE2\x80\xA6"));
    CHECK(lines[44] == "\xE2\x80\xA6 " + std::to_string(20001 - 40) + " more lines");
    CHECK(lines.size() == 45);
    const std::size_t labelled = row_labelled(editing, long_label);
    CHECK(editing.panels->history_rows()[labelled].label.size() == 200);
    click_row(editing, labelled);
    CHECK(editing.panels->history_detail_lines().front() == long_label);
    const world::World& panels = *editing.panels->world();
    CHECK(panels.ecs().get<world::Label>(panels.find("history_detail_text_0")).overflow ==
          "trim_ellipsis");
    const float column = right_edge(editing, "history_details_scroll");
    CHECK(column <= right_edge(editing, "inspector_panel"));
    for (const char* id : {"history_detail_0", "history_detail_text_0", "history_detail_1"}) {
        CHECK_MESSAGE(right_edge(editing, id) <= column + 0.5F, id);
    }
    click_row(editing, row_labelled(editing, "outside"));
    for (const char* id : {"history_detail_3", "history_detail_text_3", "history_detail_43"}) {
        CHECK_MESSAGE(right_edge(editing, id) <= column + 0.5F, id);
    }
}

namespace {

bool has_picture(const Editing& editing, std::size_t row) {
    return exists(editing, "history_snap_pic_" + std::to_string(row));
}

bool has_placeholder(const Editing& editing, std::size_t row) {
    return exists(editing, "history_snap_fill_" + std::to_string(row));
}

void open_snapshots(Editing& editing) {
    if (!editing.panels->history_shown()) {
        open_history(editing);
    }
    REQUIRE(editing.click(editing.center_of("history_snapshots_mode")));
    editing.tick();
    REQUIRE(editing.panels->history_snapshots_shown());
}

void type_label(Editing& editing, std::string_view text) {
    REQUIRE(editing.click(editing.center_of("history_label")));
    editing.type(text);
}

std::vector<std::string> unlisted_history_controls(const Editing& editing) {
    const world::World& panels = *editing.panels->world();
    std::vector<entt::entity> listed;
    for (const auto& [entity, widget] : panels.ecs().view<const world::Widget>().each()) {
        listed.insert(listed.end(), widget.children.begin(), widget.children.end());
    }
    std::vector<std::string> out;
    for (const auto& [entity, widget] : panels.ecs().view<const world::Widget>().each()) {
        const std::string id{panels.id_of(entity)};
        const bool ours = id.starts_with("history_snap_") || id.starts_with("history_line_") ||
                          id.starts_with("history_strip_") || id.starts_with("history_row_") ||
                          id.starts_with("history_detail_");
        if (ours && std::find(listed.begin(), listed.end(), entity) == listed.end()) {
            out.push_back(id);
        }
    }
    return out;
}

}

TEST_CASE("Snapshot keeps a labelled snapshot and shows it with its picture") {
    Recording recording("editor_history_snapshot");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})");
    open_history(editing);
    CHECK_FALSE(editing.panels->history_snapshots_shown());
    CHECK(shown(editing, "history_bar"));
    CHECK(shown(editing, "history_snapshot_row"));
    CHECK(shown(editing, "history_snapshot"));
    CHECK(editing.panels->snapshot_rows().empty());

    int snapshots = 0;
    editing.session->set_call_listener(
        [&](std::string_view name, const json::Value& /*params*/, std::uint64_t /*tick*/) {
            snapshots += name == "history.snapshot" ? 1 : 0;
        });
    CHECK(editing.click(editing.center_of("history_snapshot")));
    editing.tick();
    CHECK(snapshots == 0);
    CHECK(editing.panels->history_note() == "Name the snapshot first");
    CHECK_FALSE(editing.panels->history_snapshots_shown());
    type_label(editing, "   ");
    CHECK(editing.click(editing.center_of("history_snapshot")));
    editing.tick();
    CHECK(snapshots == 0);
    CHECK(editing.panels->history_note() == "Name the snapshot first");

    type_label(editing, "before cleanup ");
    CHECK(editing.click(editing.center_of("history_snapshot")));
    editing.tick();
    CHECK(snapshots == 1);
    const world::World& panels = *editing.panels->world();
    CHECK(panels.ecs().get<world::TextField>(panels.find("history_label")).text.empty());
    CHECK(editing.panels->history_snapshots_shown());
    CHECK(shown(editing, "history_scroll"));
    REQUIRE(editing.panels->snapshot_rows().size() == 2);
    CHECK(editing.panels->snapshot_rows()[1].label == "start");
    const editor::SnapshotRow row = editing.panels->snapshot_rows().front();
    CHECK(row.label == "before cleanup");
    CHECK(row.client == "editor");
    CHECK(row.frame);
    CHECK(row.unsaved);
    CHECK(editing.panels->history_selected_snapshot() == row.id);
    CHECK(editing.panels->history_selected().empty());
    CHECK(shown(editing, "history_restore"));
    CHECK(editing.panels->history_note().empty());

    editing.tick();
    const json::Value picture =
        editing.ok("history.show", R"({"snapshot": ")" + row.id + R"(", "frame": true})");
    const json::Value* frame = picture.find("frame");
    REQUIRE(frame != nullptr);
    const auto width = static_cast<std::uint32_t>(frame->find("width")->as_int());
    const auto height = static_cast<std::uint32_t>(frame->find("height")->as_int());
    REQUIRE((width > 192 || height > 144));
    const std::string path = "made:editor/history/" + row.id + ".png";
    auto loaded = editing.session->assets().load<render::Image>(path);
    REQUIRE_MESSAGE(loaded.ok(), (loaded.ok() ? std::string() : loaded.error().message));
    const render::Image& thumbnail = *loaded.value();
    CHECK(thumbnail.width <= 192);
    CHECK(thumbnail.height <= 144);
    CHECK((thumbnail.width == 192 || thumbnail.height == 144));
    CHECK(std::abs((static_cast<double>(thumbnail.width) * height) -
                   (static_cast<double>(thumbnail.height) * width)) <=
          static_cast<double>(std::max(width, height)));
    auto open = editing.session->assets().load<render::Image>("made:editor/history/open.png");
    REQUIRE_MESSAGE(open.ok(), (open.ok() ? std::string() : open.error().message));
    CHECK(open.value()->width == width);
    CHECK(open.value()->height == height);
    REQUIRE(has_picture(editing, 0));
    CHECK_FALSE(has_placeholder(editing, 0));
    const auto& shown_picture = panels.ecs().get<world::Picture>(panels.find("history_snap_pic_0"));
    CHECK(shown_picture.texture == path);
    CHECK(shown_picture.expand_mode == "ignore_size");
    CHECK(shown_picture.stretch_mode == "keep_aspect_centered");
    CHECK(panels.ecs().get<world::Widget>(panels.find("history_snap_pic_0")).min_size.y ==
          doctest::Approx(72.0F));
    CHECK(panels.ecs().get<world::Picture>(panels.find("history_detail_picture")).texture ==
          "made:editor/history/open.png");
    const std::vector<std::string> lines = editing.panels->history_detail_lines();
    CHECK(has_line(lines, "before cleanup"));
    CHECK(unlisted_history_controls(editing).empty());

    type_label(editing, "after cleanup");
    editing.key(input::Key::Enter);
    editing.tick();
    CHECK(snapshots == 2);
    REQUIRE(editing.panels->snapshot_rows().size() == 3);
    CHECK(editing.panels->snapshot_rows().front().label == "after cleanup");
    CHECK(editing.panels->history_selected_snapshot() ==
          editing.panels->snapshot_rows().front().id);
    CHECK(panels.ecs().get<world::TextField>(panels.find("history_label")).text.empty());
}

TEST_CASE("Restore puts a snapshot back in one click and undo takes it back") {
    Recording recording("editor_history_restore");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create",
               R"({"id": "crate", "components": {"Transform2D": {"position": [3, 0]}}})");
    open_history(editing);
    type_label(editing, "before cleanup");
    CHECK(editing.click(editing.center_of("history_snapshot")));
    editing.tick();
    editing.ok("component.set",
               R"({"id": "crate", "components": {"Transform2D": {"position": [9, 0]}}})");
    REQUIRE(crate_x(editing) == doctest::Approx(9.0F));
    editing.panels->select_snapshot("");
    editing.tick();
    CHECK_FALSE(shown(editing, "history_restore"));
    editing.panels->select_snapshot(editing.panels->snapshot_rows().front().id);
    editing.tick();
    const std::vector<std::string> lines = editing.panels->history_detail_lines();
    CHECK(has_line(lines, "0 files differ, 1 entity differs"));
    REQUIRE(shown(editing, "history_restore"));

    CHECK(editing.click(editing.center_of("history_restore")));
    editing.tick();
    CHECK(crate_x(editing) == doctest::Approx(3.0F));
    CHECK(editing.panels->history_note() == "Restored before cleanup");
    CHECK(has_line(editing.panels->history_detail_lines(), "0 files differ, 0 entities differ"));
    editing.ok("undo");
    CHECK(crate_x(editing) == doctest::Approx(9.0F));
    for (std::uint64_t i = 0; i <= editor::kHistoryPollTicks; ++i) {
        editing.tick();
    }
    CHECK(has_line(editing.panels->history_detail_lines(), "0 files differ, 1 entity differs"));
    editing.ok("redo");
    CHECK(crate_x(editing) == doctest::Approx(3.0F));
    for (std::uint64_t i = 0; i <= editor::kHistoryPollTicks; ++i) {
        editing.tick();
    }
    CHECK(has_line(editing.panels->history_detail_lines(), "0 files differ, 0 entities differ"));
    editing.panels->show_history_snapshots(false);
    editing.tick();
    CHECK(editing.panels->history_rows()[row_labelled(editing, "history.restore")].client ==
          "editor");

    editing.panels->show_history_snapshots(true);
    editing.tick();
    const command::Reply refused = editing.panels->restore_snapshot("no such snapshot");
    CHECK_FALSE(refused.ok);
    CHECK(editing.panels->history_note() == refused.message);
    CHECK(unlisted_history_controls(editing).empty());
}

TEST_CASE("a refused restore says why in red: another session's scene, or the game playing") {
    Recording recording("editor_history_restore_refused");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create",
               R"({"id": "crate", "components": {"Transform2D": {"position": [3, 0]}}})");
    editing.ok("scene.save", R"({"path": "yard.scene.json"})");
    editing.ok("history.snapshot", R"({"label": "before"})");
    editing.ok("component.set",
               R"({"id": "crate", "components": {"Transform2D": {"position": [9, 0]}}})");
    editing.ok("scene.save", R"({"path": "yard.scene.json"})");
    const std::unique_ptr<slash::history::Recorder> other_recorder = recording.open({"m1", "s2"});
    command::SessionOptions options;
    options.project_root = recording.root;
    options.capture_logs = false;
    options.history = other_recorder.get();
    command::Session other(editing.components, editing.commands, options);
    other.set_client("other-client");
    REQUIRE(other.call("scene.open", parse(R"({"path": "yard.scene.json"})")).ok);

    open_snapshots(editing);
    const std::string before = editing.panels->snapshot_rows().front().id;
    REQUIRE(editing.panels->snapshot_rows().front().label == "before");
    editing.panels->select_snapshot(before);
    editing.tick();
    REQUIRE(shown(editing, "history_restore"));
    CHECK(editing.click(editing.center_of("history_restore")));
    editing.tick();
    CHECK(crate_x(editing) == doctest::Approx(9.0F));
    const std::string& note = editing.panels->history_note();
    CHECK(note.find("other-client") != std::string::npos);
    const world::World& panels = *editing.panels->world();
    CHECK(panels.ecs()
              .get<world::Widget>(panels.find("history_note"))
              .theme_colors.at("font_color") == editor::kErrorColor);
    CHECK(editing.panels->history_selected_snapshot() == before);
    CHECK(editing.panels->history_conflicts().empty());
    const command::Reply blocked = editing.panels->restore_snapshot(before);
    CHECK(blocked.code == command::code::kConflict);
    CHECK(editing.panels->history_note() == blocked.message);

    REQUIRE(other.call("scene.new", json::Object{}).ok);
    REQUIRE(editing.panels->play().ok());
    editing.tick();
    const command::Reply playing = editing.panels->restore_snapshot(before);
    CHECK_FALSE(playing.ok);
    CHECK(editing.panels->history_note() == playing.message);
    CHECK(playing.message == "restores wait until the game stops playing");
    REQUIRE(editing.panels->stop().ok());
    editing.tick();
    CHECK(crate_x(editing) == doctest::Approx(9.0F));
}

TEST_CASE("the Snapshots list shows files-only snapshots, dropped worlds and lost pictures") {
    Recording recording("editor_history_no_pictures");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})");
    editing.ok("history.snapshot", R"({"label": "lost picture"})");
    {
        auto manifests = recording.recorder->store().snapshots();
        REQUIRE(manifests.ok());
        std::string object;
        for (const json::Value& manifest : manifests.value()) {
            if (json::string_at(manifest, "label") == "lost picture") {
                object = json::string_at(*manifest.find("frame"), "object");
            }
        }
        REQUIRE(object.size() == 64);
        REQUIRE(std::filesystem::remove(recording.recorder->store().dir() + "/objects/" +
                                        object.substr(0, 2) + "/" + object.substr(2)));
    }
    editing.ok("scene.new");
    const std::unique_ptr<slash::history::Recorder> terminal = recording.open({"m1", "s2"});
    REQUIRE(command::snapshot_files(*terminal, "from a terminal").ok());

    int frames = 0;
    editing.session->set_call_listener(
        [&](std::string_view name, const json::Value& params, std::uint64_t /*tick*/) {
            if (name == "history.show" && params.find("frame") != nullptr) {
                ++frames;
            }
        });
    open_snapshots(editing);
    for (int i = 0; i < 6; ++i) {
        editing.tick();
    }
    const auto& rows = editing.panels->snapshot_rows();
    std::string labels;
    for (const editor::SnapshotRow& row : rows) {
        labels += "[" + row.label + "]";
    }
    REQUIRE_MESSAGE(rows.size() == 4, labels);
    CHECK(rows[0].label == "from a terminal");
    CHECK_FALSE(rows[0].frame);
    CHECK_FALSE(rows[0].dropped);
    CHECK(rows[0].client == "slash-cli");
    CHECK(rows[1].dropped);
    CHECK_FALSE(rows[1].frame);
    CHECK(rows[2].label == "lost picture");
    CHECK(rows[2].frame);
    CHECK(rows[3].label == "start");
    CHECK_FALSE(rows[3].frame);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK_MESSAGE(has_placeholder(editing, i), i);
        CHECK_MESSAGE(!has_picture(editing, i), i);
    }
    CHECK(frames == 1);
    CHECK_FALSE(editing.session->assets()
                    .load<render::Image>("made:editor/history/" + rows[2].id + ".png")
                    .ok());
    const auto second_line = [&](std::size_t row) {
        const std::string text = text_of(editing, "history_snap_row_" + std::to_string(row));
        return text.substr(text.find('\n') + 1);
    };
    CHECK(second_line(0) == rows[0].time + " \xC2\xB7 slash-cli");
    CHECK(second_line(1).starts_with(rows[1].time + " \xC2\xB7 dropped"));
    CHECK(second_line(2) == rows[2].time + " \xC2\xB7 editor \xC2\xB7 unsaved");
    CHECK(second_line(3) == rows[3].time);
    editing.panels->select_snapshot(rows[2].id);
    editing.tick();
    CHECK(frames == 1);
    CHECK(exists(editing, "history_detail_fill"));
    CHECK(editing.panels->history_note().empty());
    CHECK(unlisted_history_controls(editing).empty());
    const world::World& panels = *editing.panels->world();
    CHECK(panels.ecs().get<world::Widget>(panels.find("history_snap_fill_0")).min_size.y ==
          doctest::Approx(72.0F));

    editing.panels->select_snapshot(rows[1].id);
    editing.tick();
    CHECK(shown(editing, "history_restore"));
    CHECK(has_line(editing.panels->history_detail_lines(), "dropped: unsaved world"));
    CHECK(has_line(editing.panels->history_detail_lines(), "world only"));
    CHECK(editing.click(editing.center_of("history_restore")));
    editing.tick();
    CHECK(editing.panels->history_note() == "Restored dropped: unsaved world");
    const bool crate_back = editing.session->world().find("crate") != entt::null;
    CHECK(crate_back);
    CHECK(unlisted_history_controls(editing).empty());
}

TEST_CASE("the History tab fetches each snapshot's picture once") {
    Recording recording("editor_history_pictures");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})");
    for (const char* label : {"one", "two", "three", "four"}) {
        editing.ok("history.snapshot", std::string(R"({"label": ")") + label + R"("})");
    }
    int frames = 0;
    int logs = 0;
    int statuses = 0;
    int diffs = 0;
    editing.session->set_call_listener(
        [&](std::string_view name, const json::Value& params, std::uint64_t /*tick*/) {
            if (name == "history.show" && params.find("frame") != nullptr) {
                ++frames;
            }
            logs += name == "history.log" ? 1 : 0;
            statuses += name == "history.status" ? 1 : 0;
            diffs += name == "history.diff" ? 1 : 0;
        });
    open_history(editing);
    for (int i = 0; i < 40; ++i) {
        editing.tick();
    }
    CHECK(frames == 0);

    REQUIRE(editing.click(editing.center_of("history_snapshots_mode")));
    int before = 0;
    statuses = 0;
    logs = 0;
    for (int i = 0; i < 120; ++i) {
        editing.tick();
        CHECK(frames - before <= 1);
        before = frames;
    }
    REQUIRE(editing.panels->snapshot_rows().size() == 5);
    CHECK(frames == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK_MESSAGE(has_picture(editing, i), i);
    }
    CHECK(statuses == 4);
    CHECK(logs == 1);
    editing.panels->show_history_snapshots(false);
    editing.tick();
    editing.panels->show_history_snapshots(true);
    for (int i = 0; i < 120; ++i) {
        editing.tick();
    }
    CHECK(frames == 4);
    CHECK(diffs == 0);
    editing.panels->select_snapshot(editing.panels->snapshot_rows()[2].id);
    CHECK(frames == 5);
    CHECK(diffs == 1);
    editing.panels->select_snapshot(editing.panels->snapshot_rows()[2].id);
    CHECK(diffs == 1);
    editing.panels->select_snapshot(editing.panels->snapshot_rows()[4].id);
    CHECK(diffs == 2);
    for (int i = 0; i < 120; ++i) {
        editing.tick();
    }
    CHECK(frames == 5);
    CHECK(diffs == 2);
    logs = 0;
    diffs = 0;
    for (std::uint64_t i = 0; i < 2 * editor::kHistoryPollTicks; ++i) {
        editing.ok("component.set",
                   R"({"id": "crate", "components": {"Transform2D": {"position": [)" +
                       std::to_string(i) + R"(, 0]}}})");
        editing.tick();
    }
    CHECK(logs >= 2);
    CHECK(diffs == logs);
    REQUIRE(editing.click(editing.center_of("scene_tab")));
    editing.tick();
    const std::uint64_t calls = editing.panels->history_calls();
    for (int i = 0; i < 120; ++i) {
        editing.tick();
    }
    CHECK(frames == 5);
    CHECK(editing.panels->history_calls() == calls);
}

TEST_CASE("the Snapshots list leaves no control without a parent as it grows and shrinks") {
    Recording recording("editor_history_snapshot_orphans");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})");
    for (int i = 0; i < 60; ++i) {
        editing.ok("history.snapshot",
                   R"({"frame": false, "label": "snapshot )" + std::to_string(i) + R"("})");
    }
    open_snapshots(editing);
    CHECK(editing.panels->snapshot_rows().size() == editor::kHistoryRows);
    CHECK(shown(editing, "history_more_row"));
    const world::World& panels = *editing.panels->world();
    CHECK(panels.ecs().get<world::Widget>(panels.find("history_more_row")).tooltip_text ==
          "Older snapshots");
    CHECK(unlisted_history_controls(editing).empty());
    CHECK(editing.click(editing.center_of("history_more_row")));
    editing.tick();
    CHECK(editing.panels->snapshot_rows().size() == 61);
    CHECK(unlisted_history_controls(editing).empty());
    editing.panels->show_history_snapshots(false);
    editing.tick();
    CHECK(unlisted_history_controls(editing).empty());
    CHECK_FALSE(exists(editing, "history_snap_line_0"));
    CHECK(panels.ecs().get<world::Widget>(panels.find("history_more_row")).tooltip_text ==
          "Older changes");
    editing.panels->show_history_snapshots(true);
    editing.tick();
    CHECK(unlisted_history_controls(editing).empty());
    CHECK_FALSE(exists(editing, "history_line_0"));
    editing.panels->select_snapshot(editing.panels->snapshot_rows()[0].id);
    editing.tick();
    CHECK(unlisted_history_controls(editing).empty());
    CHECK(panels.ecs().get<world::Button>(panels.find("history_snap_row_0")).pressed);
    const json::Value newest = editing.ok("history.log", R"({"limit": 1})");
    editing.panels->select_history(
        json::string_at(newest.find("changes")->as_array().front(), "id"));
    CHECK(editing.panels->history_selected_snapshot().empty());
    CHECK_FALSE(panels.ecs().get<world::Button>(panels.find("history_snap_row_0")).pressed);
    editing.panels->select_snapshot(editing.panels->snapshot_rows()[0].id);
    editing.tick();
    editing.panels->select_snapshot("");
    editing.tick();
    CHECK(unlisted_history_controls(editing).empty());
    CHECK_FALSE(exists(editing, "history_detail_picture"));
}

TEST_CASE("snapshot rows and details end inside the column whatever the label") {
    Recording recording("editor_history_snapshot_long");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create", R"({"id": "crate", "components": {"Transform2D": {}}})");
    const std::string label(200, 'W');
    editing.ok("history.snapshot", R"({"label": ")" + label + R"("})");
    open_snapshots(editing);
    for (int i = 0; i < 4; ++i) {
        editing.tick();
    }
    REQUIRE(editing.panels->snapshot_rows().size() == 2);
    CHECK(editing.panels->snapshot_rows()[0].label == label);
    const world::World& panels = *editing.panels->world();
    CHECK(panels.ecs().get<world::Button>(panels.find("history_snap_row_0")).overflow ==
          "trim_ellipsis");
    const float column = right_edge(editing, "history_scroll");
    CHECK(column <= 240.0F);
    for (const char* id : {"history_snap_line_0", "history_snap_row_0", "history_snap_pic_0"}) {
        CHECK_MESSAGE(right_edge(editing, id) <= column + 0.5F, id);
    }
    editing.panels->select_snapshot(editing.panels->snapshot_rows()[0].id);
    editing.tick();
    const float details = right_edge(editing, "history_details_scroll");
    CHECK(details <= right_edge(editing, "inspector_panel"));
    for (const char* id : {"history_detail_0", "history_detail_1", "history_detail_text_1",
                           "history_detail_picture"}) {
        CHECK_MESSAGE(right_edge(editing, id) <= details + 0.5F, id);
    }
}

TEST_CASE("the Snapshots list and its details draw the pictures") {
    Recording recording("editor_history_snapshot_drawn");
    Editing editing(recording.root, recording.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create",
               R"({"id": "ball", "components": {"Transform2D": {"position": [40, 40]},
                   "ColorFill": {"color": [1, 0, 0, 1]}, "Widget": {"min_size": [64, 64]}}})");
    editing.ok("history.snapshot", R"({"label": "red ball"})");
    open_snapshots(editing);
    editing.panels->select_snapshot(editing.panels->snapshot_rows().front().id);

    Drawing drawing(editing);
    drawing.draw();
    drawing.draw();
    auto pixels = drawing.device->read_texture(drawing.window);
    REQUIRE(pixels.ok());
    const render::Image& image = pixels.value();
    const auto distinct_colors = [&](std::string_view id) {
        const world::World& panels = *editing.panels->world();
        const ui::Layout placed = ui::layout(panels, *ui::fonts(panels), kWindow);
        const ui::Placed* control = placed.find(panels.find(id));
        REQUIRE_MESSAGE(control != nullptr, id);
        const Vec2 from = control->transform.apply(Vec2{0.0F, 0.0F});
        const Vec2 to = control->transform.apply(control->size);
        std::vector<std::uint32_t> colors;
        for (float y = from.y + 2.0F; y < to.y - 2.0F; y += 2.0F) {
            for (float x = from.x + 2.0F; x < to.x - 2.0F; x += 2.0F) {
                const std::size_t at =
                    ((static_cast<std::size_t>(y) * image.width) + static_cast<std::size_t>(x)) * 4;
                colors.push_back(static_cast<std::uint32_t>(image.pixels[at]) << 16U |
                                 static_cast<std::uint32_t>(image.pixels[at + 1]) << 8U |
                                 image.pixels[at + 2]);
            }
        }
        std::sort(colors.begin(), colors.end());
        return static_cast<std::size_t>(std::unique(colors.begin(), colors.end()) - colors.begin());
    };
    CHECK(distinct_colors("history_snap_pic_0") > 1);
    CHECK(distinct_colors("history_detail_picture") > 1);
    CHECK(distinct_colors("history_snap_fill_1") == 1);
}

namespace {

struct SharedRecording {
    std::string root;
    std::int64_t step = 4000;
    std::shared_ptr<std::int64_t> now;
    std::string machine_id;
    std::string session_id;
    std::string machine_name;
    std::unique_ptr<slash::history::Recorder> recorder;

    SharedRecording(std::string folder, std::string machine, std::string session, std::string name,
                    std::shared_ptr<std::int64_t> clock, std::int64_t clock_step = 4000)
        : root(std::move(folder)), step(clock_step), now(std::move(clock)),
          machine_id(std::move(machine)), session_id(std::move(session)),
          machine_name(std::move(name)) {
        std::filesystem::remove_all(root);
        REQUIRE(slash::platform::create_directories(root).ok());
        REQUIRE(slash::platform::write_file(root + "/project.json",
                                            R"({"name": "Shared", "history": {"mode": "shared"}})")
                    .ok());
        slash::history::RecorderOptions options;
        options.project_root = root;
        options.settings.mode = slash::history::Settings::Mode::Shared;
        options.settings.dir = "history";
        options.writer = {machine_id, session_id};
        options.machine_name = machine_name;
        const std::shared_ptr<std::int64_t> shared_clock = now;
        options.clock = [shared_clock, by = step] { return *shared_clock += by; };
        auto opened = slash::history::Recorder::open(std::move(options));
        REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
        recorder = std::move(opened).value();
    }
    ~SharedRecording() {
        recorder.reset();
        std::filesystem::remove_all(root);
    }
    SharedRecording(const SharedRecording&) = delete;
    SharedRecording& operator=(const SharedRecording&) = delete;
    SharedRecording(SharedRecording&&) = delete;
    SharedRecording& operator=(SharedRecording&&) = delete;
};

void sync_history_stores(const std::string& from_root, const std::string& to_root) {
    const std::filesystem::path src = std::filesystem::path(from_root) / "history";
    const std::filesystem::path dst = std::filesystem::path(to_root) / "history";
    if (!std::filesystem::exists(src)) {
        return;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(src)) {
        const std::filesystem::path rel = std::filesystem::relative(entry.path(), src);
        const std::filesystem::path target = dst / rel;
        if (entry.is_directory()) {
            std::filesystem::create_directories(target);
        } else if (entry.is_regular_file()) {
            std::filesystem::create_directories(target.parent_path());
            if (!std::filesystem::exists(target) ||
                std::filesystem::file_size(entry.path()) != std::filesystem::file_size(target) ||
                rel.string().ends_with(".jsonl")) {
                std::filesystem::copy_file(entry.path(), target,
                                           std::filesystem::copy_options::overwrite_existing);
            }
        }
    }
}

void write_shared_file(const std::string& root, const std::string& rel,
                       const std::string& content) {
    const std::filesystem::path full = std::filesystem::path(root) / rel;
    std::filesystem::create_directories(full.parent_path());
    REQUIRE(slash::platform::write_file(full.string(), content).ok());
}

std::string read_shared_file(const std::string& root, const std::string& rel) {
    const auto read = slash::platform::read_file(root + "/" + rel);
    REQUIRE_MESSAGE(read.ok(), (read.ok() ? std::string() : read.error().message));
    return read.value();
}

void record_shared_json_pair(SharedRecording& a, SharedRecording& b, const std::string& file,
                             const std::string& base_json, const std::string& mine_json,
                             const std::string& theirs_json, std::shared_ptr<std::int64_t>& now) {
    write_shared_file(a.root, file, base_json);
    write_shared_file(b.root, file, base_json);
    *now += 1500;
    slash::history::EntryInput mine;
    mine.client = "editor";
    mine.command = "config.set";
    mine.files.push_back({file, base_json, mine_json});
    write_shared_file(a.root, file, mine_json);
    REQUIRE(a.recorder->record(mine).ok());

    slash::history::EntryInput theirs;
    theirs.client = "claude-code";
    theirs.command = "config.set";
    theirs.files.push_back({file, base_json, theirs_json});
    write_shared_file(b.root, file, theirs_json);
    REQUIRE(b.recorder->record(theirs).ok());
}

bool details_contain(const Editing& editing, std::string_view needle) {
    for (const std::string& line : editing.panels->history_detail_lines()) {
        if (line.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

}

TEST_CASE("the History tab shows teammate machine names and hides local machine name") {
    auto now = std::make_shared<std::int64_t>(1795352703120);
    SharedRecording a("editor_history_team_a", "m1111111", "s1", "desk-a", now);
    SharedRecording b("editor_history_team_b", "m2222222", "s2", "desk-b", now);
    Editing editing(a.root, a.recorder.get());
    editing.session->set_client("editor");
    editing.ok("entity.create", R"({"id": "crate"})");

    *now += 5000;
    slash::history::EntryInput teammate;
    teammate.client = "claude-code";
    teammate.command = "note.edit";
    teammate.files.push_back({"notes.txt", std::nullopt, std::string("from teammate\n")});
    write_shared_file(b.root, "notes.txt", "from teammate\n");
    REQUIRE(b.recorder->record(teammate).ok());
    sync_history_stores(b.root, a.root);
    REQUIRE(a.recorder->apply_shared().ok());

    open_history(editing);
    const auto& rows = editing.panels->history_rows();
    REQUIRE(rows.size() == 2);
    const std::size_t teammate_idx = row_labelled(editing, "note.edit");
    const std::size_t local_idx = row_labelled(editing, "entity.create");
    const std::string teammate_text =
        text_of(editing, "history_row_" + std::to_string(teammate_idx));
    const std::string local_text = text_of(editing, "history_row_" + std::to_string(local_idx));

    CHECK(teammate_text.find("claude-code @ desk-b \xC2\xB7 ") != std::string::npos);
    CHECK(local_text.find("@ desk-a") == std::string::npos);
    CHECK(local_text.find("editor \xC2\xB7 ") != std::string::npos);

    click_row(editing, teammate_idx);
    CHECK(details_contain(editing, "claude-code @ desk-b"));
}

TEST_CASE("the History tab polls open conflicts and resolves with Mine, Theirs, and typed value") {
    auto now = std::make_shared<std::int64_t>(1795352703120);
    SharedRecording a("editor_history_conf_a", "m1111111", "s1", "desk-a", now);
    SharedRecording b("editor_history_conf_b", "m2222222", "s2", "desk-b", now);
    Editing editing(a.root, a.recorder.get());
    editing.session->set_client("editor");

    open_history(editing);
    REQUIRE(exists(editing, "history_conflicts_mode"));
    CHECK(text_of(editing, "history_conflicts_mode") == "Conflicts");

    {
        const world::World& shown_world = *editing.panels->world();
        const ui::Layout placed = ui::layout(shown_world, *ui::fonts(shown_world), kWindow);
        const auto right_of = [&](const char* id) {
            const ui::Placed* control = placed.find(shown_world.find(id));
            REQUIRE_MESSAGE(control != nullptr, id);
            return control->transform.apply(control->size).x;
        };
        const float column = right_of("history_scroll");
        CHECK(column <= 240.0F);
        for (const char* id : {"history_bar", "history_changes_mode", "history_snapshots_mode",
                               "history_conflicts_mode"}) {
            CHECK_MESSAGE(right_of(id) <= column + 0.5F, id);
        }
    }

    record_shared_json_pair(a, b, "a.json", R"({"val":"base"})", R"({"val":"local_a"})",
                            R"({"val":"remote_a"})", now);
    record_shared_json_pair(a, b, "b.json", R"({"val":"base"})", R"({"val":"local_b"})",
                            R"({"val":"remote_b"})", now);
    record_shared_json_pair(a, b, "c.json", R"({"val":"base"})", R"({"val":"local_c"})",
                            R"({"val":"remote_c"})", now);
    sync_history_stores(b.root, a.root);
    REQUIRE(a.recorder->apply_shared().ok());

    for (std::uint64_t i = 0; i < editor::kHistoryPollTicks; ++i) {
        editing.tick();
    }
    CHECK(text_of(editing, "history_conflicts_mode") == "Conflicts (3)");

    REQUIRE(editing.click(editing.center_of("history_conflicts_mode")));
    editing.tick();
    CHECK(shown(editing, "history_scroll"));
    REQUIRE(exists(editing, "history_conflict_row_0"));
    REQUIRE(exists(editing, "history_conflict_row_1"));
    REQUIRE(exists(editing, "history_conflict_row_2"));
    CHECK(text_of(editing, "history_conflict_row_0").find("a.json") != std::string::npos);
    CHECK(text_of(editing, "history_conflict_row_0").find("/val") != std::string::npos);

    REQUIRE(editing.click(editing.center_of("history_conflict_row_0")));
    editing.tick();
    CHECK(details_contain(editing, "a.json"));
    CHECK(details_contain(editing, "mine"));
    CHECK(details_contain(editing, "desk-a"));
    CHECK(details_contain(editing, "local_a"));
    CHECK(details_contain(editing, "theirs"));
    CHECK(details_contain(editing, "desk-b"));
    CHECK(details_contain(editing, "remote_a"));
    CHECK(details_contain(editing, "base"));
    REQUIRE(shown(editing, "history_resolve_mine"));
    REQUIRE(shown(editing, "history_resolve_theirs"));
    REQUIRE(shown(editing, "history_resolve_value"));
    REQUIRE(shown(editing, "history_resolve_use_value"));

    REQUIRE(editing.click(editing.center_of("history_resolve_mine")));
    editing.tick();
    CHECK(read_shared_file(a.root, "a.json").find("local_a") != std::string::npos);
    CHECK(text_of(editing, "history_conflicts_mode") == "Conflicts (2)");
    CHECK(std::any_of(editing.panels->console().begin(), editing.panels->console().end(),
                      [](const editor::ConsoleLine& line) {
                          return line.text.starts_with("> history.resolve ") &&
                                 line.text.find(R"("take":"mine")") != std::string::npos;
                      }));

    REQUIRE(editing.click(editing.center_of("history_conflict_row_0")));
    editing.tick();
    CHECK(details_contain(editing, "b.json"));
    REQUIRE(editing.click(editing.center_of("history_resolve_theirs")));
    editing.tick();
    CHECK(read_shared_file(a.root, "b.json").find("remote_b") != std::string::npos);
    CHECK(text_of(editing, "history_conflicts_mode") == "Conflicts (1)");

    REQUIRE(editing.click(editing.center_of("history_conflict_row_0")));
    editing.tick();
    CHECK(details_contain(editing, "c.json"));
    REQUIRE(editing.click(editing.center_of("history_resolve_value")));
    editing.type("mine");
    REQUIRE(editing.click(editing.center_of("history_resolve_use_value")));
    editing.tick();
    const auto c_parsed = json::parse(read_shared_file(a.root, "c.json"));
    REQUIRE(c_parsed.ok());
    CHECK(json::string_at(c_parsed.value(), "val") == "mine");
    CHECK(text_of(editing, "history_conflicts_mode") == "Conflicts");
    CHECK(std::any_of(editing.panels->console().begin(), editing.panels->console().end(),
                      [](const editor::ConsoleLine& line) {
                          return line.text.starts_with("> history.resolve ") &&
                                 line.text.find(R"("value":"mine")") != std::string::npos;
                      }));

    REQUIRE(editing.click(editing.center_of("history_changes_mode")));
    editing.tick();
    CHECK(
        std::any_of(editing.panels->history_rows().begin(), editing.panels->history_rows().end(),
                    [](const editor::HistoryRow& row) { return row.label == "history.resolve"; }));
}

TEST_CASE("the History tab shows superseded resolutions as dimmed notes") {
    auto now = std::make_shared<std::int64_t>(1795352703120);
    SharedRecording a("editor_history_sup_a", "m1111111", "s1", "desk-a", now);
    SharedRecording b("editor_history_sup_b", "m2222222", "s2", "desk-b", now);
    Editing editing(a.root, a.recorder.get());
    editing.session->set_client("editor");

    record_shared_json_pair(a, b, "sup.json", R"({"val":"base"})", R"({"val":"a"})",
                            R"({"val":"b"})", now);
    sync_history_stores(b.root, a.root);
    sync_history_stores(a.root, b.root);
    REQUIRE(a.recorder->apply_shared().ok());
    REQUIRE(b.recorder->apply_shared().ok());

    const command::Reply a_list = editing.session->call("history.conflicts", json::Object{});
    REQUIRE(a_list.ok);
    const json::Array& conflicts = a_list.value.find("conflicts")->as_array();
    REQUIRE(conflicts.size() == 1);
    const std::string cid = json::string_at(conflicts[0], "id");
    const std::string mine_entry = json::string_at(conflicts[0], "mine_entry");
    const std::string theirs_entry = json::string_at(conflicts[0], "theirs_entry");
    const std::int64_t a_n = a.recorder->last_number();

    *now += 2000;
    const command::Reply a_resolved =
        editing.session->call("history.resolve", json::Object{{"conflict", cid}, {"take", "mine"}});
    REQUIRE_MESSAGE(a_resolved.ok, a_resolved.message);

    *now += 2000;
    slash::history::EntryInput res_b;
    res_b.client = "claude-code";
    res_b.command = "history.resolve";
    res_b.files.push_back({"sup.json", R"({"val":"b"})", R"({"val":"win-b"})"});
    res_b.resolves = {cid, mine_entry, theirs_entry};
    res_b.seen_override = {{"m1111111/s1", a_n}};
    write_shared_file(b.root, "sup.json", R"({"val":"win-b"})");
    REQUIRE(b.recorder->record(res_b).ok());

    sync_history_stores(b.root, a.root);
    const auto applied = a.recorder->apply_shared();
    REQUIRE(applied.ok());
    REQUIRE(applied.value().superseded.size() == 1);

    open_history(editing);
    REQUIRE(editing.click(editing.center_of("history_conflicts_mode")));
    editing.tick();
    const command::Reply after_sup = editing.session->call("history.conflicts", json::Object{});
    REQUIRE(after_sup.ok);
    REQUIRE(after_sup.value.find("superseded")->as_array().size() == 1);
    REQUIRE(exists(editing, "history_superseded_0"));
    const world::World& panels = *editing.panels->world();
    const std::string note =
        panels.ecs().get<world::Label>(panels.find("history_superseded_0")).text;
    CHECK(note.find(cid.substr(0, 8)) != std::string::npos);
    CHECK(panels.ecs()
              .get<world::Widget>(panels.find("history_superseded_0"))
              .theme_colors.at("font_color") == editor::kDimColor);
}
