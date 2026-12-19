
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/reflect.hpp"
#include "slash/services/services.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace game {

struct Race {
    int laps = 0;
};
SLASH_COMPONENT(Race, laps)

}

namespace {

namespace command = slash::command;
namespace json = slash::json;
namespace services = slash::services;
namespace ui = slash::ui;
namespace world = slash::world;

constexpr int kFirstLapMs = 64'000;
constexpr int kFasterEachLapMs = 1'500;
constexpr double kMsPerSecond = 1000.0;

std::string seconds(std::int64_t ms) {
    std::array<char, 32> text{};
    (void)std::snprintf(text.data(), text.size(), "%.1f s", static_cast<double>(ms) / kMsPerSecond);
    return text.data();
}

void set_text(world::World& game_world, std::string_view id, std::string text) {
    game_world.ecs().get<world::Label>(game_world.find(id)).text = std::move(text);
}

void race(world::World& game_world, double /*tick_seconds*/) {
    auto& state = game_world.ecs().get<game::Race>(game_world.find("laps"));
    if (ui::was_pressed(game_world, game_world.find("finish_lap"))) {
        const int lap_ms = kFirstLapMs - kFasterEachLapMs * state.laps;
        ++state.laps;
        (void)services::submit_score(game_world, "best_lap", lap_ms);
        (void)services::unlock_achievement(game_world, "first_finish");
        (void)services::increment_achievement(game_world, "ten_laps");
        set_text(game_world, "laps", std::to_string(state.laps) + " laps");
    }
    if (ui::was_pressed(game_world, game_world.find("best_laps"))) {
        (void)services::load_scores(game_world, "best_lap",
                                    {.time = services::TimeSpan::AllTime,
                                     .collection = services::Collection::Global,
                                     .count = 3});
    }
    if (ui::was_pressed(game_world, game_world.find("trophies"))) {
        (void)services::show_achievements(game_world);
    }
    for (const services::ServiceEvent& event : services::events(game_world)) {
        if (event.kind == "signed_in") {
            set_text(game_world, "status", "Signed in as " + event.player.name);
        } else if (event.kind == "sign_in_failed") {
            set_text(game_world, "status", "Not signed in");
        } else if (event.kind == "achievement_unlocked") {
            set_text(game_world, "status", "Unlocked " + event.id);
        } else if (event.kind == "scores_loaded") {
            std::string board;
            for (const services::Score& score : event.scores.entries) {
                board += (board.empty() ? "" : ", ") + std::to_string(score.rank) + ". " +
                         score.name + " " + seconds(score.value);
            }
            set_text(game_world, "status", board);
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

}

int main() {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    components.add<game::Race>()
        .set_doc("The time trial's laps so far.")
        .describe("laps", {.doc = "Laps finished."});
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.project_root = ".";
    options.capture_logs = false;
    command::Session session(components, commands, options);
    world::World& w = session.world();
    w.add_system("race", race);

    call(session, "scene.open", R"({"path": "main.scene.json"})");
    w.ecs().emplace<game::Race>(w.find("laps"));
    call(session, "events.subscribe", R"({"kinds": ["achievement_unlocked", "scores_loaded"]})");
    call(session, "step", R"({"ticks": 2})");
    call(session, "services.state", R"({"events": 0})");

    call(session, "ui.press", R"({"id": "finish_lap"})");
    call(session, "step", R"({"ticks": 2})");
    call(session, "entity.get", R"({"id": "status", "components": ["Label"]})");

    call(session, "services.test", R"({"scores": {"best_lap": [{"name": "Ana", "score": 61000},
        {"name": "Bo", "score": 66500}]}, "increment": {"achievement": "ten_laps", "steps": 8}})");
    call(session, "ui.press", R"({"id": "finish_lap"})");
    call(session, "step", R"({"ticks": 2})");
    call(session, "entity.get", R"({"id": "status", "components": ["Label"]})");

    call(session, "ui.press", R"({"id": "best_laps"})");
    call(session, "step", R"({"ticks": 2})");
    call(session, "entity.get", R"({"id": "status", "components": ["Label"]})");
    call(session, "events.read", R"({"subscription": "events_1"})");

    call(session, "ui.press", R"({"id": "trophies"})");
    call(session, "step", "{}");
    call(session, "services.state", R"({"events": 0})");
    call(session, "step", R"({"ticks": 2})");
    call(session, "services.state", R"({"events": 0})");

    call(session, "services.test", R"({"unlock": "first_finsh"})");
    call(session, "services.test", R"({"increment": {"achievement": "first_finish"}})");
    return 0;
}
