
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <cstdio>
#include <string_view>

namespace {

namespace command = slash::command;
namespace json = slash::json;
namespace ui = slash::ui;
namespace world = slash::world;

entt::entity slot_of(world::World& w, entt::entity item) {
    for (const auto [entity, control] : w.ecs().view<world::Widget>().each()) {
        if (std::ranges::find(control.children, item) != control.children.end()) {
            return entity;
        }
    }
    return entt::null;
}

void inventory(world::World& w, double /*tick_seconds*/) {
    for (const ui::UiEvent& event : ui::events(w)) {
        if (event.kind != "drop_data") {
            continue;
        }
        const json::Value* id = event.data.find("id");
        const entt::entity item = id != nullptr ? w.find(id->as_string()) : entt::null;
        const entt::entity from = item != entt::null ? slot_of(w, item) : entt::null;
        const entt::entity to = w.find(event.id);
        if (from == entt::null || to == from) {
            continue;
        }
        auto& left = w.ecs().get<world::Widget>(from).children;
        std::erase(left, item);
        if (event.id == "trash") {
            w.destroy(item);
            continue;
        }
        auto& slot = w.ecs().get<world::Widget>(to).children;
        left = slot;
        slot = {item};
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

}

int main() {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.project_root = ".";
    options.capture_logs = false;
    command::Session session(components, commands, options);
    world::World& w = session.world();
    w.add_system("inventory", inventory);

    call(session, "scene.open", R"({"path": "main.scene.json"})");
    call(session, "events.subscribe", R"({"kinds": ["drag_begin", "drop_data", "drag_end"]})");
    call(session, "ui.layout", R"({"ids": ["slot_1", "slot_2", "slot_3", "trash", "sword"]})");

    call(session, "input.inject",
         R"({"events": [{"type": "mouse_motion", "position": [40, 64]}]})");
    call(session, "step", R"({"ticks": 31})");
    call(session, "ui.layout", R"({"ids": ["sword"]})");
    call(session, "frame.summary", R"({"ids": ["sword"]})");

    call(session, "input.inject", R"({"events": [
        {"type": "mouse_button", "button": "left", "position": [40, 64], "pressed": true},
        {"type": "mouse_motion", "position": [60, 64]},
        {"type": "mouse_motion", "position": [152, 64]}]})");
    call(session, "step", "{}");
    call(session, "ui.layout", R"({"ids": ["sword_ghost"]})");

    call(session, "input.inject", R"({"events": [
        {"type": "mouse_button", "button": "left", "position": [152, 64], "pressed": false}]})");
    call(session, "step", "{}");
    call(session, "events.read", R"({"subscription": "events_1"})");
    call(session, "ui.layout", R"({"ids": ["sword"]})");

    call(session, "ui.drag", R"({"from": "potion", "to": "sword"})");
    call(session, "step", "{}");
    call(session, "events.read", R"({"subscription": "events_1"})");
    call(session, "ui.layout", R"({"ids": ["sword", "potion"]})");

    call(session, "input.inject", R"({"events": [
        {"type": "mouse_button", "button": "left", "position": [96, 64], "pressed": true},
        {"type": "mouse_motion", "position": [200, 120]},
        {"type": "mouse_button", "button": "right", "position": [200, 120], "pressed": true},
        {"type": "mouse_button", "button": "right", "position": [200, 120], "pressed": false},
        {"type": "mouse_button", "button": "left", "position": [200, 120], "pressed": false}]})");
    call(session, "step", "{}");
    call(session, "events.read", R"({"subscription": "events_1"})");

    call(session, "ui.drag", R"({"from": "sword", "to": "trash"})");
    call(session, "step", "{}");
    call(session, "events.read", R"({"subscription": "events_1"})");
    call(session, "world.query", R"({"with": ["DragAndDrop"]})");

    call(session, "ui.tooltip", R"({"id": "trash"})");
    call(session, "ui.tooltip", R"({"id": "title"})");
    return 0;
}
