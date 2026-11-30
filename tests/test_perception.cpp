#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/npc/npc.hpp"
#include "slash/npc/perception.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/physics3d/physics3d.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace asset = slash::asset;
namespace json = slash::json;
namespace npc = slash::npc;
namespace world = slash::world;

namespace {

constexpr double kTick = 1.0 / 60.0;

struct MemoryFiles {
    std::map<std::string, std::string, std::less<>> files;

    asset::FileSource source() {
        return {
            .read = [this](std::string_view path) -> slash::Result<std::string> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return slash::make_error(slash::ErrorCode::NotFound, "no such file");
                }
                return it->second;
            },
            .stamp = [this](std::string_view path) -> std::optional<asset::FileStamp> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return std::nullopt;
                }
                return asset::FileStamp{.modified = 1, .size = it->second.size()};
            },
        };
    }
};

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

// A world with physics, the npc and perception systems, and the events it emits.
struct Scene {
    MemoryFiles files;
    asset::Assets assets{files.source()};
    world::ComponentRegistry components;
    world::World world{components};
    std::vector<world::Event> events;

    Scene() {
        world::register_builtin_components(components);
        slash::physics3d::install(world);
        slash::physics2d::install(world);
        npc::install(world, assets);
        world.set_event_listener([this](const world::Event& event) { events.push_back(event); });
    }

    entt::entity create(std::string_view id, std::string_view components_json) {
        const entt::entity entity = world.create(id).value();
        const json::Value values = parse(components_json);
        for (const auto& [name, fields] : values.as_object()) {
            std::string path;
            REQUIRE(components.find(name)->assign(world, entity, fields, path).ok());
        }
        return entity;
    }

    // The perception events about an entity, as "kind source".
    std::vector<std::string> heard_of(std::string_view entity) {
        std::vector<std::string> out;
        for (const world::Event& event : events) {
            if (event.id == entity && event.kind.starts_with("perception_")) {
                const json::Value* source = event.data.find("source");
                out.push_back(event.kind + " " +
                              (source != nullptr && source->is_string() ? source->as_string()
                                                                        : std::string("-")));
            }
        }
        events.clear();
        return out;
    }

    world::Perceiver& senses(entt::entity entity) {
        return world.ecs().get<world::Perceiver>(entity);
    }

    void move(entt::entity entity, slash::Vec3 to) {
        world.ecs().get<world::Transform3D>(entity).position = to;
    }

    void run(double seconds) {
        for (double t = 0.0; t < seconds - 1e-9; t += kTick) {
            world.step(kTick);
        }
    }
};

using Names = std::vector<std::string>;

} // namespace

TEST_CASE("a perceiver sees sources in front of it, near enough, with nothing in the way") {
    Scene scene;
    // A guard at the origin looking along -z, and a player 10 meters in front of it.
    const entt::entity guard =
        scene.create("guard", R"({"Transform3D": {}, "Perceiver": {"sight_angle": 45}})");
    const entt::entity player = scene.create(
        "player",
        R"({"Transform3D": {"position": [0, 0, -10]}, "PerceptionSource": {"group": "player"}})");
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard") == Names{"perception_seen player"});
    REQUIRE(scene.senses(guard).known.size() == 1);
    CHECK(scene.senses(guard).known[0].sense == "sight");
    CHECK(scene.senses(guard).known[0].age == 0.0F);
    CHECK(npc::check_sight(scene.world, guard, player).sees);
    // Still seen: no new event.
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard").empty());

    // Out to the side, past 45 degrees: lost, then remembered for memory seconds.
    scene.move(player, {9.0F, 0.0F, -5.0F});
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard") == Names{"perception_lost player"});
    CHECK(npc::check_sight(scene.world, guard, player).reason == "outside its sight angle");
    REQUIRE(scene.senses(guard).known.size() == 1);
    CHECK(scene.senses(guard).known[0].age > 0.0F);
    scene.run(5.1);
    CHECK(scene.senses(guard).known.empty());

    // Too far to notice at 16 meters, but once noticed kept in sight out to 18.
    scene.move(player, {0.0F, 0.0F, -16.0F});
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard").empty());
    CHECK(npc::check_sight(scene.world, guard, player).reason == "too far");
    scene.move(player, {0.0F, 0.0F, -14.0F});
    scene.world.step(kTick);
    scene.move(player, {0.0F, 0.0F, -17.0F});
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard") == Names{"perception_seen player"});

    // A wall in between hides it.
    scene.move(player, {0.0F, 0.0F, -10.0F});
    scene.create("wall", R"({"Transform3D": {"position": [0, 1.5, -5]}, "StaticBody3D": {},
                             "Collider3D": {"shape": "box", "size": [4, 3, 0.5]}})");
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard") == Names{"perception_lost player"});
    const npc::SightCheck blocked = npc::check_sight(scene.world, guard, player);
    CHECK(blocked.reason == "blocked");
    CHECK(scene.world.id_of(blocked.blocker) == "wall");
    scene.senses(guard).line_of_sight = false;
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard") == Names{"perception_seen player"});

    // Groups it doesn't notice, and invisible sources, aren't seen.
    scene.senses(guard).groups = {"intruder"};
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard") == Names{"perception_lost player"});
    CHECK(npc::check_sight(scene.world, guard, player).reason == "group not noticed");
    scene.senses(guard).groups.clear();
    scene.world.ecs().get<world::PerceptionSource>(player).visible = false;
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard").empty());
    CHECK(npc::check_sight(scene.world, guard, player).reason == "not visible");
}

TEST_CASE("a perceiver hears noises within its hearing range times their loudness") {
    Scene scene;
    const entt::entity guard =
        scene.create("guard", R"({"Transform3D": {}, "Perceiver": {"hearing_range": 10}})");
    const entt::entity thief =
        scene.create("thief", R"({"Transform3D": {"position": [0, 0, 15]}, "PerceptionSource":
                     {"group": "intruder", "visible": false}})");
    // Behind it and 15 meters off: too far for a noise of loudness 1, near enough for 2.
    npc::make_noise(scene.world, {.position = {0.0F, 0.0F, 15.0F}, .maker = thief});
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard").empty());
    npc::make_noise(scene.world,
                    {.position = {0.0F, 0.0F, 15.0F}, .loudness = 2.0F, .maker = thief});
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard") == Names{"perception_heard thief"});
    const world::Perceived* heard = npc::latest(scene.senses(guard), "hearing");
    REQUIRE(heard != nullptr);
    CHECK(heard->group == "intruder");
    CHECK(heard->strength == 2.0F);
    CHECK(heard->position.z == doctest::Approx(15.0));
    // Its own noises it doesn't hear, nor 2D ones.
    npc::make_noise(scene.world, {.position = {}, .maker = guard});
    npc::make_noise(scene.world, {.position = {1.0F, 0.0F, 0.0F}, .flat = true});
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard").empty());
}

TEST_CASE("an NPC's brain gets what it senses as facts and walks to it") {
    Scene scene;
    scene.files.files["guard.npc.json"] = R"({"format": 1,
        "facts": {"sees": false, "hears": false, "caught": false},
        "goals": [
            {"name": "chase", "priority": 2, "when": {"sees": true}, "want": {"caught": true}},
            {"name": "search", "priority": 1, "when": {"hears": true, "sees": false},
             "want": {"hears": false}}],
        "actions": [
            {"name": "run_at", "needs": {"sees": true}, "effects": {"caught": true},
             "do": {"go_to": "$seen", "speed": 4}},
            {"name": "look", "needs": {"hears": true}, "effects": {"hears": false},
             "do": {"go_to": "$heard"}}]})";
    const entt::entity guard = scene.create("guard", R"({"Transform3D": {},
        "Perceiver": {"sight_angle": 30, "memory": 30},
        "NpcAgent": {"brain": "guard.npc.json", "think_interval": 0.1}})");
    const entt::entity player = scene.create(
        "player", R"({"Transform3D": {"position": [0, 0, -8]}, "PerceptionSource": {}})");
    scene.world.ecs().get<world::PerceptionSource>(player).visible = false;
    // A noise to its right: it walks there.
    npc::make_noise(scene.world, {.position = {6.0F, 0.0F, 0.0F}});
    scene.run(0.2);
    CHECK(scene.world.ecs().get<world::NpcAgent>(guard).goal == "search");
    scene.run(3.5);
    CHECK(scene.world.ecs().get<world::Transform3D>(guard).position.x ==
          doctest::Approx(6.0).epsilon(0.1));
    // The player shows itself ahead: it runs at it.
    scene.world.ecs().get<world::Transform3D>(guard).position = {};
    scene.world.ecs().get<world::PerceptionSource>(player).visible = true;
    scene.run(0.2);
    CHECK(scene.world.ecs().get<world::NpcAgent>(guard).goal == "chase");
    scene.run(2.0);
    CHECK(scene.world.ecs().get<world::Transform3D>(guard).position.z <
          static_cast<slash::real_t>(-6.0));
}

TEST_CASE("2D perceivers see along +x, turned with the entity") {
    Scene scene;
    const entt::entity guard = scene.create(
        "guard", R"({"Transform2D": {}, "Perceiver": {"sight_radius": 200, "sight_angle": 40}})");
    const entt::entity player = scene.create(
        "player", R"({"Transform2D": {"position": [100, 0]}, "PerceptionSource": {}})");
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard") == Names{"perception_seen player"});
    // Turned a quarter, it looks along +y and no longer sees it.
    scene.world.ecs().get<world::Transform2D>(guard).rotation = 1.5707964F;
    scene.world.step(kTick);
    CHECK(scene.heard_of("guard") == Names{"perception_lost player"});
    scene.world.ecs().get<world::Transform2D>(guard).rotation = 0.0F;
    scene.create("crate", R"({"Transform2D": {"position": [50, 0]}, "StaticBody2D": {},
                              "Collider2D": {"size": [10, 40]}})");
    CHECK(npc::check_sight(scene.world, guard, player).reason == "blocked");
}
