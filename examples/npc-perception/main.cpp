
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <cstdio>
#include <string>
#include <string_view>

namespace {

namespace command = slash::command;
namespace json = slash::json;
namespace world = slash::world;

void call(command::Session& session, std::string_view name, std::string_view params) {
    const json::Value value = json::parse(params).value();
    std::printf("%.*s %s\n", static_cast<int>(name.size()), name.data(),
                json::write(value, json::Style::Compact).c_str());
    const command::Reply reply = session.call(name, value);
    std::puts(json::write(reply.ok ? reply.value : json::Value(reply.message), json::Style::Compact)
                  .c_str());
}

void print_guard(world::World& world) {
    const entt::entity guard = world.find("guard");
    const auto& place = world.ecs().get<world::Transform3D>(guard).position;
    const auto& agent = world.ecs().get<world::NpcAgent>(guard);
    const auto& senses = world.ecs().get<world::Perceiver>(guard);
    std::printf("tick %llu: guard at (%.2f, %.2f) %s/%s, knows %zu\n",
                static_cast<unsigned long long>(world.tick()), static_cast<double>(place.x),
                static_cast<double>(place.z), agent.goal.empty() ? "-" : agent.goal.c_str(),
                agent.plan.empty() ? "-" : agent.plan.front().c_str(), senses.known.size());
}

void run(command::Session& session, int half_seconds) {
    for (int step = 0; step < half_seconds; ++step) {
        session.call("step", json::parse(R"({"ticks": 30})").value());
        print_guard(session.world());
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
    call(session, "events.subscribe",
         R"({"kinds": ["perception_seen", "perception_lost", "perception_heard",
                       "npc_goal_changed"]})");

    run(session, 1);
    call(session, "perception.check", R"({"id": "guard", "target": "player"})");

    call(session, "perception.noise", R"({"position": [6, 0, -2]})");
    run(session, 1);
    call(session, "perception.noise", R"({"position": [6, 0, -2], "loudness": 1.5})");

    run(session, 10);
    call(session, "perception.check", R"({"id": "guard", "target": "player"})");
    call(session, "events.read", R"({"subscription": "events_1"})");
    return 0;
}
