
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/navigation/navigation.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <cmath>
#include <cstdio>
#include <string_view>

namespace {

namespace command = slash::command;
namespace json = slash::json;
namespace navigation = slash::navigation;
namespace world = slash::world;
using slash::Vec2;
using slash::Vec3;

constexpr float kGuardSpeed = 3.0F;
constexpr float kCatSpeed = 90.0F;

Vec3 toward(Vec3 from, Vec3 to, float step) {
    const Vec3 way = to - from;
    const float length = std::sqrt((way.x * way.x) + (way.y * way.y) + (way.z * way.z));
    return length <= step ? to : from + (way * (step / length));
}

void walk_agents(world::World& world, double seconds) {
    const auto step = static_cast<float>(seconds);
    for (const entt::entity guard : world.ecs().view<world::NavAgent3D>()) {
        if (!navigation::is_navigation_finished(world, guard)) {
            auto& transform = world.ecs().get<world::Transform3D>(guard);
            transform.position =
                toward(transform.position, navigation::next_path_position_3d(world, guard),
                       kGuardSpeed * step);
        }
    }
    for (const entt::entity cat : world.ecs().view<world::NavAgent2D>()) {
        if (!navigation::is_navigation_finished(world, cat)) {
            auto& transform = world.ecs().get<world::Transform2D>(cat);
            const Vec2 next = navigation::next_path_position_2d(world, cat);
            const Vec3 moved = toward({transform.position.x, transform.position.y, 0.0F},
                                      {next.x, next.y, 0.0F}, kCatSpeed * step);
            transform.position = {moved.x, moved.y};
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

void print_agents(const world::World& world) {
    const auto& guard = world.ecs().get<world::Transform3D>(world.find("guard")).position;
    const auto& cat = world.ecs().get<world::Transform2D>(world.find("cat")).position;
    std::printf("tick %llu: guard at (%.2f, %.2f, %.2f), cat at (%.1f, %.1f)\n",
                static_cast<unsigned long long>(world.tick()), guard.x, guard.y, guard.z, cat.x,
                cat.y);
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
    session.world().add_system("walk_agents", walk_agents, {.doc = "Walks agents along paths."});
    call(session, "events.subscribe",
         R"({"kinds": ["link_reached", "target_reached", "navigation_finished"]})");

    call(session, "navigation.map", "{}");
    call(session, "navigation.agent", R"({"id": "guard"})");

    for (int second = 0; second < 3; ++second) {
        session.call("step", json::parse(R"({"ticks": 60})").value());
        print_agents(session.world());
    }
    call(session, "events.read", R"({"subscription": "events_1"})");
    call(session, "navigation.agent", R"({"id": "cat"})");

    call(session, "navigation.path", R"({"from": [1, 0, 1], "to": [10, 0, 2], "metadata": true})");
    call(session, "component.set",
         R"({"id": "hatch", "components": {"NavLink3D": {"navigation_layers": 2}}})");
    call(session, "navigation.path", R"({"from": [1, 0, 1], "to": [10, 0, 2]})");
    call(session, "navigation.path",
         R"({"from": [1, 0, 1], "to": [10, 0, 2], "postprocessing": "edgecentered"})");
    call(session, "navigation.closest", R"({"point": [6, 1, 2]})");
    call(session, "navigation.random", R"({"map": "2d", "uniformly": true, "seed": 7})");
    return 0;
}
