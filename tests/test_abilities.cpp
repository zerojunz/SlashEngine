#include "slash/asset/assets.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/npc/abilities.hpp"
#include "slash/npc/npc.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace asset = slash::asset;
namespace command = slash::command;
namespace json = slash::json;
namespace npc = slash::npc;
namespace platform = slash::platform;
namespace world = slash::world;

namespace {

constexpr double kTick = 1.0 / 60.0;

constexpr std::string_view kSet = R"({"format": 1,
  "attributes": {
    "health": {"base": 100, "min": 0, "max": "max_health", "empty_tag": "dead"},
    "max_health": {"base": 100},
    "mana": {"base": 50, "min": 0, "max": 50},
    "power": {"base": 10},
    "speed": {"base": 5}},
  "effects": {
    "bolt": {"modifiers": [{"attribute": "health", "add": -5,
                            "by": {"attribute": "power", "scale": -1}}]},
    "burn": {"duration": 3, "period": 1, "tags": ["status.burning"], "blocked_by": ["immune.fire"],
             "modifiers": [{"attribute": "health", "add": -4}], "stacking": "stack",
             "max_stacks": 2},
    "haste": {"duration": 2, "tags": ["status.hasted"],
              "modifiers": [{"attribute": "speed", "multiply": 1.5}]},
    "fortify": {"duration": "infinite", "modifiers": [{"attribute": "max_health", "add": 50}]},
    "stun": {"duration": 1, "tags": ["status.stunned"]},
    "cleanse": {"removes": ["status"]},
    "heal": {"modifiers": [{"attribute": "health", "add": 1000}]}},
  "abilities": {
    "firebolt": {"cost": {"mana": 20}, "cooldown": 2, "target": "other", "range": 10,
                 "effects": ["bolt", "burn"], "blocked_by": ["status.stunned", "dead"],
                 "target_blocked_by": ["dead"]},
    "sprint": {"cooldown": 5, "self_effects": ["haste"]},
    "purify": {"self_effects": ["cleanse"]}}})";

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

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

// A world with the abilities system, a mage at the origin and a goblin 5 meters away.
struct Scene {
    MemoryFiles files;
    asset::Assets assets{files.source()};
    world::ComponentRegistry components;
    world::World world{components};
    std::vector<world::Event> events;
    entt::entity mage = entt::null;
    entt::entity goblin = entt::null;

    Scene() {
        files.files["magic.abilities.json"] = std::string(kSet);
        world::register_builtin_components(components);
        npc::install(world, assets);
        world.set_event_listener([this](const world::Event& event) { events.push_back(event); });
        mage = create("mage", R"({"Transform3D": {},
            "AbilitySystem": {"set": "magic.abilities.json"}})");
        goblin = create("goblin", R"({"Transform3D": {"position": [0, 0, -5]},
            "AbilitySystem": {"set": "magic.abilities.json", "base": {"health": 30}}})");
        world.step(kTick);
        events.clear();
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

    world::AbilitySystem& of(entt::entity entity) {
        return world.ecs().get<world::AbilitySystem>(entity);
    }
    float value(entt::entity entity, std::string_view name) {
        return npc::attribute(world, entity, name).value_or(-1.0F);
    }

    npc::AbilityOutcome use(entt::entity user, std::string_view ability,
                            entt::entity target = entt::null) {
        auto outcome = npc::activate_ability(world, user, ability, target);
        REQUIRE_MESSAGE(outcome.ok(), outcome.error().message);
        return outcome.value();
    }
    npc::AbilityOutcome apply(entt::entity target, std::string_view effect) {
        auto outcome = npc::apply_effect(world, target, effect, entt::null);
        REQUIRE_MESSAGE(outcome.ok(), outcome.error().message);
        return outcome.value();
    }

    // The ability events since the last call, as "kind id detail".
    std::vector<std::string> said() {
        std::vector<std::string> out;
        for (const world::Event& event : events) {
            std::string line = event.kind + " " + event.id;
            for (const char* key : {"ability", "effect", "attribute"}) {
                if (const json::Value* detail = event.data.find(key); detail != nullptr) {
                    line += " " + detail->as_string();
                }
            }
            if (const json::Value* why = event.data.find("why"); why != nullptr) {
                line += " (" + why->as_string() + ")";
            }
            out.push_back(std::move(line));
        }
        events.clear();
        return out;
    }

    void run(double seconds) {
        for (double t = 0.0; t < seconds - 1e-9; t += kTick) {
            world.step(kTick);
        }
    }
};

using Lines = std::vector<std::string>;

std::vector<std::string> messages(std::string_view text) {
    std::vector<std::string> out;
    for (const json::ValidationError& error : npc::validate_abilities(parse(text))) {
        out.push_back(error.path + ": " + error.message);
    }
    return out;
}

} // namespace

TEST_CASE("an ability costs, cools down and applies effects that change attributes") {
    Scene scene;
    CHECK(scene.value(scene.mage, "health") == 100.0F);
    CHECK(scene.value(scene.goblin, "health") == 30.0F);

    // The bolt takes 5 plus the mage's power; the burn takes 4 at once and every second.
    npc::AbilityOutcome outcome = scene.use(scene.mage, "firebolt", scene.goblin);
    CHECK(outcome.done);
    CHECK(outcome.applied == Lines{"bolt", "burn"});
    CHECK(scene.value(scene.mage, "mana") == 30.0F);
    CHECK(scene.value(scene.goblin, "health") == 11.0F);
    CHECK(npc::has_tag(scene.of(scene.goblin).owned, "status.burning"));
    CHECK(npc::has_tag(scene.of(scene.goblin).owned, "status"));
    CHECK(scene.said() == Lines{"ability_activated mage firebolt", "effect_applied goblin bolt",
                                "effect_applied goblin burn"});
    outcome = scene.use(scene.mage, "firebolt", scene.goblin);
    CHECK_FALSE(outcome.done);
    CHECK(outcome.reason == "cooling down for 2 s");

    scene.run(1.0);
    CHECK(scene.value(scene.goblin, "health") == 7.0F);
    CHECK(scene.of(scene.mage).cooldowns.at("firebolt") == doctest::Approx(1.0F).epsilon(0.01));
    scene.run(1.0);
    CHECK(scene.value(scene.goblin, "health") == 3.0F);
    CHECK(scene.of(scene.mage).cooldowns.empty());

    // Again: the bolt empties its health (dead), and the burn stacks.
    outcome = scene.use(scene.mage, "firebolt", scene.goblin);
    CHECK(outcome.done);
    CHECK(scene.value(scene.goblin, "health") == 0.0F);
    CHECK(npc::has_tag(scene.of(scene.goblin).owned, "dead"));
    REQUIRE(scene.of(scene.goblin).effects.size() == 1);
    CHECK(scene.of(scene.goblin).effects[0].stacks == 2);
    CHECK(scene.said() == Lines{"ability_activated mage firebolt", "effect_applied goblin bolt",
                                "attribute_emptied goblin health", "effect_applied goblin burn"});
    scene.run(2.0);
    outcome = scene.use(scene.mage, "firebolt", scene.goblin);
    CHECK(outcome.reason == "needs 20 mana, has 10");
    scene.of(scene.mage).base["mana"] = 50.0F;
    scene.world.step(kTick);
    outcome = scene.use(scene.mage, "firebolt", scene.goblin);
    CHECK(outcome.reason == "the target's tag \"dead\" blocks it");
    // Burn runs out after its 3 seconds.
    scene.run(1.0);
    CHECK(scene.of(scene.goblin).effects.empty());
    CHECK(scene.said() == Lines{"effect_removed goblin burn (expired)"});

    auto unknown = npc::activate_ability(scene.world, scene.mage, "firebolf", scene.goblin);
    REQUIRE_FALSE(unknown.ok());
    CHECK(unknown.error().message ==
          "magic.abilities.json has no ability \"firebolf\"; did you mean \"firebolt\"?");
}

TEST_CASE("effects last, tick, stack, grant tags, and are blocked and removed by tags") {
    Scene scene;
    // A periodic effect ticks as it applies and each period, three times in three seconds.
    CHECK(scene.apply(scene.mage, "burn").done);
    CHECK(scene.value(scene.mage, "health") == 96.0F);
    scene.run(1.0);
    CHECK(scene.value(scene.mage, "health") == 92.0F);
    scene.run(1.0);
    CHECK(scene.value(scene.mage, "health") == 88.0F);
    scene.run(1.0);
    CHECK(scene.value(scene.mage, "health") == 88.0F);
    CHECK(scene.of(scene.mage).effects.empty());
    CHECK_FALSE(npc::has_tag(scene.of(scene.mage).owned, "status"));

    // One with a duration changes the value while it works and leaves the base.
    npc::AbilityOutcome outcome = scene.use(scene.mage, "sprint");
    CHECK(outcome.done);
    CHECK(scene.value(scene.mage, "speed") == 7.5F);
    CHECK(scene.of(scene.mage).base.count("speed") == 0);
    scene.run(2.0);
    CHECK(scene.value(scene.mage, "speed") == 5.0F);

    // An infinite one raises a max; an instant heal stops there.
    CHECK(scene.apply(scene.mage, "fortify").done);
    CHECK(scene.value(scene.mage, "max_health") == 150.0F);
    CHECK(scene.apply(scene.mage, "heal").done);
    CHECK(scene.value(scene.mage, "health") == 150.0F);
    CHECK(npc::remove_effects(scene.world, scene.mage, "fortify") == 1);
    CHECK(scene.value(scene.mage, "health") == 100.0F);
    CHECK(npc::attribute_share(scene.world, scene.mage, "health") == 1.0F);

    // Tags block abilities and effects; an effect that removes tags cleanses them.
    CHECK(scene.apply(scene.mage, "stun").done);
    outcome = scene.use(scene.mage, "firebolt", scene.goblin);
    CHECK(outcome.reason == "blocked by its tag \"status.stunned\"");
    CHECK(scene.use(scene.mage, "purify").done);
    CHECK(scene.of(scene.mage).effects.empty());
    scene.of(scene.goblin).tags.emplace_back("immune.fire");
    scene.world.step(kTick);
    outcome = scene.use(scene.mage, "firebolt", scene.goblin);
    CHECK(outcome.done);
    CHECK(outcome.applied == Lines{"bolt"});
    CHECK(scene.apply(scene.goblin, "burn").reason == "the target's tag \"immune.fire\" blocks it");

    // Range.
    scene.world.ecs().get<world::Transform3D>(scene.goblin).position = {0.0F, 0.0F, -15.0F};
    scene.of(scene.mage).cooldowns.erase("firebolt");
    outcome = scene.use(scene.mage, "firebolt", scene.goblin);
    CHECK(outcome.reason == "the target is 15 away; its range is 10");
    auto checked = npc::check_ability(scene.world, scene.mage, "sprint");
    REQUIRE(checked.ok());
    CHECK(checked.value().reason.starts_with("cooling down for "));

    CHECK(npc::has_tag({"status.burning"}, "status"));
    CHECK(npc::has_tag({"status.burning"}, "status.burning"));
    CHECK_FALSE(npc::has_tag({"status.burning"}, "status.burn"));
    CHECK_FALSE(npc::has_tag({"status"}, "status.burning"));
}

TEST_CASE("an abilities file says what is wrong with it, at each place") {
    CHECK(messages(kSet).empty());
    CHECK(messages(R"({"format": 1, "attributes": {"health": {}},
        "effects": {"hit": {"modifiers": [{"attribute": "helth", "add": -1}]},
                    "dot": {"tags": ["x"]},
                    "odd": {"duration": 1, "modifiers": [{"attribute": "health", "add": 1,
                                                          "multiply": 2}]}},
        "abilities": {"strike": {"effects": ["hti"], "range": 4}}})") ==
          Lines{"/effects/dot/tags: an instant effect has no tags; give it a duration or "
                "\"infinite\"",
                "/effects/hit/modifiers/0/attribute: no attribute is named \"helth\"; did you "
                "mean \"health\"?",
                "/effects/odd/modifiers/0: give one of \"add\", \"multiply\" and \"override\"",
                "/abilities/strike/effects/0: no effect is named \"hti\"; did you mean \"hit\"?",
                "/abilities/strike/range: only an ability whose target is \"other\" has range"});
    CHECK(messages(R"({"format": 1, "attributes": {"a": {"max": "b"}, "b": {"max": "a"},
        "c": {"min": "c"}, "d": {"min": 5, "max": 1}}})") ==
          Lines{"/attributes/a: its min or max reads an attribute whose own bounds read it back",
                "/attributes/b: its min or max reads an attribute whose own bounds read it back",
                "/attributes/c/min: an attribute can't bound itself",
                "/attributes/d/min: its min is more than its max"});
    CHECK(messages(R"({"format": 1, "effects": {"e": {"duration": "forever"}}})") ==
          Lines{"/effects/e/duration: expected seconds or \"infinite\", got \"forever\""});
    CHECK_FALSE(
        npc::parse_abilities(parse(R"({"format": 1, "effects": {"e": {"tags": []}}})")).ok());
}

TEST_CASE("agents use abilities and apply effects through commands") {
    const std::string root = "abilities_project";
    std::filesystem::remove_all(root);
    REQUIRE(platform::create_directories(root).ok());
    REQUIRE(platform::write_file(root + "/magic.abilities.json", std::string(kSet)).ok());
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::Session session(components, commands,
                             command::SessionOptions{.project_root = root, .capture_logs = false});
    const auto call = [&](std::string_view name, std::string_view params) {
        return session.call(name, parse(params));
    };
    command::Reply reply = call("entity.create", R"({"id": "mage", "components": {
        "Transform3D": {}, "AbilitySystem": {"set": "magic.abilities.json"}}})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    reply = call("entity.create", R"({"id": "goblin", "components": {
        "Transform3D": {"position": [0, 0, -5]},
        "AbilitySystem": {"set": "magic.abilities.json", "base": {"health": 30}}}})");
    REQUIRE_MESSAGE(reply.ok, reply.message);

    reply = call("ability.activate", R"({"id": "mage", "ability": "firebolt", "target": "goblin",
                                         "check": true})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value == parse(R"({"ready": true})"));
    reply =
        call("ability.activate", R"({"id": "mage", "ability": "firebolt", "target": "goblin"})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value["activated"] == json::Value(true));
    CHECK(reply.value["applied"] == parse(R"(["bolt", "burn"])"));
    CHECK(reply.value["attributes"]["mana"] == json::Value(30));
    CHECK(reply.value["target_attributes"]["health"] == json::Value(11));
    reply = call("ability.get", R"({"id": "goblin"})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value["tags"] == parse(R"(["status.burning"])"));
    CHECK(reply.value["effects"] == parse(R"([{"effect": "burn", "remaining": 3,
                                               "source": "mage"}])"));
    CHECK(reply.value.find("base") == nullptr);
    reply = call("ability.get", R"({"id": "mage", "target": "goblin"})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value["abilities"] == parse(R"({"firebolt": "cooling down for 2 s",
                                                "purify": "ready", "sprint": "ready"})"));
    CHECK(reply.value["cooldowns"] == parse(R"({"firebolt": 2})"));

    reply = call("ability.apply", R"({"id": "goblin", "effect": "heal", "source": "mage"})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value["applied"] == json::Value(true));
    CHECK(reply.value["attributes"]["health"] == json::Value(100));
    reply = call("ability.apply", R"({"id": "goblin", "remove_tag": "status"})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value["removed"] == json::Value(1));
    CHECK(reply.value["tags"] == parse("[]"));

    reply = call("ability.activate", R"({"id": "mage", "ability": "firebolf"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.message == "/ability: magic.abilities.json has no ability \"firebolf\"; did you "
                           "mean \"firebolt\"?");
    reply = call("ability.apply", R"({"id": "goblin", "effect": "hael"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.message ==
          "/effect: magic.abilities.json has no effect \"hael\"; did you mean \"heal\"?");
    reply = call("entity.create", R"({"id": "rock", "components": {"Transform3D": {}}})");
    REQUIRE(reply.ok);
    reply = call("ability.get", R"({"id": "rock"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.message == "/id: the entity has no AbilitySystem");
    reply = call("schema.get", R"({"kind": "abilities"})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value["properties"].find("abilities") != nullptr);
}
