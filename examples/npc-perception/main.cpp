// NPC senses, as Unreal's AI Perception: main.scene.json has a guard with a Perceiver and an
// NpcAgent, a player with a PerceptionSource and a wall between them. The guard's brain gets what
// it senses as its sees and hears facts: it searches where it hears a noise (go_to "$heard") and
// chases what it sees (go_to "$seen"). The program throws a stone with perception.noise, as
// gameplay code's npc::make_noise would, and asks perception.check what the guard sees and why.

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

// Prints the call as an agent would make it, then the reply.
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

} // namespace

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

    // The player is in front of the guard, but behind the wall.
    run(session, 1);
    call(session, "perception.check", R"({"id": "guard", "target": "player"})");

    // A stone lands to the guard's right: too quiet at 7 meters, heard when thrown harder.
    call(session, "perception.noise", R"({"position": [6, 0, -2]})");
    run(session, 1);
    call(session, "perception.noise", R"({"position": [6, 0, -2], "loudness": 1.5})");

    // It goes to look; from beside the wall it sees the player and runs at it.
    run(session, 10);
    call(session, "perception.check", R"({"id": "guard", "target": "player"})");
    call(session, "events.read", R"({"subscription": "events_1"})");
    return 0;
}
