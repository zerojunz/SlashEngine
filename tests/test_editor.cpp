#include "slash/canvas/canvas.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/editor/editor.hpp"
#include "slash/input/input.hpp"
#include "slash/render/device.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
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

// A session with the editor round it, as slash-cli edit has them.
struct Editing {
    world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;
    std::unique_ptr<editor::Editor> panels;

    Editing() {
        world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        command::register_run_commands(commands);
        command::SessionOptions options;
        options.capture_logs = false;
        options.write_files = false;
        session = std::make_unique<command::Session>(components, commands, options);
        panels = std::make_unique<editor::Editor>(*session);
        editor::register_commands(commands, *panels);
    }

    json::Value ok(std::string_view name, std::string_view params = "{}") {
        command::Reply reply = session->call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return std::move(reply.value);
    }

    // One host tick: the editor, then the game if it plays.
    void tick() {
        panels->update(kWindow, kTick);
        if (session->playing()) {
            session->world().step(kTick);
        }
    }

    // The middle of one of the editor's controls, in the window.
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

} // namespace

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

    // The viewport is what the panels leave.
    const editor::Rect viewport = editing.panels->viewport();
    CHECK(viewport.position.x == doctest::Approx(240.0));
    CHECK(viewport.position.y == doctest::Approx(40.0));
    CHECK(viewport.size.x == doctest::Approx(1280.0 - 240.0 - 360.0));
    CHECK(viewport.size.y == doctest::Approx(720.0 - 40.0 - 180.0));
    // The game's controls lay out in it.
    CHECK(ui::settings(editing.session->world()).viewport.x == doctest::Approx(viewport.size.x));

    const json::Value state = editing.ok("editor.state");
    CHECK(json::write(state, json::Style::Compact) ==
          R"({"entities":4,"mode":"edit","playing":false,"selection":[],)"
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
    // Every field shows, defaults too.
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

    // A click selects the field's text, so typing replaces it.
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

    // Ctrl+Z, with no field being edited, undoes it.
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

    // Typed into the bar, with Enter.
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

    // What happens while playing is gone after Stop.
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

    // Agents play it too; playing twice fails.
    CHECK(editing.ok("editor.play")["mode"].as_string() == "play");
    CHECK_FALSE(editing.session->call("editor.play", json::Object{}).ok);
    editing.ok("editor.stop");
    CHECK_FALSE(editing.session->call("editor.stop", json::Object{}).ok);
}

TEST_CASE("while playing, input over the viewport goes to the game in the viewport's pixels") {
    Editing editing;
    editing.tick();
    const editor::Rect viewport = editing.panels->viewport();
    // In edit mode the game sees nothing.
    input::Event move;
    move.type = input::EventType::MouseMotion;
    move.position = viewport.position + Vec2{100.0F, 50.0F};
    CHECK(editing.panels->handle(move));
    editing.ok("editor.play");
    CHECK(editing.panels->handle(move));
    editing.tick();
    CHECK(input::mouse_position(editing.session->world()).x == doctest::Approx(100.0));
    CHECK(input::mouse_position(editing.session->world()).y == doctest::Approx(50.0));

    // Keys are the game's while it plays.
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
    // Edits while playing undo among themselves.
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

    // Keys typed into a field are the field's, even before it edits.
    CHECK(editing.click(editing.center_of("command_bar")));
    editing.tick();
    editing.key(input::Key::Enter);
    editing.tick();
    editing.key(input::Key::Delete);
    editing.tick();
    CHECK((editing.session->world().find("crate") != entt::null));

    // An input method's text goes to the field too.
    input::Event composing;
    composing.type = input::EventType::Ime;
    composing.text = "ka";
    CHECK(editing.panels->handle(composing));
    composing.text.clear();
    CHECK(editing.panels->handle(composing));

    // Off the field, Delete (Backspace on a Mac) destroys them all, the mast with its ship.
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
    // The game's top half is red.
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
    // Red above the viewport's middle, and not below it: the right way up.
    CHECK(at(middle - Vec2{0.0F, viewport.size.y * 0.25F}) == std::vector<int>{255, 0, 0});
    CHECK(at(middle + Vec2{0.0F, viewport.size.y * 0.25F}) != std::vector<int>{255, 0, 0});
    // The toolbar is the editor's, not the game's.
    CHECK(at({600.0F, 5.0F}) != std::vector<int>{255, 0, 0});
    device->destroy_texture(window.value());
}
