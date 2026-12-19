
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/reflect.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace game {

struct Body {
    slash::Vec2 velocity;
};
SLASH_COMPONENT(Body, velocity)

}

namespace {

namespace command = slash::command;
namespace json = slash::json;
namespace world = slash::world;

constexpr float kGravity = 1024.0F;
constexpr float kDespawnY = 1000.0F;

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
    components.add<game::Body>()
        .set_doc("A falling body.")
        .describe("velocity", {.doc = "Pixels per second, as [x, y]."});
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.capture_logs = false;
    command::Session session(components, commands, options);

    world::World& w = session.world();
    w.add_system("gravity", [](world::World& game_world, double tick_seconds) {
        const auto seconds = static_cast<float>(tick_seconds);
        game_world.ecs().view<world::Transform2D, game::Body>().each(
            [seconds](world::Transform2D& transform, game::Body& body) {
                body.velocity.y += kGravity * seconds;
                transform.position = transform.position + body.velocity * seconds;
            });
    });
    w.add_system(
        "despawn",
        [](world::World& game_world, double /*tick_seconds*/) {
            std::vector<entt::entity> gone;
            game_world.ecs().view<const world::Transform2D, const game::Body>().each(
                [&](entt::entity entity, const world::Transform2D& transform, const game::Body&) {
                    if (transform.position.y > kDespawnY) {
                        gone.push_back(entity);
                    }
                });
            for (const entt::entity entity : gone) {
                game_world.destroy(entity);
            }
        },
        {.priority = 1});

    call(session, "batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "ball",
            "components": {"Transform2D": {"position": [40, 0]}, "Body": {}}}},
        {"command": "entity.create", "params": {"id": "floor",
            "components": {"Transform2D": {"position": [0, 600]}}}}]})");
    call(session, "run.until",
         R"({"with": ["Body"], "include": ["Transform2D", "Body"], "omit_defaults": true,
        "where": [{"component": "Transform2D", "field": "position.y", "op": ">", "value": 600}],
        "tick_seconds": 0.015625})");
    call(session, "run.until", R"({"with": ["Body"], "ticks": 10, "tick_seconds": 0.015625,
        "where": [{"component": "Transform2D", "field": "position.x", "op": "!=", "value": 40}]})");
    call(session, "run.until", R"({"with": ["Body"], "until": "none", "tick_seconds": 0.015625})");
    call(session, "undo", "{}");
    call(session, "entity.get", R"({"id": "ball", "components": ["Transform2D", "Body"],
        "omit_defaults": true})");
    return 0;
}
