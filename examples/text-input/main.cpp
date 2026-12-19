
#include "slash/canvas/canvas.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/reflect.hpp"
#include "slash/input/input.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/device.hpp"
#include "slash/text/text.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>

namespace game {

struct Profile {
    std::string name;
    int age = 0;
};
SLASH_COMPONENT(Profile, name, age)

}

namespace {

namespace canvas = slash::canvas;
namespace command = slash::command;
namespace json = slash::json;
namespace render = slash::render;
namespace text = slash::text;
namespace ui = slash::ui;
namespace world = slash::world;

void check(const slash::Result<void>& result) {
    if (!result) {
        std::fprintf(stderr, "%s\n", result.error().message.c_str());
        std::exit(1);
    }
}

void write_font(const std::string& path, std::span<const std::uint8_t> bytes) {
    check(slash::platform::write_file(
        path, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size())));
    std::printf("wrote %s\n", path.c_str());
}

void write_fonts() {
    write_font("fonts/roboto.ttf", text::default_font());
    write_font("fonts/japanese.ttf", text::box_font(U"みら未来", "Japanese Boxes"));
}

void profile(world::World& w, double /*tick_seconds*/) {
    auto* state = w.ecs().try_get<game::Profile>(w.find("form"));
    if (state == nullptr) {
        return;
    }
    for (const ui::UiEvent& event : ui::events(w)) {
        if (event.kind == "text_submitted" && event.id == "name") {
            state->name = event.text;
            w.ecs().get<world::Label>(w.find("status")).text = "Hi, " + event.text;
        }
        if (event.kind == "text_changed" && event.id == "age") {
            int age = 0;
            std::from_chars(event.text.data(), event.text.data() + event.text.size(), age);
            state->age = age;
        }
    }
}

void call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    std::puts(json::write(reply.ok ? reply.value : json::Value(reply.message), json::Style::Compact)
                  .c_str());
}

void print_text_input(const world::World& w) {
    const slash::input::TextInput request = ui::text_input(w);
    if (!request.active) {
        std::puts("text input: off");
        return;
    }
    std::printf("text input: on, field at %g,%g %gx%g, caret %d px in, keyboard %s%s\n",
                request.position.x, request.position.y, request.size.x, request.size.y,
                request.caret, request.keyboard.c_str(), request.show_keyboard ? " (shown)" : "");
}

}

int main() {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    components.add<game::Profile>()
        .set_doc("What the sign-up form was filled in with.")
        .describe("name", {.doc = "The name submitted."})
        .describe("age", {.doc = "The age typed."});
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.project_root = ".";
    options.capture_logs = false;
    command::Session session(components, commands, options);
    world::World& w = session.world();
    w.add_system("profile", profile);

    write_fonts();
    call(session, "scene.open", R"({"path": "main.scene.json"})");
    w.ecs().emplace<game::Profile>(w.find("form"));
    call(session, "events.subscribe",
         R"({"kinds": ["focus_entered", "focus_exited", "editing_toggled", "text_changed",)"
         R"( "text_submitted", "text_change_rejected"]})");

    call(session, "ui.layout", R"({"ids": ["name", "password", "age"]})");

    call(session, "input.inject", R"({"events": [
        {"type": "mouse_button", "button": "left", "position": [100, 56], "pressed": true},
        {"type": "mouse_button", "button": "left", "position": [100, 56], "pressed": false},
        {"type": "text", "text": "Mira "}]})");
    call(session, "step", "{}");
    call(session, "events.read", R"({"subscription": "events_1"})");
    print_text_input(w);

    call(session, "input.inject",
         R"({"events": [{"type": "ime", "text": "みら", "selection": [0, 2]}]})");
    call(session, "step", "{}");
    call(session, "ui.layout", R"({"ids": ["name"]})");
    call(session, "input.inject", R"({"events": [
        {"type": "ime", "text": ""},
        {"type": "text", "text": "未来"}]})");
    call(session, "step", "{}");
    call(session, "events.read", R"({"subscription": "events_1"})");

    call(session, "input.inject", R"({"events": [
        {"type": "action", "action": "ui_text_select_all", "pressed": true},
        {"type": "action", "action": "ui_copy", "pressed": true}]})");
    call(session, "step", "{}");
    call(session, "ui.clipboard", "{}");
    call(session, "ui.layout", R"({"ids": ["name"]})");

    call(session, "input.inject", R"({"events": [
        {"type": "key", "key": "Enter", "pressed": true},
        {"type": "key", "key": "Enter", "pressed": false}]})");
    call(session, "step", "{}");
    call(session, "events.read", R"({"subscription": "events_1"})");

    call(session, "input.inject", R"({"events": [
        {"type": "key", "key": "Tab", "pressed": true},
        {"type": "key", "key": "Tab", "pressed": false},
        {"type": "text", "text": "hunter2"}]})");
    call(session, "step", "{}");
    call(session, "ui.layout", R"({"ids": ["password"]})");

    call(session, "input.inject", R"({"events": [
        {"type": "key", "key": "Tab", "pressed": true},
        {"type": "key", "key": "Tab", "pressed": false},
        {"type": "text", "text": "1234"}]})");
    call(session, "step", "{}");
    print_text_input(w);
    call(session, "input.inject", R"({"events": [
        {"type": "action", "action": "ui_undo", "pressed": true},
        {"type": "text", "text": "34"}]})");
    call(session, "step", "{}");
    call(session, "events.read", R"({"subscription": "events_1"})");
    call(session, "entity.get", R"({"id": "form", "components": ["Profile"]})");
    call(session, "ui.layout", R"({"ids": ["status"]})");

    const auto device =
        render::create_device_or_null({.window = nullptr, .driver = "auto", .debug = false});
    canvas::CanvasRenderer renderer(*device, session.assets());
    const render::TextureId target = device
                                         ->create_texture({.width = 320,
                                                           .height = 240,
                                                           .filter = render::Filter::Linear,
                                                           .render_target = true})
                                         .value();
    check(renderer.draw(w, {.target = target,
                            .clear = render::kDefaultClearColor,
                            .width = 0.0F,
                            .height = 0.0F,
                            .interpolation = 1.0,
                            .texture_filter = render::Filter::Linear,
                            .time = 0.0}));
    std::printf("controls drawn: %zu, boxes drawn: %zu, glyphs drawn: %zu\n",
                renderer.controls_drawn(), renderer.boxes_drawn(), renderer.glyphs_drawn());
    return 0;
}
