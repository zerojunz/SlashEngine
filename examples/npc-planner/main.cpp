
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/npc/npc.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <cstdio>
#include <string>
#include <string_view>

namespace {

namespace command = slash::command;
namespace json = slash::json;
namespace npc = slash::npc;
namespace world = slash::world;

void answer_bell(world::World& world, double /*seconds*/) {
    for (const world::Event& event : world.events()) {
        if (event.kind != "bell") {
            continue;
        }
        for (const entt::entity agent : world.ecs().view<world::NpcAgent>()) {
            (void)npc::set_fact(world, agent, "alarm", 1);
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

void print_villagers(world::World& world) {
    std::printf("tick %llu:", static_cast<unsigned long long>(world.tick()));
    for (const char* id : {"ann", "bob", "guard"}) {
        const entt::entity entity = world.find(id);
        const auto& place = world.ecs().get<world::Transform3D>(entity).position;
        const auto& agent = world.ecs().get<world::NpcAgent>(entity);
        std::printf(" %s at (%.2f, %.2f) %s/%s", id, static_cast<double>(place.x),
                    static_cast<double>(place.z), agent.goal.empty() ? "-" : agent.goal.c_str(),
                    agent.plan.empty() ? "-" : agent.plan.front().c_str());
    }
    std::printf("\n");
}

void run(command::Session& session, int seconds) {
    for (int second = 0; second < seconds; ++second) {
        session.call("step", json::parse(R"({"ticks": 60})").value());
        print_villagers(session.world());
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
    session.world().add_system("answer_bell", answer_bell, {.doc = "Spreads the guard's alarm."});
    call(session, "events.subscribe",
         R"({"kinds": ["npc_goal_changed", "npc_action_failed", "bell"]})");

    call(session, "npc.plan", R"({"brain": "brains/villager.npc.json", "check": true})");
    call(session, "npc.plan", R"({"id": "bob"})");

    run(session, 4);

    npc::set_fact(session.world(), session.world().find("guard"), "thief_seen", 1);
    run(session, 3);
    call(session, "events.read", R"({"subscription": "events_1"})");

    call(session, "npc.plan", R"({"id": "ann"})");
    call(
        session, "npc.plan",
        R"({"brain": "brains/villager.npc.json", "goal": "eat", "facts": {"hungry": true, "food": 0}})");
    call(session, "npc.plan", R"({"id": "ann", "facts": {"hungri": true}})");
    return 0;
}
