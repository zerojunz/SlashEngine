
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <cmath>
#include <cstdio>
#include <string_view>

namespace {

namespace command = slash::command;
namespace json = slash::json;
namespace physics2d = slash::physics2d;
namespace world = slash::world;

constexpr float kWalkSpeed = 60.0F;

void control_hero(world::World& world, double seconds) {
    const entt::entity hero = world.find("hero");
    auto& body = world.ecs().get<world::CharacterMover2D>(hero);
    if (const auto gravity = physics2d::gravity(world, hero); gravity && !body.on_floor) {
        body.velocity = body.velocity + gravity->gravity * static_cast<float>(seconds);
    }
    body.velocity.x = -kWalkSpeed;
}

void call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    std::puts(json::write(reply.ok ? reply.value : json::Value(reply.message), json::Style::Compact)
                  .c_str());
}

slash::Vec2 position(const world::World& world, std::string_view id) {
    return world.ecs().get<world::Transform2D>(world.find(id)).position;
}

void print_tick(const world::World& world) {
    const slash::Vec2 crate = position(world, "crate");
    const slash::Vec2 hero = position(world, "hero");
    const auto& body = world.ecs().get<world::CharacterMover2D>(world.find("hero"));
    std::printf("tick %llu: crate at (%.1f, %.1f); hero at (%.1f, %.1f)%s, carried at %.1f\n",
                static_cast<unsigned long long>(world.tick()), crate.x, crate.y, hero.x, hero.y,
                body.on_floor ? " on the floor" : "", body.platform_velocity.x);
    const slash::Vec2 planet = position(world, "planet");
    for (const std::string_view id : {"rock_left", "rock_below", "probe"}) {
        const slash::Vec2 at = position(world, id);
        std::printf("  %.*s at (%.1f, %.1f), %.1f from the planet's center\n",
                    static_cast<int>(id.size()), id.data(), at.x, at.y,
                    std::hypot(at.x - planet.x, at.y - planet.y));
    }
}

}

int main() {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.capture_logs = false;
    command::Session session(components, commands, options);

    call(session, "scene.open", R"({"path": "main.scene.json"})");
    session.world().add_system("control_hero", control_hero, {.doc = "Moves the hero."});

    for (int second = 0; second < 3; ++second) {
        session.call("step", json::parse(R"({"ticks": 60})").value());
        print_tick(session.world());
    }

    call(session, "physics.gravity", R"({"ids": ["hero", "rock_below", "probe"]})");
    call(session, "physics.raycast", R"({"from": [100, 150], "to": [100, 250]})");

    std::puts("-- with space's override off, the probe falls with the project's gravity");
    call(session, "component.set",
         R"({"id": "space", "components": {"Zone2D": {"gravity_space_override": "disabled"}}})");
    session.call("step", json::parse(R"({"ticks": 60})").value());
    print_tick(session.world());
    call(session, "physics.gravity", R"({"ids": ["probe"]})");
    return 0;
}
