#include "fbx.hpp"
#include "gltf.hpp"
#include "humanoid.hpp"

#include "slash/audio/audio.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/log.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/platform.hpp"
#include "slash/platform/run.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/humanoid.hpp"
#include "slash/scene3d/lightmap.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/particle_collision.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/scene3d/voxel_gi.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#if SLASH_HAS_TINYEXR
#include <tinyexr.h>
#endif

namespace cmdtest {

struct Health {
    float current = 100.0F;
    float max = 100.0F;
};
SLASH_COMPONENT(Health, current, max)

struct Follow {
    entt::entity target = entt::null;
    std::string mode = "chase";
};
SLASH_COMPONENT(Follow, target, mode)

} // namespace cmdtest

namespace json = slash::json;
namespace world = slash::world;
namespace command = slash::command;
namespace render = slash::render;
namespace canvas = slash::canvas;
namespace scene3d = slash::scene3d;
using command::Capability;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

struct Engine {
    world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;

    explicit Engine(command::SessionOptions options = {}, bool capture_logs = false) {
        world::register_builtin_components(components);
        components.add<cmdtest::Health>().describe("current", {.doc = "Hit points.", .min = 0.0});
        components.add<cmdtest::Follow>();
        command::register_builtin_commands(commands);
        options.capture_logs = capture_logs;
        session = std::make_unique<command::Session>(components, commands, std::move(options));
    }

    command::Reply call(std::string_view name, std::string_view params = "{}") {
        return session->call(name, parse(params));
    }

    json::Value ok(std::string_view name, std::string_view params = "{}") {
        command::Reply reply = call(name, params);
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return std::move(reply.value);
    }

    command::Reply fails(std::string_view name, std::string_view params, int expected_code) {
        command::Reply reply = call(name, params);
        REQUIRE_FALSE(reply.ok);
        CHECK_MESSAGE(reply.code == expected_code, reply.message);
        return reply;
    }

    json::Value scene() { return ok("scene.get").find("scene")->find("entities")->as_object(); }
};

bool contains(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

} // namespace

TEST_CASE("the registry keeps commands sorted by name") {
    Engine engine;
    std::vector<std::string> names;
    for (const command::Command& c : engine.commands.commands()) {
        names.push_back(c.name);
    }
    CHECK(std::ranges::is_sorted(names));
    CHECK(engine.commands.find("entity.create") != nullptr);
    CHECK(engine.commands.find("entity.creat") == nullptr);
}

TEST_CASE("capabilities parse from a comma-separated list") {
    CHECK(command::parse_capabilities("all").value().size() == 6);
    CHECK(command::parse_capabilities("read,run").value() ==
          std::vector<Capability>{Capability::Read, Capability::Run});
    CHECK(command::parse_capabilities("read,build").value() ==
          std::vector<Capability>{Capability::Read, Capability::Build});
    CHECK(command::parse_capabilities("network").value() ==
          std::vector<Capability>{Capability::Network});
    CHECK_FALSE(command::parse_capabilities("read,write").ok());
}

TEST_CASE("engine.describe lists components with defaults and command names") {
    Engine engine;
    const json::Value result = engine.ok("engine.describe");
    CHECK(result.find("engine")->find("name")->as_string() == "SlashEngine");
    const json::Value& commands = *result.find("commands");
    CHECK(std::ranges::find(commands.as_array(), json::Value("world.query")) !=
          commands.as_array().end());
    bool found = false;
    for (const json::Value& component : result.find("components")->as_array()) {
        if (component.find("name")->as_string() == "Health") {
            found = true;
            CHECK(*component.find("defaults") == parse(R"({"current": 100, "max": 100})"));
        }
    }
    CHECK(found);

    const json::Value full = engine.ok("engine.describe", R"({"full": true})");
    CHECK(full.find("commands")->as_array().front().find("params") != nullptr);
}

TEST_CASE("unknown commands suggest the closest name") {
    Engine engine;
    const auto reply = engine.fails("world.qurey", "{}", command::code::kMethodNotFound);
    CHECK(contains(reply.message, "did you mean \"world.query\""));
}

TEST_CASE("params are checked against the command's schema") {
    Engine engine;
    auto reply = engine.fails("step", R"({"ticks": "ten"})", command::code::kInvalidParams);
    CHECK(reply.data.find("path")->as_string() == "/ticks");

    reply = engine.fails("step", R"({"tiks": 10})", command::code::kInvalidParams);
    CHECK(contains(reply.message, "did you mean \"ticks\""));

    reply =
        engine.fails("step", R"({"ticks": 0, "tick_seconds": -1})", command::code::kInvalidParams);
    CHECK(reply.data.find("errors")->size() == 2);

    // Null params count as an empty object.
    CHECK(engine.session->call("history.get", json::Value()).ok);
}

TEST_CASE("entity.create applies components and returns the id") {
    Engine engine;
    CHECK(engine.ok("entity.create", R"({"id": "player", "components": {
            "Transform2D": {"position": [64, 32]}, "Health": {"current": 50}}})") ==
          parse(R"({"id": "player"})"));
    CHECK(engine.ok("entity.create").find("id")->as_string() == "entity_1");
    CHECK(engine.scene() == parse(R"({
        "entity_1": {},
        "player": {"components": {"Health": {"current": 50}, "Transform2D": {"position": [64, 32]}}}
    })"));
}

TEST_CASE("component errors name the field and leave the world unchanged") {
    Engine engine;
    engine.ok("entity.create", R"({"id": "player"})");

    auto reply = engine.fails(
        "entity.create", R"({"id": "enemy", "components": {"Transform2D": {"positon": [1, 2]}}})",
        command::code::kInvalidParams);
    CHECK(reply.data.find("path")->as_string() == "/components/Transform2D/positon");
    CHECK(contains(reply.message, "did you mean \"position\""));

    reply = engine.fails("entity.create", R"({"id": "enemy", "components": {"Helth": {}}})",
                         command::code::kNotFound);
    CHECK(contains(reply.message, "did you mean \"Health\""));

    reply = engine.fails("entity.create",
                         R"({"id": "enemy", "components": {"Health": {"current": -5}}})",
                         command::code::kInvalidParams);
    CHECK(reply.data.find("path")->as_string() == "/components/Health/current");

    reply = engine.fails("entity.create",
                         R"({"id": "enemy", "components": {"Follow": {"target": "ghost"}}})",
                         command::code::kNotFound);
    CHECK(reply.data.find("path")->as_string() == "/components/Follow/target");

    engine.fails("entity.create", R"({"id": "player"})", command::code::kInvalidArgument);

    CHECK(engine.session->world().size() == 1);
    CHECK(engine.session->undo_labels() == std::vector<std::string>{"entity.create"});
}

TEST_CASE("entity.get and entity.destroy find entities by id") {
    Engine engine;
    engine.ok(
        "entity.create",
        R"({"id": "player", "components": {"Transform2D": {"rotation": 1.5}, "Health": {}}})");

    const json::Value all = engine.ok("entity.get", R"({"id": "player"})");
    CHECK(*all.find("components")->find("Transform2D") ==
          parse(R"({"position": [0, 0], "rotation": 1.5, "scale": [1, 1], "skew": 0,
                    "top_level": false, "children": []})"));

    const json::Value compact =
        engine.ok("entity.get", R"({"id": "player", "components": ["Transform2D"],
                                    "omit_defaults": true})");
    CHECK(*compact.find("components") == parse(R"({"Transform2D": {"rotation": 1.5}})"));

    const auto reply = engine.fails("entity.get", R"({"id": "playr"})", command::code::kNotFound);
    CHECK(contains(reply.message, "did you mean \"player\""));

    engine.ok("entity.destroy", R"({"id": "player"})");
    CHECK(engine.session->world().size() == 0);
}

TEST_CASE("component.set reports only what changed") {
    Engine engine;
    engine.ok("entity.create", R"({"id": "player", "components": {"Transform2D": {}}})");
    const json::Value result = engine.ok("component.set",
                                         R"({"id": "player", "components": {
            "Transform2D": {"position": [0, 0], "rotation": 2},
            "Health": {"max": 100}}})");
    CHECK(result == parse(R"({"id": "player", "added": ["Health"],
                              "changed": {"Transform2D": {"rotation": 2}}})"));

    const json::Value removed =
        engine.ok("component.remove", R"({"id": "player", "components": ["Health", "Follow"]})");
    CHECK(*removed.find("removed") == parse(R"(["Health"])"));
}

TEST_CASE("world.query filters by components and field values") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "a", "components": {
            "Transform2D": {"position": [0, 150]}, "Health": {"current": 5}}}},
        {"command": "entity.create", "params": {"id": "b", "components": {
            "Transform2D": {"position": [0, 50]}, "Health": {}}}},
        {"command": "entity.create", "params": {"id": "c", "components": {
            "Transform2D": {"position": [10, 200]}, "Follow": {"target": "a", "mode": "flee"}}}},
        {"command": "entity.create", "params": {"id": "d"}}
    ]})");

    const auto ids = [&](std::string_view params) {
        return *engine.ok("world.query", params).find("entities");
    };
    CHECK(ids("{}") == parse(R"(["a", "b", "c", "d"])"));
    CHECK(ids(R"({"with": ["Health"]})") == parse(R"(["a", "b"])"));
    CHECK(ids(R"({"with": ["Transform2D"], "without": ["Health"]})") == parse(R"(["c"])"));
    CHECK(ids(R"({"where": [{"component": "Transform2D", "field": "position.y", "op": ">",
                             "value": 100}]})") == parse(R"(["a", "c"])"));
    CHECK(ids(R"({"where": [{"component": "Transform2D", "field": "position.1", "op": "<=",
                             "value": 150},
                            {"component": "Health", "field": "current", "op": "<",
                             "value": 10}]})") == parse(R"(["a"])"));
    CHECK(ids(R"({"where": [{"component": "Follow", "field": "target", "value": "a"}]})") ==
          parse(R"(["c"])"));
    CHECK(ids(R"({"where": [{"component": "Follow", "field": "mode", "op": "!=",
                             "value": "chase"}]})") == parse(R"(["c"])"));

    const json::Value limited = engine.ok("world.query", R"({"limit": 2})");
    CHECK(*limited.find("count") == json::Value(4));
    CHECK(limited.find("truncated")->as_bool());
    CHECK(limited.find("entities")->size() == 2);

    const json::Value included = engine.ok(
        "world.query", R"({"with": ["Follow"], "include": ["Follow"], "omit_defaults": true})");
    CHECK(*included.find("entities") ==
          parse(R"([{"id": "c", "components": {"Follow": {"mode": "flee", "target": "a"}}}])"));
    const json::Value everything = engine.ok("world.query", R"({"with": ["Follow"],
                                                                 "include": true})");
    CHECK(everything.find("entities")->as_array().front().find("components")->size() == 2);

    auto reply = engine.fails("world.query", R"({"where": [{"component": "Transform2D",
                                  "field": "positon.y", "value": 1}]})",
                              command::code::kInvalidParams);
    CHECK(reply.data.find("path")->as_string() == "/where/0/field");
    CHECK(contains(reply.message, "did you mean \"position\""));
    engine.fails("world.query", R"({"where": [{"component": "Health", "field": "current",
                                    "op": "<", "value": [1]}]})",
                 command::code::kInvalidParams);
    engine.fails("world.query", R"({"with": ["Helth"]})", command::code::kNotFound);
}

TEST_CASE("undo and redo walk the history") {
    Engine engine;
    engine.ok("entity.create", R"({"id": "player", "components": {"Health": {}}})");
    engine.ok("component.set", R"({"id": "player", "components": {"Health": {"current": 10}}})");
    CHECK(engine.session->undo_labels() ==
          std::vector<std::string>{"entity.create", "component.set"});

    CHECK(engine.ok("undo") == parse(R"({"undone": "component.set", "can_undo": 1,
                                         "can_redo": 1})"));
    CHECK(engine.scene() == parse(R"({"player": {"components": {"Health": {}}}})"));
    engine.ok("undo");
    CHECK(engine.session->world().size() == 0);
    engine.fails("undo", "{}", command::code::kInvalidArgument);

    engine.ok("redo");
    engine.ok("redo");
    CHECK(engine.scene() == parse(R"({"player": {"components": {"Health": {"current": 10}}}})"));
    engine.fails("redo", "{}", command::code::kInvalidArgument);

    engine.ok("undo");
    CHECK(engine.ok("history.get") ==
          parse(R"({"undo": ["entity.create"], "redo": ["component.set"]})"));
    engine.ok("entity.destroy", R"({"id": "player"})");
    CHECK(engine.session->redo_labels().empty());

    // Reads leave no history.
    engine.ok("world.query");
    CHECK(engine.session->undo_labels().size() == 2);
}

TEST_CASE("history keeps at most history_limit steps") {
    command::SessionOptions options;
    options.history_limit = 2;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "a"})");
    engine.ok("entity.create", R"({"id": "b"})");
    engine.ok("entity.create", R"({"id": "c"})");
    CHECK(engine.session->undo_labels().size() == 2);
}

TEST_CASE("batch runs commands as one all-or-nothing step") {
    Engine engine;
    const json::Value result = engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "a"}},
        {"command": "component.set", "params": {"id": "a", "components": {"Health": {}}}},
        {"command": "entity.get", "params": {"id": "a", "omit_defaults": true}}
    ]})");
    CHECK(*result.find("results") == parse(R"([
        {"id": "a"},
        {"id": "a", "added": ["Health"], "changed": {}},
        {"id": "a", "components": {"Health": {}}}
    ])"));
    CHECK(engine.session->undo_labels() == std::vector<std::string>{"batch"});

    const auto reply = engine.fails("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "b"}},
        {"command": "component.set", "params": {"id": "b", "components": {
            "Health": {"curent": 1}}}}
    ]})",
                                    command::code::kInvalidParams);
    CHECK(reply.data.find("index")->as_int() == 1);
    CHECK(reply.data.find("command")->as_string() == "component.set");
    CHECK(reply.data.find("path")->as_string() == "/commands/1/params/components/Health/curent");
    CHECK((engine.session->world().find("b") == entt::null));
    CHECK(engine.session->undo_labels().size() == 1);

    engine.ok("undo");
    CHECK(engine.session->world().size() == 0);

    // Read-only batches leave no history.
    engine.ok("batch", R"({"commands": [{"command": "world.query"}]})");
    CHECK(engine.session->undo_labels().empty());

    engine.fails("batch", R"({"commands": [{"command": "undo"}]})", command::code::kInvalidParams);
    engine.fails("batch", R"({"commands": [{"command": "batch", "params": {"commands": []}}]})",
                 command::code::kInvalidParams);
    const auto unknown = engine.fails("batch", R"({"commands": [{"command": "entity.creat"}]})",
                                      command::code::kInvalidParams);
    CHECK(contains(unknown.message, "did you mean \"entity.create\""));
}

TEST_CASE("dry runs report what would change and change nothing") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "player",
            "components": {"Transform2D": {"position": [1, 2]}, "Health": {}}}},
        {"command": "entity.create", "params": {"id": "enemy"}}]})");
    const json::Value before = engine.scene();
    const std::vector<std::string> history = engine.session->undo_labels();

    CHECK(engine.ok("component.set", R"({"id": "player", "dry_run": true,
            "components": {"Transform2D": {"rotation": 1.5}}})") == parse(R"({
        "dry_run": true,
        "result": {"id": "player", "changed": {"Transform2D": {"rotation": 1.5}}},
        "changes": {"changed": {"player": {"Transform2D": {"rotation": 1.5}}}}
    })"));
    CHECK(engine.scene() == before);
    CHECK(engine.session->undo_labels() == history);

    const json::Value batch = engine.ok("batch", R"({"dry_run": true, "commands": [
        {"command": "entity.create", "params": {"components": {"Transform2D": {}}}},
        {"command": "entity.destroy", "params": {"id": "enemy"}},
        {"command": "component.remove", "params": {"id": "player", "components": ["Health"]}},
        {"command": "component.set", "params": {"id": "player",
            "components": {"Follow": {"mode": "flee"}}}}]})");
    CHECK(*batch.find("changes") == parse(R"({
        "added": ["entity_1"],
        "removed": ["enemy"],
        "changed": {"entity_1": {"Transform2D": {}},
                    "player": {"Follow": {"mode": "flee"}, "Health": null}}
    })"));
    CHECK(engine.scene() == before);
    CHECK(engine.session->undo_labels() == history);

    // The next generated ID and the tick counter are as if the dry runs never happened.
    CHECK(engine.ok("entity.create").find("id")->as_string() == "entity_1");
    CHECK(engine.ok("step", R"({"ticks": 5, "dry_run": true})")
              .find("result")
              ->find("tick")
              ->as_int() == 5);
    CHECK(engine.ok("step").find("tick")->as_int() == 1);
    // The tick's gameplay code saw the entities made for real, and nothing the dry runs did.
    std::vector<std::string> events;
    for (const slash::world::Event& event : engine.session->world().events()) {
        events.push_back(event.kind + " " + event.id);
    }
    CHECK(events == std::vector<std::string>{"entity.created player", "entity.created enemy",
                                             "entity.created entity_1"});
    engine.ok("entity.destroy", R"({"id": "entity_1", "dry_run": true})");
    engine.ok("step");
    CHECK(engine.session->world().events().empty());

    // Replacing the scene: everything would go, and the undo history stays.
    CHECK(*engine.ok("scene.new", R"({"dry_run": true})").find("changes") ==
          parse(R"({"removed": ["enemy", "entity_1", "player"]})"));
    CHECK(engine.scene().size() == 3);
    CHECK(engine.session->undo_labels().size() == history.size() + 3);

    // Errors are reported as usual, and dry_run false is an ordinary call.
    engine.fails("entity.destroy", R"({"id": "nobody", "dry_run": true})",
                 command::code::kNotFound);
    engine.ok("entity.destroy", R"({"id": "enemy", "dry_run": false})");
    CHECK(engine.scene().find("enemy") == nullptr);

    // dry_run goes on the batch, and only commands that change the world take it.
    const command::Reply nested = engine.fails(
        "batch", R"({"commands": [{"command": "entity.create", "params": {"dry_run": true}}]})",
        command::code::kInvalidParams);
    CHECK(nested.data.find("path")->as_string() == "/commands/0/params/dry_run");
    engine.fails("entity.get", R"({"id": "player", "dry_run": true})",
                 command::code::kInvalidParams);
    const json::Value schema = engine.ok("schema.get", R"({"kind": "command", "name": "batch"})");
    CHECK(schema.find("properties")->find("dry_run") != nullptr);
}

TEST_CASE("world snapshots show what changed and restore it") {
    Engine engine;
    engine.ok("entity.create",
              R"({"id": "player", "components": {"Transform2D": {"position": [1, 2]}}})");
    const command::Reply none = engine.fails("world.diff", "{}", command::code::kNotFound);
    CHECK(none.message == "/from: no snapshot is named \"default\"; take one with "
                          "world.snapshot first");
    CHECK(engine.ok("world.snapshot") == parse(R"({"name": "default", "entities": 1})"));
    CHECK(engine.ok("world.diff") == parse("{}"));

    engine.ok("component.set",
              R"({"id": "player", "components": {"Transform2D": {"position": [5, 2]}}})");
    engine.ok("entity.create", R"({"id": "coin"})");
    CHECK(engine.ok("world.diff") == parse(R"({
        "added": ["coin"],
        "changed": {"player": {"Transform2D": {"position": [5, 2]}}}
    })"));

    engine.ok("world.snapshot", R"({"name": "moved"})");
    CHECK(engine.ok("world.diff", R"({"from": "moved", "to": "default"})") == parse(R"({
        "removed": ["coin"],
        "changed": {"player": {"Transform2D": {"position": [1, 2]}}}
    })"));
    const command::Reply typo =
        engine.fails("world.restore", R"({"name": "moev"})", command::code::kNotFound);
    CHECK(typo.message == "/name: no snapshot is named \"moev\"; did you mean \"moved\"?");
    CHECK(typo.data.find("path")->as_string() == "/name");

    // A dry run shows what restoring would change; restoring is one undo step.
    CHECK(*engine.ok("world.restore", R"({"dry_run": true})").find("changes") ==
          engine.ok("world.diff", R"({"from": "moved", "to": "default"})"));
    CHECK(engine.ok("world.restore") == parse(R"({"restored": "default", "entities": 1})"));
    CHECK(engine.ok("world.diff") == parse("{}"));
    CHECK(engine.session->undo_labels().back() == "world.restore");
    engine.ok("undo");
    CHECK(engine.ok("world.diff", R"({"from": "moved"})") == parse("{}"));
}

TEST_CASE("events.subscribe queues entity, command and game events") {
    Engine engine;
    CHECK(engine.fails("events.read", R"({"subscription": "events_1"})", command::code::kNotFound)
              .message == "/subscription: no subscription is named \"events_1\"; start one with "
                          "events.subscribe");
    CHECK(engine.ok("events.subscribe") == parse(R"({"subscription": "events_1"})"));
    CHECK(engine.ok("events.subscribe",
                    R"({"kinds": ["entity.created", "entity.destroyed"], "ids": ["coin"]})") ==
          parse(R"({"subscription": "events_2"})"));

    engine.ok("entity.create", R"({"id": "coin", "components": {"Transform2D": {}}})");
    engine.ok("entity.create", R"({"id": "wall"})");
    engine.ok("component.set", R"({"id": "coin", "components": {"Transform2D": {"rotation": 1}}})");
    // Gameplay code emits its own events.
    engine.session->world().add_system("pickup", [](world::World& w, double /*seconds*/) {
        if (const entt::entity coin = w.find("coin"); coin != entt::null) {
            w.emit("coin_collected", "coin", parse(R"({"value": 5})"));
            w.destroy(coin);
        }
    });
    engine.ok("step");
    // Failed commands and dry runs change nothing, so they queue nothing.
    engine.fails("entity.create", R"({"id": "wall"})", command::code::kInvalidArgument);
    engine.ok("entity.create", R"({"id": "ghost", "dry_run": true})");

    CHECK(engine.ok("events.read", R"({"subscription": "events_1"})") == parse(R"({
        "dropped": 0, "more": false, "events": [
        {"seq": 1, "tick": 0, "kind": "entity.created", "id": "coin"},
        {"seq": 2, "tick": 0, "kind": "command", "command": "entity.create",
         "changes": {"added": ["coin"], "changed": {"coin": {"Transform2D": {}}}}},
        {"seq": 3, "tick": 0, "kind": "entity.created", "id": "wall"},
        {"seq": 4, "tick": 0, "kind": "command", "command": "entity.create",
         "changes": {"added": ["wall"]}},
        {"seq": 5, "tick": 0, "kind": "command", "command": "component.set",
         "changes": {"changed": {"coin": {"Transform2D": {"rotation": 1}}}}},
        {"seq": 6, "tick": 0, "kind": "coin_collected", "id": "coin", "data": {"value": 5}},
        {"seq": 7, "tick": 0, "kind": "entity.destroyed", "id": "coin"},
        {"seq": 8, "tick": 1, "kind": "command", "command": "step",
         "changes": {"removed": ["coin"]}}
    ]})"));
    // The filtered subscription saw only the coin coming and going.
    const json::Value coin = engine.ok("events.read", R"({"subscription": "events_2"})");
    REQUIRE(coin.find("events")->as_array().size() == 2);
    CHECK(coin.find("events")->as_array()[1] ==
          parse(R"({"seq": 7, "tick": 0, "kind": "entity.destroyed", "id": "coin"})"));
    CHECK(engine.ok("events.read", R"({"subscription": "events_1"})").find("events")->size() == 0);

    // Undo reports what it put back; a new scene reports one change, not every entity.
    engine.ok("undo");
    engine.ok("scene.new");
    const json::Value later =
        engine.ok("events.read", R"({"subscription": "events_1", "limit": 1})");
    CHECK(later.find("more")->as_bool());
    CHECK(*later.find("events") == parse(R"([{"seq": 9, "tick": 1, "kind": "command",
        "command": "undo", "changes": {"added": ["coin"],
        "changed": {"coin": {"Transform2D": {"rotation": 1}}}}}])"));
    CHECK(*engine.ok("events.read", R"({"subscription": "events_1"})").find("events") ==
          parse(R"([{"seq": 10, "tick": 1, "kind": "command", "command": "scene.new",
              "changes": {"removed": ["coin", "wall"]}}])"));

    // A full queue drops the oldest events and says how many.
    const std::string created = engine.ok("events.subscribe", R"({"kinds": ["entity.created"]})")
                                    .find("subscription")
                                    ->as_string();
    json::Array creates;
    for (int i = 0; i <= static_cast<int>(command::Session::kMaxQueuedEvents); ++i) {
        json::Value item;
        item["command"] = "entity.create";
        creates.push_back(std::move(item));
    }
    json::Value batch;
    batch["commands"] = json::Array(creates.begin(), creates.begin() + 1000);
    REQUIRE(engine.session->call("batch", batch).ok);
    REQUIRE(engine.session->call("entity.create", json::Value()).ok);
    const json::Value full =
        engine.ok("events.read", R"({"subscription": ")" + created + R"(", "limit": 1000})");
    CHECK(full.find("dropped")->as_int() == 1);
    CHECK(full.find("events")->as_array().front().find("id")->as_string() == "entity_2");

    CHECK(engine.ok("events.unsubscribe", R"({"subscription": "events_2"})") ==
          parse(R"({"unsubscribed": "events_2"})"));
    CHECK(engine.fails("events.read", R"({"subscription": "event_1"})", command::code::kNotFound)
              .message == "/subscription: no subscription is named \"event_1\"; did you mean "
                          "\"events_1\"?");
    CHECK(engine
              .fails("events.subscribe", R"({"kinds": ["entity.create"]})",
                     command::code::kInvalidParams)
              .message == "/kinds/0: unknown event kind \"entity.create\"; did you mean "
                          "\"entity.created\"?");
}

TEST_CASE("sessions only run commands their capabilities allow") {
    command::SessionOptions options;
    options.capabilities = {Capability::Read};
    Engine engine(options);
    engine.ok("world.query");
    const auto reply = engine.fails("entity.create", "{}", command::code::kPermissionDenied);
    CHECK(reply.data.find("capability")->as_string() == "edit");
    engine.fails("batch", R"({"commands": [{"command": "step"}]})",
                 command::code::kPermissionDenied);
    engine.fails("scene.save", R"({"path": "a.scene.json"})", command::code::kPermissionDenied);
}

TEST_CASE("paths stay inside the project folder") {
    command::SessionOptions options;
    options.project_root = "game";
    Engine engine(options);
    const command::Session& session = *engine.session;
    CHECK(session.resolve_path("scenes/main.scene.json").value() == "game/scenes/main.scene.json");
    CHECK(session.resolve_path("scenes\\a.scene.json").value() == "game/scenes/a.scene.json");
    for (const std::string_view bad :
         {"../secret.scene.json", "a/../../b.scene.json", "/etc/passwd", "\\\\server\\share",
          "C:/game/a.scene.json", ".."}) {
        CHECK_MESSAGE(session.resolve_path(bad).error().code == slash::ErrorCode::PermissionDenied,
                      bad);
    }
    CHECK_FALSE(session.resolve_path("").ok());
    CHECK(session.resolve_path("a..b/c.scene.json").ok());
    // Windows opens a device for these names, so no project uses them.
    CHECK(session.resolve_path("levels/aux.scene.json").error().code ==
          slash::ErrorCode::InvalidArgument);
    const command::Reply saved = engine.fails("scene.save", R"({"path": "levels/aux.scene.json"})",
                                              command::code::kInvalidArgument);
    CHECK(contains(saved.message, "a name Windows keeps for a device"));
}

TEST_CASE("scenes save to and open from the project folder") {
    const std::string root = "command_test_project";
    REQUIRE(slash::platform::create_directories(root).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    engine.fails("scene.save", "{}", command::code::kInvalidArgument);
    engine.fails("scene.save", R"({"path": "level.json"})", command::code::kInvalidArgument);

    engine.ok("entity.create", R"({"id": "player", "components": {"Health": {"current": 7}}})");
    CHECK(engine.ok("scene.save", R"({"path": "levels/one/main.scene.json"})") ==
          parse(R"({"path": "levels/one/main.scene.json", "entities": 1})"));
    CHECK(engine.session->scene_path() == "levels/one/main.scene.json");
    const auto text = slash::platform::read_file(root + "/levels/one/main.scene.json");
    REQUIRE(text.ok());
    CHECK(parse(text.value()) == parse(R"({"entities": {"player": {"components": {
                                               "Health": {"current": 7}}}}, "format": 1})"));

    engine.ok("scene.new", R"({"path": "levels/two.scene.json"})");
    CHECK(engine.session->world().size() == 0);
    CHECK(engine.session->undo_labels().empty());
    CHECK(engine.ok("scene.save").find("path")->as_string() == "levels/two.scene.json");

    engine.ok("entity.create", R"({"id": "temp"})");
    CHECK(engine.ok("scene.open", R"({"path": "levels/one/main.scene.json"})") ==
          parse(R"({"path": "levels/one/main.scene.json", "entities": 1})"));
    CHECK((engine.session->world().find("player") != entt::null));
    CHECK(engine.session->undo_labels().empty());

    REQUIRE(slash::platform::write_file(root + "/bad.scene.json",
                                        R"({"entities": {"x": {"components": {
                                            "Health": {"curent": 1}, "Nope": {}}}}, "format": 1})")
                .ok());
    const auto reply = engine.fails("scene.open", R"({"path": "bad.scene.json"})",
                                    command::code::kInvalidArgument);
    CHECK(reply.data.find("file_errors")->size() == 2);
    CHECK((engine.session->world().find("player") != entt::null));
    CHECK(engine.session->scene_path() == "levels/one/main.scene.json");

    engine.fails("scene.open", R"({"path": "missing.scene.json"})", command::code::kNotFound);

    // --scene opens a file that exists, or starts a new scene that saves there.
    CHECK(command::open_or_new_scene(*engine.session, "levels/two.scene.json").ok);
    CHECK(command::open_or_new_scene(*engine.session, "levels/three.scene.json").ok);
    CHECK(engine.session->scene_path() == "levels/three.scene.json");
    CHECK(engine.session->world().size() == 0);
}

TEST_CASE("entities instance scenes, which bring their entities") {
    const std::string root = "command_instance_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    // A player scene, saved with the entity its instances become.
    engine.ok("scene.new", R"({"path": "player.scene.json"})");
    engine.ok("entity.create", R"({"id": "sprite", "components": {
        "Transform2D": {"position": [0, -8]}}})");
    engine.ok("entity.create", R"({"id": "player", "components": {
        "Transform2D": {"children": ["sprite"]}, "Health": {"max": 50}}})");
    engine.fails("scene.save", R"({"root": "nobody"})", command::code::kNotFound);
    CHECK(engine.ok("scene.save", R"({"root": "player"})") ==
          parse(R"({"path": "player.scene.json", "entities": 2, "root": "player"})"));
    CHECK(engine.ok("scene.save") ==
          parse(R"({"path": "player.scene.json", "entities": 2, "root": "player"})"));

    engine.ok("scene.new", R"({"path": "main.scene.json"})");
    engine.ok("entity.create", R"({"id": "hero", "extends": "player.scene.json",
                                   "components": {"Transform2D": {"position": [10, 0]}}})");
    CHECK(engine.ok("entity.get", R"({"id": "hero/sprite", "omit_defaults": true})") == parse(R"({
        "id": "hero/sprite", "components": {"Transform2D": {"position": [0.0, -8.0]}},
        "parent": "hero", "global": {"position": [10, -8], "rotation": 0, "scale": [1, 1]}})"));
    engine.ok("component.set", R"({"id": "hero/sprite", "components": {
        "Transform2D": {"position": [0, -10]}}})");
    CHECK(engine.scene() == parse(R"({
        "hero": {"extends": "player.scene.json",
                 "components": {"Transform2D": {"position": [10.0, 0.0]}}},
        "hero/sprite": {"components": {"Transform2D": {"position": [0.0, -10.0]}}}})"));

    // IDs with '/' belong to instances, and prefab files hold entities of a scene's own.
    engine.fails("entity.create", R"({"id": "hero/hat"})", command::code::kInvalidArgument);
    engine.fails("prefab.save", R"({"id": "hero", "path": "hero.prefab.json"})",
                 command::code::kInvalidArgument);
    engine.fails("prefab.save", R"({"id": "hero/sprite", "path": "sprite.prefab.json"})",
                 command::code::kInvalidArgument);
    engine.fails("scene.save", R"({"root": "hero/sprite"})", command::code::kInvalidArgument);

    // Editing the scene file updates the instance before the next command.
    REQUIRE(slash::platform::write_file(root + "/player.scene.json", R"({"format": 1,
        "root": "player", "entities": {
            "player": {"components": {"Transform2D": {"children": ["sprite", "shadow"]}}},
            "shadow": {"components": {"Transform2D": {"position": [0, 4]}}},
            "sprite": {"components": {"Transform2D": {"position": [0, -8]}}}}})")
                .ok());
    CHECK(*engine.ok("world.query", R"({"with": ["Transform2D"]})").find("entities") ==
          parse(R"(["hero", "hero/shadow", "hero/sprite"])"));

    // Destroying the instance takes what it brought; undo puts it all back.
    const json::Value destroyed = engine.ok("entity.destroy", R"({"id": "hero"})");
    CHECK(destroyed ==
          parse(R"({"destroyed": "hero", "descendants": ["hero/sprite", "hero/shadow"]})"));
    CHECK(engine.session->world().size() == 0);
    engine.ok("undo");
    CHECK(engine.scene() == parse(R"({
        "hero": {"extends": "player.scene.json",
                 "components": {"Transform2D": {"position": [10.0, 0.0]}}},
        "hero/sprite": {"components": {"Transform2D": {"position": [0.0, -10.0]}}}})"));
}

TEST_CASE("entities extend prefabs, and prefab.save writes them") {
    const std::string root = "command_prefab_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/prefabs").ok());
    REQUIRE(slash::platform::write_file(root + "/prefabs/enemy.prefab.json",
                                        R"({"format": 1, "components": {
                                            "Health": {"current": 50, "max": 50},
                                            "Transform2D": {"rotation": 1}}})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    engine.ok("entity.create", R"({"id": "grunt", "extends": "prefabs/enemy.prefab.json",
                                   "components": {"Health": {"current": 20}}})");
    CHECK(engine.ok("entity.get", R"({"id": "grunt", "components": ["Health"]})") == parse(R"({
        "id": "grunt", "extends": "prefabs/enemy.prefab.json",
        "components": {"Health": {"current": 20.0, "max": 50.0}}})"));
    CHECK(engine.scene() == parse(R"({"grunt": {"extends": "prefabs/enemy.prefab.json",
                                                "components": {"Health": {"current": 20.0}}}})"));
    const auto missing =
        engine.fails("entity.create", R"({"id": "x", "extends": "prefabs/gone.prefab.json"})",
                     command::code::kNotFound);
    CHECK(*missing.data.find("path") == "/extends");
    CHECK((engine.session->world().find("x") == entt::null));

    // Editing a prefab file updates its instances before the next command, keeping their
    // overrides: grunt keeps its own current health and loses the Transform2D the prefab dropped.
    REQUIRE(slash::platform::write_file(root + "/prefabs/enemy.prefab.json",
                                        R"({"format": 1, "components": {
                                            "Health": {"current": 80, "max": 80}}})")
                .ok());
    engine.ok("entity.create", R"({"id": "fresh", "extends": "prefabs/enemy.prefab.json"})");
    CHECK(engine.ok("entity.get", R"({"id": "fresh"})").find("components")->size() == 1);
    const json::Value reloaded = parse(R"({
        "id": "grunt", "extends": "prefabs/enemy.prefab.json",
        "components": {"Health": {"current": 20.0, "max": 80.0}}})");
    CHECK(engine.ok("entity.get", R"({"id": "grunt", "omit_defaults": true})") == reloaded);
    CHECK(engine.scene().find("grunt")->find("components")->size() == 1);

    // Undo restores instances with the prefab they had, without reading the file.
    std::filesystem::remove(root + "/prefabs/enemy.prefab.json");
    engine.ok("entity.destroy", R"({"id": "grunt"})");
    engine.ok("undo");
    CHECK(engine.ok("entity.get", R"({"id": "grunt", "omit_defaults": true})") == reloaded);
    CHECK(engine.ok("asset.list", R"({"type": "prefab"})") == parse(R"({"assets": [
        {"path": "prefabs/enemy.prefab.json", "type": "prefab", "refs": 2, "version": 3}]})"));
    const json::Value dry = engine.ok("component.set", R"({"id": "grunt", "dry_run": true,
        "components": {"Health": {"max": 60}}})");
    CHECK(*dry.find("changes") == parse(R"({"changed": {"grunt": {"Health": {"max": 60.0}}}})"));

    // prefab.save writes an entity as a prefab, and later commands read it.
    engine.ok("entity.create", R"({"id": "crate", "components": {"Health": {"max": 5}}})");
    CHECK(engine.ok("prefab.save", R"({"id": "crate", "path": "prefabs/crate.prefab.json"})") ==
          parse(R"({"path": "prefabs/crate.prefab.json", "components": ["Health"]})"));
    const auto text = slash::platform::read_file(root + "/prefabs/crate.prefab.json");
    REQUIRE(text.ok());
    CHECK(parse(text.value()) == parse(R"({"components": {"Health": {"max": 5.0}}, "format": 1})"));
    engine.ok("batch", R"({"commands": [
        {"command": "component.set", "params": {"id": "crate",
                                               "components": {"Health": {"max": 9}}}},
        {"command": "prefab.save", "params": {"id": "crate", "path": "prefabs/crate.prefab.json"}},
        {"command": "entity.create", "params": {"id": "crate_2",
                                               "extends": "prefabs/crate.prefab.json"}}]})");
    CHECK(engine.ok("entity.get", R"({"id": "crate_2", "components": ["Health"]})") ==
          parse(R"({"id": "crate_2", "extends": "prefabs/crate.prefab.json",
                    "components": {"Health": {"current": 100.0, "max": 9.0}}})"));

    // In a dry run, file-writing commands write nothing, but the rest of the batch sees the
    // prefab.
    const json::Value dry_batch = engine.ok("batch", R"({"dry_run": true, "commands": [
        {"command": "prefab.save", "params": {"id": "crate", "path": "prefabs/box.prefab.json"}},
        {"command": "entity.create", "params": {"id": "box", "extends": "prefabs/box.prefab.json"}},
        {"command": "scene.save", "params": {"path": "dry.scene.json"}}]})");
    CHECK(*dry_batch.find("changes") ==
          parse(R"({"added": ["box"], "changed": {"box": {"Health": {"max": 9.0}}}})"));
    CHECK_FALSE(std::filesystem::exists(root + "/prefabs/box.prefab.json"));
    CHECK_FALSE(std::filesystem::exists(root + "/dry.scene.json"));

    // A prefab cannot extend itself.
    const auto loop =
        engine.fails("prefab.save", R"({"id": "crate_2", "path": "prefabs/crate.prefab.json"})",
                     command::code::kInvalidArgument);
    CHECK(contains(loop.message, "loop"));
    engine.fails("prefab.save", R"({"id": "crate", "path": "prefabs/crate.json"})",
                 command::code::kInvalidArgument);
    engine.fails("prefab.save", R"({"id": "crate", "path": "../crate.prefab.json"})",
                 command::code::kPermissionDenied);

    // Scenes save overrides only and open with their prefabs.
    engine.ok("entity.destroy", R"({"id": "grunt"})");
    engine.ok("entity.destroy", R"({"id": "fresh"})");
    engine.ok("scene.save", R"({"path": "main.scene.json"})");
    engine.ok("scene.new");
    CHECK(engine.ok("scene.open", R"({"path": "main.scene.json"})").find("entities")->as_int() ==
          2);
    CHECK(engine.ok("entity.get", R"({"id": "crate_2", "components": ["Health"]})")
              .find("components")
              ->find("Health")
              ->find("max")
              ->as_double() == 9.0);
    std::filesystem::remove_all(root);
}

TEST_CASE("changed files reload, and prefab instances update with their overrides") {
    const std::string root = "command_reload_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/prefabs").ok());
    REQUIRE(slash::platform::create_directories(root + "/data").ok());
    REQUIRE(slash::platform::write_file(root + "/prefabs/enemy.prefab.json",
                                        R"({"format": 1, "components": {"Health": {"max": 50}}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/data/tuning.json", R"({"speed": 3})").ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    // Gameplay code loads assets through the session's asset store.
    auto tuning = engine.session->assets().load<json::Value>("data/tuning.json");
    REQUIRE(tuning.ok());
    engine.ok("entity.create", R"({"id": "grunt", "extends": "prefabs/enemy.prefab.json",
                                   "components": {"Health": {"current": 20}}})");
    engine.ok("events.subscribe", R"({"kinds": ["asset.reloaded", "command"]})");

    REQUIRE(slash::platform::write_file(root + "/prefabs/enemy.prefab.json",
                                        R"({"format": 1, "components": {"Health": {"max": 90},
                                            "Transform2D": {"rotation": 2}}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/data/tuning.json", R"({"speed": 70})").ok());
    // A loaded asset says what it holds; the prefab, parsed by the entities, holds nothing.
    json::Value listed = engine.ok("asset.list");
    CHECK(listed.find("assets")->as_array().front().find("bytes")->as_int() > 0);
    listed.find("assets")->as_array().front().as_object().erase("bytes");
    CHECK(listed == parse(R"({"assets": [
        {"path": "data/tuning.json", "type": "json", "refs": 1, "version": 2},
        {"path": "prefabs/enemy.prefab.json", "type": "prefab", "refs": 1, "version": 2}]})"));
    CHECK(tuning.value()->find("speed")->as_int() == 70);
    CHECK(engine.ok("entity.get", R"({"id": "grunt", "omit_defaults": true})") == parse(R"({
        "id": "grunt", "extends": "prefabs/enemy.prefab.json",
        "components": {"Health": {"current": 20.0, "max": 90.0},
                       "Transform2D": {"rotation": 2.0}}})"));
    CHECK(engine.ok("events.read", R"({"subscription": "events_1"})") == parse(R"({
        "dropped": 0, "more": false, "events": [
        {"seq": 1, "tick": 0, "kind": "asset.reloaded",
         "data": {"path": "data/tuning.json", "type": "json", "version": 2}},
        {"seq": 2, "tick": 0, "kind": "asset.reloaded",
         "data": {"path": "prefabs/enemy.prefab.json", "type": "prefab", "version": 2}},
        {"seq": 3, "tick": 0, "kind": "command", "command": "asset.reload",
         "changes": {"changed": {"grunt": {"Health": {"max": 90.0},
                                           "Transform2D": {"rotation": 2.0}}}}}
    ]})"));
    // The reload is not an undo step: undo reverts the entity.create before it.
    CHECK(engine.session->undo_labels() == std::vector<std::string>{"entity.create"});

    // A prefab that no longer loads leaves its instances as they are.
    REQUIRE(
        slash::platform::write_file(root + "/prefabs/enemy.prefab.json", "{\"format\": 1,").ok());
    const json::Value events = engine.ok("events.read", R"({"subscription": "events_1"})");
    REQUIRE(events.find("events")->size() == 1);
    const json::Value& failed = *events.find("events")->as_array()[0].find("data");
    CHECK(failed.find("path")->as_string() == "prefabs/enemy.prefab.json");
    CHECK(contains(failed.find("error")->as_string(), "is not valid"));
    CHECK(engine.ok("entity.get", R"({"id": "grunt", "components": ["Health"]})")
              .find("components")
              ->find("Health")
              ->find("max")
              ->as_double() == 90.0);
    std::filesystem::remove_all(root);
}

TEST_CASE("storyboard.edit writes entries, refuses stale versions and undoes") {
    const std::string root = "command_storyboard_project";
    std::filesystem::remove_all(root);
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    const auto read = [&](const std::string& path) {
        auto text = slash::platform::read_file(root + "/" + path);
        REQUIRE(text.ok());
        return std::move(text).value();
    };

    const json::Value created = engine.ok("storyboard.edit", R"({"why": "first cast", "edits": [
        {"id": "faction/couriers", "version": null, "set": {"name": "The Couriers"}},
        {"id": "character/mira", "version": null,
         "set": {"name": "Mira", "faction": "faction/couriers"}}]})");
    const std::string mira = created.find("changes")->find("character/mira")->as_string();
    CHECK(created.find("seq")->as_int() == 1);
    CHECK(read("storyboard/world.json") == R"({
  "entries": {
    "character/mira": {
      "faction": "faction/couriers",
      "name": "Mira"
    },
    "faction/couriers": {
      "name": "The Couriers"
    }
  },
  "format": 1
}
)");
    const json::Value line = parse(read("storyboard/journal.jsonl"));
    CHECK(line.find("by")->as_string() == "unknown");
    CHECK(line.find("why")->as_string() == "first cast");
    CHECK(*line.find("changes") == *created.find("changes"));

    CHECK(engine.ok("storyboard.query", R"({"kind": "character"})") == parse(R"({"seq": 1,
        "entries": [{"id": "character/mira", "version": ")" + mira + R"(",
                     "fields": {"name": "Mira"}}]})"));
    engine.fails("storyboard.query", R"({"ids": ["character/mra"]})", command::code::kNotFound);

    // Another agent's change makes a version stale; the error carries the entry as it is now.
    const auto stale = engine.fails("storyboard.edit", R"({"edits": [{"id": "character/mira",
        "version": "0000000a", "set": {"voice": "dry"}}]})",
                                    command::code::kConflict);
    CHECK(stale.data.find("current")->find("version")->as_string() == mira);
    engine.fails("storyboard.edit",
                 R"({"edits": [{"id": "character/mira", "version": ")" + mira +
                     R"(", "set": {"home": "place/nowhere"}}]})",
                 command::code::kInvalidParams);

    // A dry run, and a failed batch, write nothing.
    const std::string world_before = read("storyboard/world.json");
    const std::string journal_before = read("storyboard/journal.jsonl");
    const json::Value dry = engine.ok("storyboard.edit", R"({"dry_run": true, "edits": [
        {"id": "character/mira", "version": ")" + mira + R"(", "set": {"voice": "dry"}}]})");
    CHECK(dry.find("result")->find("seq")->as_int() == 2);
    engine.fails("batch", R"({"commands": [
        {"command": "storyboard.edit", "params": {"edits": [{"id": "place/docks",
                                                             "version": null,
                                                             "set": {"name": "Docks"}}]}},
        {"command": "entity.destroy", "params": {"id": "nobody"}}]})",
                 command::code::kNotFound);
    CHECK(read("storyboard/world.json") == world_before);
    CHECK(read("storyboard/journal.jsonl") == journal_before);

    // A batch that edits the world and the storyboard is one undo step.
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "courier"}},
        {"command": "storyboard.edit", "params": {"edits": [{"id": "place/docks",
                                                             "version": null,
                                                             "set": {"name": "Docks"}}]}}]})");
    CHECK(engine.session->undo_labels() == std::vector<std::string>{"storyboard.edit", "batch"});
    engine.ok("undo");
    CHECK(engine.scene().size() == 0);
    CHECK(read("storyboard/world.json") == world_before);
    engine.ok("redo");
    CHECK(engine.scene().size() == 1);
    CHECK(contains(read("storyboard/world.json"), "place/docks"));
    engine.ok("undo");

    // Undo of an edit that changed only files leaves the world alone, and is journaled.
    engine.ok("entity.create", R"({"id": "bystander"})");
    engine.session->clear_history();
    const json::Value voiced = engine.ok("storyboard.edit", R"({"edits": [{"id": "character/mira",
        "version": ")" + mira + R"(", "set": {"voice": "dry"}}]})");
    engine.ok("undo");
    CHECK(engine.scene().size() == 1);
    CHECK(read("storyboard/world.json") == world_before);
    const std::string journal = read("storyboard/journal.jsonl");
    CHECK(contains(journal, R"("why":"undo")"));
    engine.ok("redo");
    CHECK(contains(read("storyboard/world.json"), R"("voice": "dry")"));

    // Undo is refused, and changes nothing, once someone else changed the entry since.
    const std::string edited_elsewhere = R"({"format": 1, "entries": {
        "character/mira": {"name": "Mira", "voice": "warm", "faction": "faction/couriers"},
        "faction/couriers": {"name": "The Couriers"}}})";
    REQUIRE(slash::platform::write_file(root + "/storyboard/world.json", edited_elsewhere).ok());
    const auto refused = engine.fails("undo", "{}", command::code::kConflict);
    CHECK(contains(refused.message, "could not undo \"storyboard.edit\""));
    CHECK(read("storyboard/world.json") == edited_elsewhere);
    CHECK(engine.session->undo_labels() == std::vector<std::string>{"storyboard.edit"});
    CHECK(voiced.find("changes")->size() == 1);

    // An invalid storyboard file is reported, with every error, before any edit.
    REQUIRE(slash::platform::write_file(root + "/storyboard/story.json",
                                        R"({"format": 1, "entries": {"beat/x": {}}})")
                .ok());
    const auto invalid = engine.fails("storyboard.query", "{}", command::code::kInvalidArgument);
    CHECK(contains(invalid.message, "storyboard/story.json at /entries/beat~1x: missing required"));
    std::filesystem::remove_all(root);
}

TEST_CASE("storyboard.brief gathers the facts a task needs and storyboard.check finds mistakes") {
    const std::string root = "command_brief_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/build/export").ok());
    REQUIRE(slash::platform::create_directories(root + "/prefabs").ok());
    REQUIRE(slash::platform::create_directories(root + "/scenes").ok());
    const auto write = [&](const std::string& path, std::string_view text) {
        REQUIRE(slash::platform::write_file(root + "/" + path, text).ok());
    };
    write("prefabs/crate.prefab.json", R"({"components": {"StoryRef": {"ids": ["item/crate"]}},
        "format": 1})");
    write("scenes/docks.scene.json", R"({"entities": {
        "mira": {"components": {"StoryRef": {"ids": ["character/mira"]}}},
        "crate": {"extends": "prefabs/crate.prefab.json"}}, "format": 1})");
    write("scenes/roof.scene.json",
          R"({"entities": {"sign": {"components": {"StoryRef": {"ids": ["place/rooftop"]}}}},
              "format": 1})");
    // Exports copy scenes into build/; check leaves them to the project's own copy.
    write("build/export/roof.scene.json",
          R"({"entities": {"x": {"components": {"StoryRef": {"ids": ["place/nowhere"]}}}}})");
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    const json::Value first = engine.ok("storyboard.edit", R"({"edits": [
        {"id": "character/mira", "version": null, "set": {"name": "Mira", "home": "place/roofs"}},
        {"id": "place/roofs", "version": null, "set": {"name": "The Roofs"}},
        {"id": "item/crate", "version": null,
         "set": {"name": "Crate", "links": ["prefabs/crate.prefab.json", "art/crate.png"]}},
        {"id": "rule/one_hit", "version": null, "set": {"name": "One hit"}},
        {"id": "term/couriers", "version": null, "set": {"name": "Couriers", "avoid": ["runners"]}},
        {"id": "task/voice", "version": null,
         "set": {"name": "Voice Mira", "refs": ["character/mira"], "status": "open"}}]})");
    const std::int64_t seq = first.find("seq")->as_int();

    const auto ids = [](const json::Value& result, std::string_view key) {
        std::vector<std::string> out;
        for (const json::Value& item : result.find(key)->as_array()) {
            out.push_back(item.find("id")->as_string());
        }
        return out;
    };
    // A scene brings its entities' StoryRef entries and the prefabs they extend.
    const json::Value docks =
        engine.ok("storyboard.brief", R"({"scenes": ["scenes/docks.scene.json"]})");
    CHECK(ids(docks, "entries") ==
          std::vector<std::string>{"character/mira", "item/crate", "rule/one_hit", "task/voice"});
    CHECK(ids(docks, "related") == std::vector<std::string>{"place/roofs"});
    CHECK(docks.find("seq")->as_int() == seq);
    CHECK(docks.find("changed") == nullptr);

    // Entities in the open scene count the same way, and since lists what changed after a seq.
    engine.ok("scene.open", R"({"path": "scenes/docks.scene.json"})");
    const std::string rule = first.find("changes")->find("rule/one_hit")->as_string();
    engine.ok("storyboard.edit",
              R"({"edits": [{"id": "rule/one_hit", "remove": true, "version": ")" + rule + "\"}]}");
    const json::Value mira = engine.ok("storyboard.brief", R"({"entities": ["mira"], "since": 1})");
    CHECK(ids(mira, "entries") == std::vector<std::string>{"character/mira", "task/voice"});
    CHECK(*mira.find("changed") == parse(R"({"rule/one_hit": null})"));
    CHECK(ids(engine.ok("storyboard.brief", R"({"entities": ["crate"]})"), "entries") ==
          std::vector<std::string>{"item/crate"});

    const auto unknown =
        engine.fails("storyboard.brief", R"({"entities": ["mria"], "ids": ["character/mia"]})",
                     command::code::kNotFound);
    const json::Value& unknown_errors = *unknown.data.find("errors");
    REQUIRE(unknown_errors.size() == 2);
    CHECK(unknown_errors.as_array()[0].find("path")->as_string() == "/ids/0");
    CHECK(contains(unknown_errors.as_array()[0].find("message")->as_string(),
                   "did you mean \"character/mira\"?"));
    CHECK(unknown_errors.as_array()[1].find("path")->as_string() == "/entities/0");
    CHECK(contains(unknown_errors.as_array()[1].find("message")->as_string(),
                   "did you mean \"mira\"?"));

    // check reads every scene and prefab, and the open scene as it is now. Hand edits to the
    // storyboard are checked too.
    engine.ok("component.set",
              R"({"id": "mira", "components": {"StoryRef": {"ids": ["character/mia"]}}})");
    write("storyboard/story.json", R"({"entries": {"beat/arrival": {"name": "Arrival",
        "place": "place/roof", "summary": "The runners land."}}, "format": 1})");
    const json::Value checked = engine.ok("storyboard.check");
    CHECK_FALSE(checked.find("valid")->as_bool());
    std::vector<std::string> errors;
    for (const json::Value& error : checked.find("errors")->as_array()) {
        errors.push_back(error.find("file")->as_string() + " " + error.find("path")->as_string());
    }
    CHECK(errors == std::vector<std::string>{
                        "storyboard/story.json /entries/beat~1arrival/place",
                        "storyboard/story.json /entries/beat~1arrival/summary",
                        "scenes/roof.scene.json /entities/sign/components/StoryRef/ids/0",
                        "scenes/docks.scene.json /entities/mira/components/StoryRef/ids/0",
                    });
    CHECK(*checked.find("warnings") == parse(R"([{"file": "storyboard/world.json",
        "message": "links to \"art/crate.png\", which does not exist",
        "path": "/entries/item~1crate/links/1"}])"));
    std::filesystem::remove_all(root);
}

TEST_CASE("storyboard.check holds textures to their palettes and budgets") {
    const std::string root = "command_palette_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/art/sprites").ok());
    REQUIRE(slash::platform::create_directories(root + "/build/export/art/sprites").ok());
    // A sprite in one color, and a wide title; a copy in build/ is left to the project's own.
    const auto png = [&](const std::string& path, std::uint32_t width, std::uint32_t height,
                         std::array<std::uint8_t, 4> color) {
        render::Image image{.width = width, .height = height, .pixels = {}};
        for (std::uint32_t i = 0; i < width * height; ++i) {
            image.pixels.insert(image.pixels.end(), color.begin(), color.end());
        }
        REQUIRE(
            slash::platform::write_file(root + "/" + path, render::encode_png(image).value()).ok());
    };
    png("art/sprites/crate.png", 4, 4, {255, 0, 0, 255});
    png("build/export/art/sprites/crate.png", 4, 4, {0, 0, 255, 255});
    png("art/title.png", 300, 20, {255, 0, 77, 255});
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("storyboard.edit", R"({"edits": [
        {"id": "palette/pico", "version": null, "set": {"name": "PICO-8",
         "colors": {"black": "#000000", "red": "#ff004d"}, "links": ["art/sprites"]}},
        {"id": "budget/textures", "version": null, "set": {"name": "Textures",
         "texture_size": 256}}]})");
    CHECK(engine.ok("storyboard.check") == parse(R"({"errors": [
        {"file": "art/sprites/crate.png", "path": "",
         "message": "has 16 pixels in 1 color not in palette/pico: #ff0000 at (0, 0), nearest \"red\" #ff004d"},
        {"file": "art/title.png", "path": "",
         "message": "is 300x20 pixels; budget/textures allows 256 on a side"}],
        "valid": false})"));

    png("art/sprites/crate.png", 4, 4, {255, 0, 77, 255});
    png("art/title.png", 256, 20, {255, 0, 77, 255});
    CHECK(engine.ok("storyboard.check") == parse(R"({"valid": true})"));
    std::filesystem::remove_all(root);
}

TEST_CASE("a file changed on disk while a command ran is not overwritten") {
    const std::string root = "command_conflict_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/notes.txt", "first").ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    // A command that reads a file, then finds another agent wrote it before it staged its own.
    engine.commands.add({
        .name = "test.race",
        .description = "Stages a file that changes on disk meanwhile.",
        .capabilities = {Capability::Edit},
        .effect = command::Effect::Edit,
        .params = parse(R"({"type": "object"})"),
        .handler =
            [&](command::Session& session, const json::Value& /*params*/) {
                REQUIRE(session.read_project_file("notes.txt").value() == "first");
                REQUIRE(slash::platform::write_file(root + "/notes.txt", "theirs").ok());
                REQUIRE(session.stage_file("notes.txt", "mine").ok());
                REQUIRE(session.stage_append("log.txt", "line\n").ok());
                return command::Reply::success(json::Object{});
            },
    });
    const auto reply = engine.fails("test.race", "{}", command::code::kConflict);
    CHECK(contains(reply.message, "\"notes.txt\" changed on disk"));
    CHECK(slash::platform::read_file(root + "/notes.txt").value() == "theirs");
    CHECK_FALSE(slash::platform::exists(root + "/log.txt"));
    CHECK(engine.session->undo_labels().empty());
    // Read commands cannot stage files.
    CHECK_FALSE(engine.session->stage_file("notes.txt", "x").ok());
    std::filesystem::remove_all(root);
}

TEST_CASE("a session reads the files it was given in place of the disk") {
    const std::string root = "command_given_files_project";
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/b.txt", "on disk").ok());
    command::SessionOptions options;
    options.project_root = root;
    options.files = {{"a.txt", "given"}, {"b.txt", "given over the disk"}};
    Engine engine(options);
    // Given, with no such file on the disk, and given over one that is.
    CHECK_FALSE(slash::platform::exists(root + "/a.txt"));
    CHECK(engine.session->read_project_file("a.txt").value() == "given");
    CHECK(engine.session->read_project_file("b.txt").value() == "given over the disk");
    // A file not given comes from the disk as before, and one nowhere is absent.
    REQUIRE(slash::platform::write_file(root + "/c.txt", "disk").ok());
    CHECK(engine.session->read_project_file("c.txt").value() == "disk");
    CHECK_FALSE(engine.session->read_project_file("d.txt").value().has_value());
    // A path outside the project is refused even where a file is given for it.
    CHECK_FALSE(engine.session->read_project_file("../a.txt").ok());
    std::filesystem::remove_all(root);
}

TEST_CASE("step advances the simulation and undo reverts it") {
    Engine engine;
    engine.ok("entity.create", R"({"id": "ball", "components": {"Transform2D": {}}})");
    engine.session->world().add_system("fall", [](world::World& w, double seconds) {
        w.ecs().view<world::Transform2D>().each([&](world::Transform2D& transform) {
            transform.position.y += static_cast<float>(seconds * 60.0);
        });
    });
    CHECK(engine.ok("step", R"({"ticks": 3})") == parse(R"({"ticks": 3, "tick": 3})"));
    const auto y = [&] {
        return engine.ok("entity.get", R"({"id": "ball"})")
            .find("components")
            ->find("Transform2D")
            ->find("position")
            ->as_array()[1]
            .as_double();
    };
    CHECK(y() == doctest::Approx(3.0));
    engine.ok("undo");
    CHECK(y() == doctest::Approx(0.0));
}

TEST_CASE("run.until steps until entities match, or until none do") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "ball", "components": {
            "Transform2D": {}, "Health": {}}}},
        {"command": "entity.create", "params": {"id": "wall", "components": {
            "Transform2D": {"position": [0, -50]}}}}]})");
    // The ball falls one pixel a tick and loses ten hit points a tick from tick 21 on.
    engine.session->world().add_system("fall", [](world::World& w, double /*seconds*/) {
        w.ecs().view<world::Transform2D, cmdtest::Health>().each(
            [&](world::Transform2D& transform, cmdtest::Health& health) {
                transform.position.y += 1.0F;
                if (transform.position.y > 20.0F) {
                    health.current -= 10.0F;
                }
            });
    });

    const std::string_view below_floor =
        R"({"where": [{"component": "Transform2D", "field": "position.y", "op": ">", "value": 10}]})";
    CHECK(engine.ok("run.until", below_floor) == parse(R"({
        "count": 1, "entities": ["ball"], "matched": true, "tick": 11, "ticks": 11,
        "truncated": false
    })"));
    // A condition that already holds runs no ticks.
    CHECK(engine.ok("run.until", below_floor).find("ticks")->as_int() == 0);

    // With include, the matching entities come with their components.
    CHECK(engine.ok("run.until", R"({"where": [{"component": "Health", "field": "current",
                                     "op": "<=", "value": 50}],
                                     "include": ["Health"]})") == parse(R"({
        "count": 1, "matched": true, "tick": 25, "ticks": 14, "truncated": false,
        "entities": [{"id": "ball", "components": {"Health": {"current": 50.0, "max": 100.0}}}]
    })"));

    // until "none" waits for the last match to go; the reply then lists no entities.
    CHECK(engine.ok("run.until", R"({"until": "none", "where": [{"component": "Health",
                                     "field": "current", "op": ">", "value": 0}]})") ==
          parse(R"({"count": 0, "entities": [], "matched": true, "tick": 30, "ticks": 5,
                    "truncated": false})"));

    // The tick limit stops a condition that never holds; the reply says it did not match.
    CHECK(engine.ok("run.until", R"({"with": ["Follow"], "ticks": 7})") == parse(R"({
        "count": 0, "entities": [], "matched": false, "tick": 37, "ticks": 7, "truncated": false
    })"));

    // A dry run reports where the world would be and leaves it; undo reverts a real run. The
    // ball's hit points are below Health's minimum of 0 by now, and the world still restores.
    const json::Value dry = engine.ok("run.until", R"({"dry_run": true, "where": [
        {"component": "Transform2D", "field": "position.y", "op": ">=", "value": 40}]})");
    CHECK(dry.find("result")->find("ticks")->as_int() == 3);
    CHECK(*dry.find("changes") == parse(R"({"changed": {"ball": {"Health": {"current": -100.0},
                                         "Transform2D": {"position": [0.0, 40.0]}}}})"));
    const json::Value before = engine.scene();
    engine.ok("run.until", R"({"with": ["Follow"], "ticks": 2})");
    CHECK(engine.scene() != before);
    engine.ok("undo");
    CHECK(engine.scene() == before);

    // It needs something to wait for, and bad conditions point at the bad value.
    const command::Reply nothing =
        engine.fails("run.until", R"({"ticks": 5})", command::code::kInvalidParams);
    CHECK(contains(nothing.message, "give with, without or where"));
    const command::Reply typo =
        engine.fails("run.until", R"({"where": [{"component": "Transform2D", "field": "positon.y",
                                    "value": 1}]})",
                     command::code::kInvalidParams);
    CHECK(typo.data.find("path")->as_string() == "/where/0/field");
    engine.fails("run.until", R"({"with": ["Helth"]})", command::code::kNotFound);
    engine.fails("run.until", R"({"with": ["Health"], "until": "all"})",
                 command::code::kInvalidParams);
}

TEST_CASE("engine.describe lists systems in the order they run") {
    Engine engine;
    world::World& world = engine.session->world();
    world.add_system("movement", [](world::World& /*w*/, double /*dt*/) {},
                     {.doc = "Moves things by their velocity."});
    world.add_system("controls", [](world::World& /*w*/, double /*dt*/) {}, {.priority = -1});
    // Every session applies input, network, HTTP replies, XR and service events first, streams the
    // world in, counts the wind's seconds and plays animations, runs ragdolls, drives vehicles,
    // steps 2D and 3D physics, checks synchronizers' visibility, steps navigation, runs NPCs, moves
    // the camera and parallax, runs particles, hands over models' replies and plays sound with
    // built-in systems that run late, subtitles last. The particle systems are threaded: the CPU
    // ones and GpuEmitter2D's run at the same time, and GpuEmitter3D's, which loads vector fields'
    // textures as GpuEmitter2D's loads its own, runs after them.
    CHECK(
        *engine.ok("engine.describe").find("systems") ==
        parse(
            R"(["input", "multiplayer", "http", "gui", "xr", "services", "online", "world_streaming", "wind", "controls", "movement", "character_2d", "animation_player",
                    "motion_matching", "animation_tree", "ragdoll", "skeleton_modifiers", "path_follow", "ragdoll_2d", "vehicles_2d", "vehicles_3d", "physics2d", "physics3d", "ragdoll_2d_pose", "multiplayer_visibility", "flesh_2d", "flesh_3d", "fluids", "grains", "water", "navigation", "abilities", "perception", "crowds", "fauna", "npc", "quests", "foliage", "animated_sprite_2d",
                    "camera_2d", "parallax_2d", "vfx", "cpu_particles_2d", "cpu_particles_3d", "particle_simulation_2d", "particle_simulation_3d", "gpu_particles_2d", "gpu_particles_3d", "video", "ai", "audio", "subtitles", "prediction"])"));
    CHECK(*engine.ok("engine.describe", R"({"full": true})").find("systems") == parse(R"([
        {"name": "input", "doc": "Applies the input events queued since the last tick.",
         "priority": -1000},
        {"name": "multiplayer",
         "doc": "Polls the world's multiplayer peer: peers joining and leaving, raw packets, remote procedure calls, spawns and synchronizers.",
         "priority": -950},
        {"name": "http", "doc": "Hands HTTP replies that arrived since the last tick to game code's callbacks.",
         "priority": -940},
        {"name": "gui", "doc": "Sends input events to controls: hover, focus, buttons, sliders and text fields.",
         "priority": -900},
        {"name": "xr",
         "doc": "Has each XR interface update its trackers and places the XR nodes by their poses.",
         "priority": -850},
        {"name": "services",
         "doc": "Hands what the ads, analytics, purchases and games backends reported to the game as events.",
         "priority": -800},
        {"name": "online",
         "doc": "Hands what the online backend reported about the player's login, lobbies and voice rooms to the game as events.",
         "priority": -799},
        {"name": "world_streaming",
         "doc": "Loads each StreamedScene3D's scene while a StreamingSource3D is near and unloads it when they have all gone, as Unreal's World Partition streams cells.",
         "priority": -700},
        {"name": "wind", "doc": "Counts the seconds the wind has blown, which WindSource3Ds' gusts follow.",
         "priority": -650},
        {"name": "controls", "priority": -1},
        {"name": "movement", "doc": "Moves things by their velocity.", "priority": 0},
        {"name": "character_2d",
         "doc": "Keeps each Character2D's and Creature2D's cut-out: a child per bone with its Transform2D and a Polygon2D of what its recipe draws there.",
         "priority": 880},
        {"name": "animation_player",
         "doc": "Plays each Animator's animation on its entity's components.",
         "priority": 900},
        {"name": "motion_matching",
         "doc": "Picks each MotionMatcher3D's animation frame by motion matching and plays it.",
         "priority": 905},
        {"name": "animation_tree",
         "doc": "Blends each AnimationGraph's animations into its entity's components.",
         "priority": 910},
        {"name": "ragdoll",
         "doc": "Keeps each Ragdoll3D's bodies, joints and muscles as its profile says and runs its states: hit reactions, falls and getting back up.",
         "priority": 915},
        {"name": "skeleton_modifiers",
         "doc": "Steps the chains of FabrikIK3D, CcdIK3D and JacobianIK3D modifiers that aren't deterministic toward their targets, moves the physical bones that follow the pose and puts bone attachments where their bones are.",
         "priority": 920},
        {"name": "path_follow",
         "doc": "Wraps each SplineFollower2D's and SplineFollower3D's progress and places it on its parent's curve.",
         "priority": 930},
        {"name": "ragdoll_2d",
         "doc": "Keeps each Ragdoll2D's bodies, shapes, joints and muscles as its profile says and runs its states: hit reactions, falls and getting back up.",
         "priority": 940},
        {"name": "vehicles_2d",
         "doc": "Drives each Vehicle2D as its .vehicle.json recipe says, seen from the side: keeps its body, pieces and sprung wheels, runs its drivetrain from its controls, floats boats, flies aircraft, carries its riders and hits what it runs into.",
         "priority": 945},
        {"name": "vehicles_3d",
         "doc": "Drives each Vehicle3D as its .vehicle.json recipe says: keeps its body and wheels, runs its drivetrain from its controls, floats boats, flies aircraft, carries its riders and hits what it runs into.",
         "priority": 945},
        {"name": "physics2d",
         "doc": "Steps 2D physics: moves rigid and character bodies and reports contacts.",
         "priority": 950},
        {"name": "physics3d",
         "doc": "Steps 3D physics: moves rigid and character bodies, reports contacts and breaks Destructible3Ds hit hard enough.",
         "priority": 950},
        {"name": "ragdoll_2d_pose",
         "doc": "Keeps where the physics step left each Ragdoll2D bone, so the next tick tells the animation's pose from it.",
         "priority": 955},
        {"name": "multiplayer_visibility",
         "doc": "Checks the visibility filters of synchronizers whose visibility_update_mode is \"physics\", after physics.",
         "priority": 955},
        {"name": "flesh_2d",
         "doc": "Steps each Character2D's Flesh2D: its muscles from where its cut-out's bones are, moving its parts' points as they are drawn.",
         "priority": 957},
        {"name": "flesh_3d",
         "doc": "Steps each Flesh3D's muscles from where its character model's posed bones are, for the renderer to move its skin by.",
         "priority": 957},
        {"name": "fluids",
         "doc": "Fills, pours into, steps and drains each Fluid3D and Fluid2D: liquids and gases as particles with no grid.",
         "priority": 958},
        {"name": "grains",
         "doc": "Fills, wakes and steps each Grains3D and Grains2D: glued grains that touch with friction, tear, dent and clump.",
         "priority": 958},
        {"name": "water",
         "doc": "Counts the water's clock, measures shores and rings each Water3D and Water2D where bodies and liquids go in, come out and move through it.",
         "priority": 959},
        {"name": "navigation",
         "doc": "Rebuilds changed navigation maps, moves agents along their paths and gives avoiding agents safe velocities.",
         "priority": 960},
        {"name": "abilities",
         "doc": "Ticks each AbilitySystem's effects and cooldowns: effects with a duration run out, periodic ones change base values each period, and attributes and tags are worked out again.",
         "priority": 961},
        {"name": "perception",
         "doc": "Has each Perceiver see the PerceptionSources in its sight and hear the noises made near enough, and remember them for a while.",
         "priority": 962},
        {"name": "crowds",
         "doc": "Moves each Crowd3D's agents to their goals along navigation paths, keeping them apart, near ones every tick and far ones less often, and draws them with its ModelInstances3D.",
         "priority": 963},
        {"name": "fauna",
         "doc": "Runs each Creature3D and Creature2D as its recipe's behavior says: roaming, herding, fleeing, hunting, following and carrying riders, moving, facing and animating it.",
         "priority": 964},
        {"name": "npc",
         "doc": "Runs each NpcAgent's action, then has those due to think choose a goal and plan the cheapest chain of actions to it.",
         "priority": 965},
        {"name": "quests",
         "doc": "Moves each QuestLog's quests on: starts waiting ones whose start_when holds, meets objectives, applies rewards and moves stages on.",
         "priority": 966},
        {"name": "foliage",
         "doc": "Bends Foliage3D and Foliage2D instances away from character and rigid bodies within their type's interaction_radius and springs them back.",
         "priority": 970},
        {"name": "animated_sprite_2d",
         "doc": "Plays each Flipbook2D's animation on its Sprite2D.", "priority": 1000},
        {"name": "camera_2d",
         "doc": "Moves the current Camera2D's drag margins and smoothing on by the tick.",
         "priority": 1050},
        {"name": "parallax_2d",
         "doc": "Scrolls each Parallax2D with the current camera and its autoscroll.",
         "priority": 1060},
        {"name": "vfx",
         "doc": "Plays each VisualEffect3D's and VisualEffect2D's recipe, its layers as entities under it, and shakes the current cameras by CameraShakes.",
         "priority": 1090},
        {"name": "cpu_particles_2d",
         "doc": "Emits, moves and ages each Emitter2D's particles.", "priority": 1100,
         "threaded": true, "stage": 42, "reads": ["Transform2D", "WindSource2D", "PhysicsField2D"],
         "writes": ["Emitter2D"]},
        {"name": "cpu_particles_3d",
         "doc": "Emits, moves and ages each Emitter3D's particles.", "priority": 1100,
         "threaded": true, "stage": 42, "reads": ["Transform3D", "WindSource3D", "PhysicsField3D"],
         "writes": ["Emitter3D"]},
        {"name": "particle_simulation_2d",
         "doc": "Runs each ParticleSimulation2D's stages over its Emitter2D: neighbors, curl noise, collision, attributes and events.",
         "priority": 1105},
        {"name": "particle_simulation_3d",
         "doc": "Runs each ParticleSimulation3D's stages over its Emitter3D: neighbors, curl noise, collision, attributes and events.",
         "priority": 1105},
        {"name": "gpu_particles_2d",
         "doc": "Steps each GpuEmitter2D's emission for renderers to run.", "priority": 1110,
         "threaded": true, "stage": 45,
         "reads": ["Transform2D", "Occluder2D", "TileLayer2D", "ScreenLayer", "Widget",
                   "Camera2D"],
         "writes": ["GpuEmitter2D", "assets"]},
        {"name": "gpu_particles_3d",
         "doc": "Steps each GpuEmitter3D's emission for renderers to run.", "priority": 1110,
         "threaded": true, "stage": 46,
         "reads": ["ParticleAttractorSphere3D", "ParticleAttractorBox3D",
                   "ParticleFlowField3D", "ParticleColliderSphere3D",
                   "ParticleColliderBox3D", "ParticleColliderSdf3D",
                   "ParticleColliderHeight3D", "Camera3D", "Model3D", "BlockMap3D",
                   "Terrain3D", "WindSource3D", "csg"],
         "writes": ["GpuEmitter3D", "Transform3D", "assets"]},
        {"name": "video",
         "doc": "Plays each Video and decodes the frame it shows.",
         "priority": 1140},
        {"name": "ai",
         "doc": "Hands each finished reply from a language model to the game as an ai_reply or ai_failed event.",
         "priority": 1150},
        {"name": "audio",
         "doc": "Plays each SoundPlayer, SoundPlayer2D and SoundPlayer3D and each Video's sound, and mixes the tick's sound through the bus layout.",
         "priority": 1200},
        {"name": "subtitles",
         "doc": "Shows the subtitle lines of each playing sound or video with Subtitles on every SubtitleDisplay's Label.",
         "priority": 1210},
        {"name": "prediction",
         "doc": "Sends the server's state of each NetPredict and keeps where each NetRewind is; on a client, shows the predicted entities it doesn't control, interpolated.",
         "priority": 1220}
    ])"));
}

TEST_CASE("play and pause set whether a running game ticks") {
    Engine plain;
    // Sessions with no clock of their own have no play or pause; they use step.
    plain.fails("play", "{}", command::code::kMethodNotFound);
    CHECK(plain.ok("engine.describe").find("scene")->find("playing") == nullptr);

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::register_run_commands(commands);
    command::SessionOptions options;
    options.capture_logs = false;
    command::Session session(components, commands, options);
    CHECK_FALSE(session.playing());
    command::Reply reply = session.call("play", json::Value());
    REQUIRE(reply.ok);
    CHECK(reply.value == parse(R"({"playing": true, "tick": 0})"));
    CHECK(session.playing());
    CHECK(session.call("engine.describe", json::Value())
              .value.find("scene")
              ->find("playing")
              ->as_bool());
    REQUIRE(session.call("step", parse(R"({"ticks": 2})")).ok);
    reply = session.call("pause", json::Value());
    CHECK(reply.value == parse(R"({"playing": false, "tick": 2})"));
    CHECK_FALSE(session.playing());
    // Neither changes the world, so there is nothing to undo.
    CHECK(session.undo_labels() == std::vector<std::string>{"step"});

    command::SessionOptions read_only;
    read_only.capture_logs = false;
    read_only.capabilities = {Capability::Read};
    command::Session observer(components, commands, read_only);
    CHECK(observer.call("play", json::Value()).code == command::code::kPermissionDenied);
}

TEST_CASE("a running game lists displays, changes V-Sync and the frame cap, and reports pacing") {
    auto platform = slash::platform::Platform::create({.headless = true});
    REQUIRE(platform.ok());
    auto loop = slash::platform::Loop::create(platform.value(),
                                              {.tick_hz = 60.0, .max_ticks = 100, .max_fps = 0});
    REQUIRE(loop.ok());
    const auto renderer = slash::render::create_null_device();
    Engine engine;
    command::register_live_commands(
        engine.commands,
        {.platform = &platform.value(), .loop = &loop.value(), .renderer = renderer.get()});

    // Headless runs have no displays.
    // The render scale is project.json's rendering.scaling; see tests/test_render_scale.cpp, and
    // frame generation tests/test_generated_frames.cpp.
    const std::string_view scaling =
        R"("frame_generation": {"enabled": false}, "scaling": {"sharpness": 0.2, "mode": "bilinear", "scale": 1.0})";
    CHECK(engine.ok("display.list") ==
          parse(R"({"displays": [], "max_fps": 0, "vsync": "enabled", )" + std::string(scaling) +
                "}"));
    CHECK(engine.ok("display.set", R"({"vsync": "mailbox", "max_fps": 120})") ==
          parse(R"({"max_fps": 120, "vsync": "mailbox", )" + std::string(scaling) + "}"));
    CHECK(loop.value().max_fps() == 120);
    CHECK(renderer->vsync() == slash::render::VsyncMode::Mailbox);
    CHECK(engine.ok("display.set", R"({"max_fps": 0})") ==
          parse(R"({"max_fps": 0, "vsync": "mailbox", )" + std::string(scaling) + "}"));
    // The params' old names still work.
    CHECK(engine.ok("display.set",
                    R"({"vsync_mode": "enabled", "scaling": {"fsr_sharpness": 0.2}})") ==
          parse(R"({"max_fps": 0, "vsync": "enabled", )" + std::string(scaling) + "}"));
    CHECK(renderer->vsync() == slash::render::VsyncMode::Enabled);
    CHECK(engine.ok("display.set", R"({"vsync": "mailbox", "vsync_mode": "disabled"})")
              .find("vsync")
              ->as_string() == "mailbox");
    command::Reply bad =
        engine.fails("display.set", R"({"max_fps": 1001})", command::code::kInvalidParams);
    CHECK(contains(bad.message, "/max_fps"));
    bad = engine.fails("display.set", R"({"vsync": "adaptiv"})", command::code::kInvalidParams);
    CHECK(contains(bad.message, "/vsync"));
    CHECK(loop.value().max_fps() == 0);
    // Neither changes the world, so there is nothing to undo.
    CHECK(engine.session->undo_labels().empty());

    for (int i = 0; i < 3; ++i) {
        REQUIRE(loop.value().frame(nullptr));
    }
    const json::Value stats = engine.ok("perf.stats");
    CHECK(stats.find("frames")->as_int() == 3);
    CHECK(stats.find("ticks")->as_int() == 3);
    CHECK(stats.find("catch_up_frames")->as_int() == 0);
    CHECK(stats.find("tick_hz")->as_double() == doctest::Approx(60.0));
    CHECK(stats.find("renderer")->as_string() == "null");
    CHECK(stats.find("vsync")->as_string() == "mailbox");
    CHECK(stats.find("frame_ms")->find("avg") != nullptr);
    CHECK(stats.find("fps") != nullptr);
    // With the world's tick and system times, and their params.
    CHECK(stats.find("tick_ms")->find("max") != nullptr);
    CHECK(stats.find("systems")->is_array());
    CHECK(engine.ok("perf.stats", R"({"top": 0})").find("systems")->as_array().empty());
    CHECK(engine.commands.find("perf.stats")->description.starts_with("Frame pacing"));
    // The renderer's textures, with the memory report.
    REQUIRE(renderer->create_texture({.width = 8, .height = 4, .filter = {}, .render_target = true})
                .ok());
    const json::Value memory = *engine.ok("perf.stats", R"({"memory": true})").find("memory");
    CHECK(*memory.find("gpu") == parse(R"({"bytes": 128, "textures": 1})"));
    CHECK(memory.find("parts")->is_array());

    command::SessionOptions read_only;
    read_only.capture_logs = false;
    read_only.capabilities = {Capability::Read};
    command::Session observer(engine.components, engine.commands, read_only);
    CHECK(observer.call("display.list", json::Value()).ok);
    CHECK(observer.call("display.set", parse(R"({"max_fps": 60})")).code ==
          command::code::kPermissionDenied);
}

TEST_CASE("a running game path traces its frames while display.set's path_trace says to") {
    auto platform = slash::platform::Platform::create({.headless = true});
    REQUIRE(platform.ok());
    auto loop = slash::platform::Loop::create(platform.value(), {.tick_hz = 60.0, .max_ticks = 10});
    REQUIRE(loop.ok());
    const auto device = render::create_software_device();
    Engine engine;
    canvas::CanvasRenderer renderer(*device, engine.session->assets());
    std::optional<render::PathTrace3D> path_trace;
    command::register_live_commands(engine.commands, {.platform = &platform.value(),
                                                      .loop = &loop.value(),
                                                      .renderer = device.get(),
                                                      .canvas = &renderer,
                                                      .path_trace = &path_trace});
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "camera", "components": {
            "Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}}}},
        {"command": "entity.create", "params": {"id": "box", "components": {
            "Transform3D": {}, "Model3D": {}, "BoxGeometry": {}, "Surface3D": {}}}},
        {"command": "entity.create", "params": {"id": "sun", "components": {
            "Transform3D": {"rotation": [-0.8, 0.3, 0]}, "SunLight3D": {}}}}]})");
    const render::TextureId target =
        device->create_texture({.width = 16, .height = 16, .render_target = true}).value();
    const auto draw = [&] {
        canvas::CanvasOptions options;
        options.target = target;
        options.path_trace = path_trace;
        REQUIRE(renderer.draw(engine.session->world(), options).ok());
    };

    CHECK(engine.ok("display.list").find("path_trace")->is_null());
    const json::Value set =
        engine.ok("display.set", R"({"path_trace": {"samples": 2, "bounces": 1}})");
    CHECK(*set.find("path_trace") == parse(R"({"samples": 2, "bounces": 1, "path_samples": 0})"));
    REQUIRE(path_trace == render::PathTrace3D{.samples = 2, .bounces = 1});
    // Each frame adds its paths to the still while the world looks the same.
    draw();
    draw();
    CHECK(*engine.ok("display.list").find("path_trace") ==
          parse(R"({"samples": 2, "bounces": 1, "path_samples": 4})"));
    // Fields left out stay as they were; null draws the world live again.
    engine.ok("display.set", R"({"path_trace": {"samples": 3}})");
    CHECK(path_trace == render::PathTrace3D{.samples = 3, .bounces = 1});
    engine.fails("display.set", R"({"path_trace": {"samples": 0}})", command::code::kInvalidParams);
    engine.ok("display.set", R"({"path_trace": null})");
    CHECK_FALSE(path_trace.has_value());
    draw();
    CHECK(renderer.path_samples() == 0);
    device->destroy_texture(target);

    // A game whose frames can't be path traced says so.
    Engine other;
    command::register_live_commands(
        other.commands,
        {.platform = &platform.value(), .loop = &loop.value(), .renderer = device.get()});
    CHECK(other.ok("display.list").find("path_trace") == nullptr);
    const command::Reply refused =
        other.fails("display.set", R"({"path_trace": {}})", command::code::kInvalidArgument);
    CHECK(contains(refused.message, "/path_trace"));
}

TEST_CASE("perf.stats lists tick and system times in any session, the slowest systems first") {
    Engine engine;
    engine.session->world().add_system("slow", [](world::World& /*w*/, double /*seconds*/) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(500);
        while (std::chrono::steady_clock::now() < until) {
        }
    });
    // Before any tick, every time is zero.
    json::Value stats = engine.ok("perf.stats");
    CHECK(stats.find("tick_ms")->find("avg")->as_double() == 0.0);

    engine.ok("step", R"({"ticks": 5})");
    stats = engine.ok("perf.stats");
    const json::Array& systems = stats.find("systems")->as_array();
    CHECK(systems.size() == std::min<std::size_t>(10, engine.session->world().systems().size()));
    for (std::size_t i = 1; i < systems.size(); ++i) {
        CHECK(systems[i].find("avg")->as_double() <= systems[i - 1].find("avg")->as_double());
    }
    // Another system may be slower than "slow" on a loaded machine, so list every system and find
    // it by name rather than expecting it first.
    const std::string all =
        R"({"top": )" + std::to_string(engine.session->world().systems().size()) + "}";
    const json::Value everything = engine.ok("perf.stats", all);
    const json::Array& listed = everything.find("systems")->as_array();
    CHECK(listed.size() == engine.session->world().systems().size());
    const json::Value* slow = nullptr;
    for (const json::Value& system : listed) {
        if (system.find("name")->as_string() == "slow") {
            slow = &system;
        }
    }
    REQUIRE(slow != nullptr);
    CHECK(slow->find("avg")->as_double() >= 0.5);
    CHECK(slow->find("max")->as_double() >= slow->find("avg")->as_double());
    CHECK(slow->find("stage") != nullptr);
    const json::Value& slowest = systems.front();
    CHECK(slowest.find("max")->as_double() >= slowest.find("avg")->as_double());
    CHECK(stats.find("tick_ms")->find("avg")->as_double() >= slowest.find("avg")->as_double());
    // No frame pacing outside a running game.
    CHECK(stats.find("fps") == nullptr);

    CHECK(engine.ok("perf.stats", R"({"top": 1})").find("systems")->as_array().size() == 1);
    CHECK(engine.ok("perf.stats", R"({"top": 0})").find("systems")->as_array().empty());
    const command::Reply bad =
        engine.fails("perf.stats", R"({"top": -1})", command::code::kInvalidParams);
    CHECK(contains(bad.message, "/top"));
}

namespace {

const json::Value* memory_part(const json::Value& stats, std::string_view name) {
    for (const json::Value& part : stats.find("memory")->find("parts")->as_array()) {
        if (part.find("name")->as_string() == name) {
            return &part;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("perf.stats reports what each part of the engine holds in memory") {
    const std::string root = "command_memory_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/data").ok());
    REQUIRE(slash::platform::write_file(root + "/data/tuning.json",
                                        R"({"speed": 3, "names": ["a", "b"]})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    // Only when asked.
    CHECK(engine.ok("perf.stats").find("memory") == nullptr);

    auto tuning = engine.session->assets().load<json::Value>("data/tuning.json");
    REQUIRE(tuning.ok());
    engine.ok("entity.create", R"({"id": "box", "components": {
        "Transform2D": {}, "RigidBody2D": {}, "Collider2D": {}}})");
    engine.ok("entity.create", R"({"id": "sparkler", "components": {
        "Transform2D": {}, "Emitter2D": {"amount": 10}}})");
    engine.ok("step", R"({"ticks": 10})");

    const json::Value stats = engine.ok("perf.stats", R"({"memory": true})");
    const json::Value& memory = *stats.find("memory");
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
    CHECK(memory.find("process")->find("resident")->as_int() > 0);
#endif
    CHECK(memory.find("process")->find("peak")->as_int() >=
          memory.find("process")->find("resident")->as_int());
    // Every part the session's modules add, the largest first.
    const json::Array& parts = memory.find("parts")->as_array();
    for (const std::string_view name : {"world", "components", "assets", "physics2d", "audio",
                                        "cpu_particles_2d", "gpu_particles_2d", "text"}) {
        CHECK_MESSAGE(memory_part(stats, name) != nullptr, name);
    }
    for (std::size_t i = 1; i < parts.size(); ++i) {
        CHECK(parts[i].find("bytes")->as_int() <= parts[i - 1].find("bytes")->as_int());
    }
    CHECK(*memory_part(stats, "world")->find("counts")->find("entities") == json::Value(2));
    const json::Value* components = memory_part(stats, "components");
    CHECK(components->find("counts")->find("components")->as_int() >= 5);
    std::int64_t items = 0;
    for (const json::Value& item : components->find("items")->as_array()) {
        CHECK(item.find("bytes")->as_int() > 0);
        items += item.find("count")->as_int();
    }
    CHECK(items >= 5);
    CHECK(*memory_part(stats, "physics2d")->find("counts") ==
          parse(R"({"bodies": 1, "contacts": 0, "joints": 0, "shapes": 1})"));
    CHECK(memory_part(stats, "physics2d")->find("bytes")->as_int() > 0);
    const json::Value* particles = memory_part(stats, "cpu_particles_2d");
    CHECK(*particles->find("counts")->find("emitters") == json::Value(1));
    CHECK(particles->find("counts")->find("slots")->as_int() == 10);
    // Sessions keep ten seconds of each bus for audio.capture.
    const std::int64_t mix_rate = engine.ok("audio.state").find("mix_rate")->as_int();
    const json::Value& history = memory_part(stats, "audio")->find("items")->as_array().front();
    CHECK(history.find("name")->as_string() == "history Master");
    CHECK(history.find("count")->as_int() == 10 * mix_rate);
    CHECK(history.find("bytes")->as_int() == 10 * mix_rate * 8);
    const json::Value* assets = memory_part(stats, "assets");
    CHECK(*assets->find("counts") == parse(R"({"assets": 1})"));
    CHECK(assets->find("items")->as_array().front().find("name")->as_string() == "json");
    CHECK(assets->find("bytes")->as_int() > 0);
    // No GPU outside a running game.
    CHECK(memory.find("gpu") == nullptr);

    // top limits each part's items, as it does the systems.
    const json::Value one = engine.ok("perf.stats", R"({"memory": true, "top": 1})");
    CHECK(memory_part(one, "components")->find("items")->as_array().size() == 1);
    const json::Value none = engine.ok("perf.stats", R"({"memory": true, "top": 0})");
    CHECK(memory_part(none, "components")->find("items") == nullptr);
    CHECK(memory_part(none, "components")->find("bytes")->as_int() ==
          components->find("bytes")->as_int());
    const command::Reply bad =
        engine.fails("perf.stats", R"({"memory": 1})", command::code::kInvalidParams);
    CHECK(contains(bad.message, "/memory"));

    // asset.list says what each loaded asset holds.
    const json::Value listed = engine.ok("asset.list");
    CHECK(listed.find("assets")->as_array().front().find("bytes")->as_int() ==
          assets->find("bytes")->as_int());
}

TEST_CASE("schema.get returns scene, component and command schemas") {
    Engine engine;
    CHECK(engine.ok("schema.get", R"({"kind": "prefab"})").find("title")->as_string() ==
          "SlashEngine prefab");
    CHECK(engine.ok("schema.get", R"({"kind": "scene"})").find("title")->as_string() ==
          "SlashEngine scene");
    CHECK(engine.ok("schema.get", R"({"kind": "storyboard"})").find("title")->as_string() ==
          "SlashEngine storyboard file");
    CHECK(engine.ok("schema.get", R"({"kind": "frames"})").find("title")->as_string() ==
          "SlashEngine sprite frames");
    // An old kind names the same schema.
    CHECK(engine.ok("schema.get", R"({"kind": "process_material"})") ==
          engine.ok("schema.get", R"({"kind": "particles"})"));
    CHECK(engine.ok("schema.get", R"({"kind": "material"})").find("title")->as_string() ==
          "SlashEngine material");
    CHECK(engine.ok("schema.get", R"({"kind": "animation"})").find("title")->as_string() ==
          "SlashEngine animation library");
    CHECK(engine.ok("schema.get", R"({"kind": "theme"})").find("title")->as_string() ==
          "SlashEngine theme");

    const json::Value health =
        engine.ok("schema.get", R"({"kind": "component", "name": "Health"})");
    CHECK(json::validate(parse(R"({"current": 5})"), health).empty());
    CHECK_FALSE(json::validate(parse(R"({"current": -5})"), health).empty());

    const json::Value step = engine.ok("schema.get", R"({"kind": "command", "name": "step"})");
    CHECK(step.find("properties")->find("ticks") != nullptr);

    engine.fails("schema.get", R"({"kind": "component"})", command::code::kInvalidParams);
    const auto reply = engine.fails("schema.get", R"({"kind": "command", "name": "stpe"})",
                                    command::code::kNotFound);
    CHECK(contains(reply.message, "did you mean \"step\""));
}

TEST_CASE("material.eval returns the colors a material draws, for a file or a sprite") {
    const std::string root = "material_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    render::Image red;
    red.width = 1;
    red.height = 1;
    red.pixels = {255, 0, 0, 255};
    REQUIRE(slash::platform::write_file(root + "/red.png", render::encode_png(red).value()).ok());
    REQUIRE(slash::platform::write_file(root + "/flash.material.json", R"({
      "color": {"op": "vec4", "args": [
        {"op": "mix", "args": ["base.rgb", "flash_color.rgb", "flash"]}, "base.a"]},
      "format": 1,
      "nodes": {
        "base": {"op": "mul", "args": [{"op": "texture", "args": ["texture", "uv"]}, "color"]}
      },
      "params": {
        "flash": {"type": "float", "value": 0, "min": 0, "max": 1},
        "flash_color": {"type": "color", "value": [1, 1, 1, 1]}
      }
    })")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "hero", "components": {"Transform2D": {},
        "Sprite2D": {"texture": "red.png", "material": "flash.material.json",
                     "material_params": {"flash": 0.5}, "modulate": [1, 1, 1, 0.5]}}})");
    engine.ok("entity.create", R"({"id": "plain", "components": {"Transform2D": {},
        "Sprite2D": {"texture": "red.png"}}})");
    engine.ok("entity.create", R"({"id": "empty", "components": {"Transform2D": {}}})");

    // A sprite: its texture, params and modulate.
    CHECK(engine.ok("material.eval", R"({"id": "hero", "uv": [[0.5, 0.5]]})") ==
          parse(R"({"colors": [[1, 0.5, 0.5, 0.5]]})"));
    // Params given here win over the sprite's.
    CHECK(engine.ok("material.eval", R"({"id": "hero", "uv": [[0.5, 0.5]],
                                         "params": {"flash": 1}, "color": [1, 1, 1, 1]})") ==
          parse(R"({"colors": [[1, 1, 1, 1]]})"));
    // A sprite with no material draws its texture times its modulate.
    CHECK(engine.ok("material.eval", R"({"id": "plain", "uv": [[0, 0], [1, 1]]})") ==
          parse(R"({"colors": [[1, 0, 0, 1], [1, 0, 0, 1]]})"));
    // A file on its own samples white, unless given a texture.
    CHECK(engine.ok("material.eval", R"({"path": "flash.material.json", "uv": [[0.5, 0.5]],
                                         "params": {"flash": 0.25,
                                                    "flash_color": [0, 0, 0]}})") ==
          parse(R"({"colors": [[0.75, 0.75, 0.75, 1]]})"));
    CHECK(engine.ok("material.eval", R"({"path": "flash.material.json", "uv": [[0.5, 0.5]],
                                         "texture": "red.png"})") ==
          parse(R"({"colors": [[1, 0, 0, 1]]})"));

    auto reply =
        engine.fails("material.eval", R"({"uv": [[0, 0]]})", command::code::kInvalidParams);
    CHECK(contains(reply.message, "give id"));
    engine.fails("material.eval", R"({"id": "hero", "path": "flash.material.json",
                                      "uv": [[0, 0]]})",
                 command::code::kInvalidParams);
    reply = engine.fails("material.eval", R"({"id": "hero", "uv": [[0, 0]],
                                              "params": {"flsh": 1}})",
                         command::code::kInvalidArgument);
    CHECK(reply.message ==
          "/params/flsh: the material has no param \"flsh\"; did you mean \"flash\"?");
    CHECK(reply.data.find("path")->as_string() == "/params/flsh");
    engine.ok("component.set", R"({"id": "plain", "components": {"Sprite2D": {
        "material": "flash.material.json", "material_params": {"flash": 3}}}})");
    reply = engine.fails("material.eval", R"({"id": "plain", "uv": [[0, 0]]})",
                         command::code::kInvalidArgument);
    CHECK(reply.message ==
          "/id: material_params/flash: 3 is outside the param's range, from 0 to 1");
    reply = engine.fails("material.eval", R"({"id": "empty", "uv": [[0, 0]]})",
                         command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"empty\" has no Sprite2D");
    reply = engine.fails("material.eval", R"({"id": "hreo", "uv": [[0, 0]]})",
                         command::code::kNotFound);
    CHECK(contains(reply.message, "did you mean \"hero\""));
    reply = engine.fails("material.eval", R"({"path": "gone.material.json", "uv": [[0, 0]]})",
                         command::code::kNotFound);
    CHECK(reply.data.find("path")->as_string() == "/path");
    reply = engine.fails("material.eval", R"({"path": "flash.material.json", "uv": [[0, 0]],
                                              "texture": "gone.png"})",
                         command::code::kNotFound);
    CHECK(contains(reply.message, "gone.png"));
    engine.fails("material.eval", R"({"path": "flash.material.json", "uv": []})",
                 command::code::kInvalidParams);
    std::filesystem::remove_all(root);
}

TEST_CASE("model.inspect returns a model's meshes, materials, images and parts") {
    const std::string root = "model_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/models").ok());
    render::Image red;
    red.width = 1;
    red.height = 1;
    red.pixels = {255, 0, 0, 255};
    REQUIRE(slash::platform::write_file(root + "/models/paint.png", render::encode_png(red).value())
                .ok());
    slash::test::Gltf model = slash::test::quad(0);
    model.document["images"] = parse(R"([{"uri": "paint.png"}])");
    model.document["textures"] = parse(R"([{"source": 0}])");
    model.document["materials"] = parse(R"([{"name": "Paint", "doubleSided": true,
        "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "metallicFactor": 0}}])");
    REQUIRE(slash::platform::write_file(root + "/models/sign.gltf", model.gltf()).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    // Only the material's fields that differ from Surface3D's defaults.
    const json::Value expected = parse(R"({
        "bounds": {"max": [1, 1, 0], "min": [-1, -1, 0]},
        "images": [{"path": "models/paint.png"}],
        "materials": [{"name": "Paint", "standard": {"cull_mode": "disabled"},
                       "textures": {"albedo": 0}}],
        "meshes": [{"materials": [0], "name": "Quad", "triangles": 2, "vertices": 4}],
        "parts": [{"mesh": 0, "node": "Quad"}]})");
    CHECK(engine.ok("model.inspect", R"({"path": "models/sign.gltf"})") == expected);
    engine.ok("entity.create", R"({"id": "sign", "components": {"Transform3D": {},
        "Model3D": {"mesh": "models/sign.gltf"}}})");
    CHECK(engine.ok("model.inspect", R"({"id": "sign"})") == expected);
    // The same sign as an OBJ file, its material in a library beside it.
    REQUIRE(slash::platform::write_file(root + "/models/sign.mtl",
                                        "newmtl Paint\nKd 1 1 1\nmap_Kd paint.png\n")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/models/sign.obj",
                                        "mtllib sign.mtl\no Quad\nv -1 -1 0\nv 1 -1 0\n"
                                        "v 1 1 0\nv -1 1 0\nvt 0 0\nvt 1 0\nvt 1 1\n"
                                        "vt 0 1\nusemtl Paint\nf 1/1 2/2 3/3 4/4\n")
                .ok());
    CHECK(engine.ok("model.inspect", R"({"path": "models/sign.obj"})") == parse(R"({
        "bounds": {"max": [1, 1, 0], "min": [-1, -1, 0]},
        "images": [{"path": "models/paint.png"}],
        "materials": [{"name": "Paint", "standard": {}, "textures": {"albedo": 0}}],
        "meshes": [{"materials": [0], "name": "Quad", "triangles": 2, "vertices": 4}],
        "parts": [{"mesh": 0, "node": "Quad"}]})"));
    // And as an FBX file, whose materials always show vertex colors, as the importer makes
    // them.
    slash::test::Fbx fbx;
    fbx.geometry(10, "Quad", {-1.0, -1.0, 0.0, 1.0, -1.0, 0.0, 1.0, 1.0, 0.0, -1.0, 1.0, 0.0},
                 {0, 1, 2, -4}, {}, {0.0, 0.0, 1.0, 0.0, 1.0, 1.0, 0.0, 1.0}, {}, {0});
    fbx.model(20, "Quad");
    fbx.material(30, "Paint");
    fbx.texture(40, "Paint", "C:/art/paint.png", "paint.png");
    fbx.connect(20, 0);
    fbx.connect(10, 20);
    fbx.connect(30, 20);
    fbx.connect(40, 30, "DiffuseColor");
    REQUIRE(slash::platform::write_file(root + "/models/sign.fbx", fbx.binary()).ok());
    CHECK(engine.ok("model.inspect", R"({"path": "models/sign.fbx"})") == parse(R"({
        "bounds": {"max": [1, 1, 0], "min": [-1, -1, 0]},
        "images": [{"path": "models/paint.png"}],
        "materials": [{"name": "Paint", "standard": {"vertex_color_use_as_albedo": true},
                       "textures": {"albedo": 0}}],
        "meshes": [{"materials": [0], "name": "Quad", "triangles": 2, "vertices": 4}],
        "parts": [{"mesh": 0, "node": "Quad"}]})"));

    // brief: a few numbers and names. The quad's empty child node is an attachment point,
    // placed in the model's space.
    slash::test::Gltf marked = slash::test::quad(0);
    marked.document["materials"] = parse(R"([{"name": "Paint"}])");
    marked.document["nodes"] = parse(R"([
        {"name": "Quad", "mesh": 0, "translation": [0, 1, 0], "children": [1]},
        {"name": "Hook", "translation": [0.5, 1, 0], "rotation": [0, 0.7071068, 0, 0.7071068]}])");
    REQUIRE(slash::platform::write_file(root + "/models/marked.gltf", marked.gltf()).ok());
    CHECK(engine.ok("model.inspect", R"({"path": "models/marked.gltf", "brief": true})") ==
          parse(R"({"size": [2, 2, 0], "pivot": [0.5, 0, 0.5], "triangles": 2,
                    "materials": ["Paint"],
                    "parts": [{"name": "Quad", "center": [0, 1, 0], "size": [2, 2, 0],
                               "materials": ["Paint"], "triangles": 2}],
                    "points": [{"name": "Hook", "part": "Quad", "position": [0.5, 2, 0],
                                "rotation": [0, 1.5708, 0]}]})"));

    auto reply = engine.fails("model.inspect", "{}", command::code::kInvalidParams);
    CHECK(contains(reply.message, "give id"));
    reply = engine.fails("model.inspect", R"({"path": "models/sign.dae"})",
                         command::code::kInvalidParams);
    CHECK(contains(reply.message, "isn't a model"));
    engine.ok("entity.create", R"({"id": "box", "components": {"Transform3D": {},
        "Model3D": {}, "BoxGeometry": {}}})");
    reply = engine.fails("model.inspect", R"({"id": "box"})", command::code::kInvalidParams);
    CHECK(contains(reply.message, "draws no model"));
    reply = engine.call("model.inspect", R"({"path": "models/gone.glb"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(contains(reply.message, "could not be read"));
    std::filesystem::remove_all(root);
}

TEST_CASE("a recipe made of other model files reloads when one of them changes") {
    const std::string root = "model_parts_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/props").ok());
    const auto door = [&](std::string_view width) {
        REQUIRE(slash::platform::write_file(
                    root + "/props/door.model.json",
                    R"({"format": 1, "parts": [{"name": "board", "shape": "box", "size": [)" +
                        std::string(width) + R"(, 1, 0.1]}]})")
                    .ok());
    };
    door("1");
    REQUIRE(slash::platform::write_file(root + "/props/shed.model.json",
                                        R"({"format": 1, "parts": [
            {"name": "walls", "shape": "box", "size": [2, 2, 2], "position": [0, 1, 0]},
            {"model": "props/door.model.json", "position": [0, 0.5, 1.05]}]})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "shed", "components": {"Transform3D": {},
        "Model3D": {"mesh": "props/shed.model.json"}}})");
    const auto size = [&] {
        return json::write(
            *engine.ok("model.inspect", R"({"id": "shed", "brief": true})").find("size"));
    };
    CHECK(size() == "[2, 2, 2.1]");
    // Widened past the walls, the door widens the shed the next command.
    door("3.5");
    CHECK(size() == "[3.5, 2, 2.1]");
    std::filesystem::remove_all(root);
}

TEST_CASE("solid.get returns the mesh a CSG root makes") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "door", "components": {
            "Transform3D": {}, "SolidBox3D": {"size": [1, 1, 4], "operation": "subtraction"}}}},
        {"command": "entity.create", "params": {"id": "wall", "components": {
            "Transform3D": {"position": [5, 0, 0], "children": ["door"]},
            "SolidBox3D": {"size": [2, 2, 2]},
            "Surface3D": {"albedo_color": [1, 0, 0, 1]}}}}]})");
    const json::Value wall = engine.ok("solid.get", R"({"id": "wall"})");
    CHECK(engine.ok("csg.get", R"({"id": "wall"})") == wall); // its old name
    // In the root's space, with the hole cut through it.
    CHECK(*wall.find("aabb") == parse(R"({"max": [1, 1, 1], "min": [-1, -1, -1]})"));
    CHECK(*wall.find("volume") == parse("6"));
    const json::Array& surfaces = wall.find("surfaces")->as_array();
    REQUIRE(surfaces.size() == 2);
    CHECK(*surfaces[0].find("material") == parse(R"({"albedo_color": [1, 0, 0, 1]})"));
    CHECK(surfaces[1].find("material") == nullptr); // the door's faces: the default material
    const std::int64_t triangles = wall.find("triangles")->as_int();
    CHECK(triangles ==
          surfaces[0].find("triangles")->as_int() + surfaces[1].find("triangles")->as_int());
    CHECK(triangles > 12);
    CHECK(wall.find("problems") == nullptr);

    auto reply = engine.fails("solid.get", R"({"id": "door"})", command::code::kInvalidParams);
    CHECK(contains(reply.message, "ask for \"wall\""));
    engine.ok("entity.create", R"({"id": "lamp", "components": {"Transform3D": {}}})");
    reply = engine.fails("solid.get", R"({"id": "lamp"})", command::code::kInvalidParams);
    CHECK(contains(reply.message, "has no CSG shape"));

    // A shape that leaves nothing says so.
    engine.ok("component.set",
              R"({"id": "door", "components": {"SolidBox3D": {"size": [3, 3, 3]}}})");
    const json::Value empty = engine.ok("solid.get", R"({"id": "wall"})");
    CHECK(*empty.find("triangles") == parse("0"));
    REQUIRE(empty.find("problems") != nullptr);
    CHECK(contains(json::write(*empty.find("problems")), "makes an empty shape"));
}

TEST_CASE("path.get samples a Spline2D's or Spline3D's curve and finds its nearest point") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "road", "components": {
            "Transform2D": {"position": [100, 0]},
            "Spline2D": {"points": [{"position": [0, 0]}, {"position": [0, 50]}]}}}},
        {"command": "entity.create", "params": {"id": "rail", "components": {
            "Transform3D": {"position": [0, 1, 0]},
            "Spline3D": {"points": [{"position": [0, 0, 0]}, {"position": [0, 0, -10], "tilt": 1}]}}}}
    ]})");
    CHECK(engine.ok("path.get", R"({"id": "road", "ratios": [0.5], "closest_to": [130, 20]})") ==
          parse(R"({"points": 2, "baked_points": 15, "length": 50,
                    "samples": [{"offset": 25, "position": [0, 25], "rotation": 1.5708}],
                    "closest": {"offset": 20, "position": [0, 20]}})"));
    // In the world's space with global; offsets past the end stay on the curve.
    CHECK(engine.ok("path.get", R"({"id": "road", "offsets": [80], "closest_to": [130, 20],
                                    "global": true})") ==
          parse(R"({"points": 2, "baked_points": 15, "length": 50,
                    "samples": [{"offset": 50, "position": [100, 50], "rotation": 1.5708}],
                    "closest": {"offset": 20, "position": [100, 20]}})"));
    const json::Value rail =
        engine.ok("path.get", R"({"id": "rail", "offsets": [10], "global": true})");
    CHECK(*rail.find("length") == parse("10"));
    const json::Value& end = rail.find("samples")->as_array()[0];
    CHECK(*end.find("position") == parse("[0, 1, -10]"));
    CHECK(*end.find("tilt") == parse("1"));
    CHECK(*end.find("rotation") == parse("[0, 0, -1]"));
    CHECK(*end.find("up") == parse("[0.8415, 0.5403, 0]"));

    auto reply = engine.fails("path.get", R"({"id": "rail", "closest_to": [1, 2]})",
                              command::code::kInvalidParams);
    CHECK(reply.message == "/closest_to: a Spline3D's points are [x, y, z]");
    engine.ok("entity.create", R"({"id": "post", "components": {"Transform3D": {}}})");
    reply = engine.fails("path.get", R"({"id": "post"})", command::code::kInvalidParams);
    CHECK(contains(reply.message, "has no Spline2D or Spline3D"));
}

TEST_CASE("entity.place stands entities on what is below, apart and along a path") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "floor", "components": {
            "Transform3D": {"position": [0, -0.5, 0]}, "StaticBody3D": {},
            "Collider3D": {"shape": "box", "size": [10, 1, 10]}}}},
        {"command": "entity.create", "params": {"id": "step", "components": {
            "Transform3D": {"position": [-3, 0.5, 0]}, "Model3D": {},
            "BoxGeometry": {"size": [2, 1, 2]}}}},
        {"command": "entity.create", "params": {"id": "crate", "components": {
            "Transform3D": {}, "Model3D": {}, "BoxGeometry": {}}}},
        {"command": "entity.create", "params": {"id": "barrel", "components": {
            "Transform3D": {"position": [0, -9, 0]}, "Model3D": {}, "BoxGeometry": {}}}},
        {"command": "entity.create", "params": {"id": "cart", "components": {
            "Transform3D": {"position": [0, 0, 3], "rotation": [0, 1.5708, 0],
                            "children": ["crate"]}}}}]})");
    const auto position = [&](std::string_view id) {
        const json::Value got = engine.ok("entity.get", "{\"id\": \"" + std::string(id) + "\"}");
        const json::Array& at =
            got.find("components")->find("Transform3D")->find("position")->as_array();
        return std::array<double, 3>{at[0].as_double(), at[1].as_double(), at[2].as_double()};
    };

    // Onto the static body's top, a meter below the bottom of its box or more; the crate's
    // position is kept in the turned cart's space.
    CHECK(engine.ok("entity.place", R"({"entities": [{"id": "crate", "at": [2, 5, 0]}]})") ==
          parse(R"({"placed": [{"id": "crate", "on": "floor", "position": [2, 0.5, 0]}]})"));
    const auto crate = position("crate");
    CHECK(crate[0] == doctest::Approx(3.0).epsilon(1.0e-4));
    CHECK(crate[1] == doctest::Approx(0.5));
    CHECK(crate[2] == doctest::Approx(2.0).epsilon(1.0e-4));

    // A mesh is stood on too, and a second box asked to go partly where the crate is moves aside
    // to the nearest spot where it only touches, half a box a ring. (Asked to go right under the
    // crate's middle, the crate's bottom and the floor's top would tie.) Asked to go higher, it
    // would stand on the crate.
    CHECK(engine.ok("entity.place", R"({"entities": [{"id": "barrel", "at": [-3, 2, 0]}]})") ==
          parse(R"({"placed": [{"id": "barrel", "on": "step", "position": [-3, 1.5, 0]}]})"));
    CHECK(engine.ok("entity.place", R"({"entities": [{"id": "barrel", "at": [2.6, 0, 0]}]})") ==
          parse(R"({"placed": [{"id": "barrel", "moved": 0.5, "on": "floor",
                                "position": [3.1, 0.5, 0]}]})"));
    // Allowed to overlap, and kept at its height without the ground.
    CHECK(engine.ok("entity.place", R"({"entities": [{"id": "barrel", "at": [2, 3, 0]}],
                                       "ground": false, "apart": false})") ==
          parse(R"({"placed": [{"id": "barrel", "position": [2, 3, 0]}]})"));
    // Only on what on names: the step is in the way instead.
    CHECK(engine.ok("entity.place", R"({"entities": [{"id": "barrel", "at": [-3, 3, 0]}],
                                       "on": ["floor"]})") ==
          parse(R"({"placed": [{"id": "barrel", "moved": 1.5, "on": "floor",
                                "position": [-1.5, 0.5, 0]}]})"));

    // Along a path, spread from end to end, turned to face along it.
    engine.ok("entity.create", R"({"id": "fence", "components": {"Transform3D": {},
        "Spline3D": {"points": [{"position": [4, 0, 4]}, {"position": [-4, 0, 4]}]}}})");
    CHECK(engine.ok("entity.place", R"({"entities": ["barrel", "crate"],
                                       "along": {"path": "fence", "rotate": true}})") ==
          parse(R"({"placed": [
              {"id": "barrel", "on": "floor", "position": [4, 0.5, 4], "rotation": [0, 1.5708, 0]},
              {"id": "crate", "on": "floor", "position": [-4, 0.5, 4],
               "rotation": [0, 0, 0]}]})"));
    // Past the end with spacing: left where it was and reported. Nothing below: reported.
    const json::Value past =
        engine.ok("entity.place",
                  R"({"entities": ["barrel", "crate"], "along": {"path": "fence", "spacing": 9}})");
    CHECK(contains(json::write(past), "past the end of the path"));
    const json::Value air =
        engine.ok("entity.place", R"({"entities": [{"id": "barrel", "at": [40, 0, 0]}]})");
    CHECK(contains(json::write(air), "nothing is below it to stand on"));
    engine.ok("undo");
    CHECK(position("barrel")[0] == doctest::Approx(4.0));

    auto reply =
        engine.fails("entity.place", R"({"entities": ["crat"]})", command::code::kNotFound);
    CHECK(reply.message == "/entities/0: no entity has the id \"crat\"; did you mean \"crate\"?");
    reply = engine.fails("entity.place", R"({"entities": ["cart", "crate"]})",
                         command::code::kInvalidParams);
    CHECK(contains(reply.message, "\"crate\" is under \"cart\", which moves it"));
    reply = engine.fails("entity.place", R"({"entities": ["crate", "crate"]})",
                         command::code::kInvalidParams);
    CHECK(contains(reply.message, "listed twice"));
    reply = engine.fails("entity.place", R"({"entities": ["crate"], "along": {"path": "floor"}})",
                         command::code::kInvalidParams);
    CHECK(reply.message == "/along/path: \"floor\" has no Spline3D");
    reply = engine.fails(
        "entity.place",
        R"({"entities": [{"id": "crate", "at": [0, 0, 0]}], "along": {"path": "fence"}})",
        command::code::kInvalidParams);
    CHECK(contains(reply.message, "/entities/0/at: along places it"));
    engine.ok("entity.create", R"({"id": "note", "components": {}})");
    reply =
        engine.fails("entity.place", R"({"entities": ["note"]})", command::code::kInvalidParams);
    CHECK(contains(reply.message, "has no Transform3D"));
}

TEST_CASE("gridmap commands set and read a BlockMap3D's cells, and rays name the cell they hit") {
    const std::string root = "gridmap_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/blocks.blocks.json", R"({"format": 1,
        "items": {
          "block": {"primitive": {"BoxGeometry": {"size": [2, 2, 2]}},
                    "shapes": [{"shape": "box", "size": [2, 2, 2]}]},
          "ramp": {"primitive": {"PrismGeometry": {"size": [2, 2, 2]}}}}})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "grid", "components": {"Transform3D": {
        "position": [0, -2, 0]}, "BlockMap3D": {"mesh_library": "blocks.blocks.json"}}})");
    engine.ok("entity.create", R"({"id": "empty", "components": {"Transform3D": {}}})");

    // blockmap.set fills cells or a box with one item, turned or not, or erases them.
    CHECK(engine.ok("blockmap.set", R"({"id": "grid", "box": [-1, 0, 0, 3, 1, 2],
                                       "item": "block"})") ==
          parse(R"({"id": "grid", "changed": 6})"));
    CHECK(engine.ok("blockmap.set", R"({"id": "grid", "cells": [[0, 1, 0]], "item": "ramp",
                                       "orientation": 16})") ==
          parse(R"({"id": "grid", "changed": 1})"));
    CHECK(engine.ok("blockmap.set", R"({"id": "grid", "cells": [[1, 0, 1], [5, 5, 5]],
                                       "item": null})") ==
          parse(R"({"id": "grid", "changed": 1})"));
    CHECK(engine.ok("blockmap.get", R"({"id": "grid"})") ==
          parse(R"({"cells": 6, "legend": {"b": "block", "r": "ramp:16"},
                    "floors": [{"y": 0, "origin": [-1, 0], "rows": ["bbb", "bb"]},
                               {"y": 1, "origin": [0, 0], "rows": ["r"]}],
                    "items": ["block", "ramp"]})"));
    // Given cells' items and centers, and the cells points are in, in the world's space.
    CHECK(engine.ok("blockmap.get", R"({"id": "grid", "cells": [[0, 1, 0], [9, 0, 0]],
                                       "points": [[-1.5, -1, 3]], "global": true})") ==
          parse(R"({"cells": [{"cell": [0, 1, 0], "item": "ramp", "orientation": 16,
                               "center": [1, 1, 1]},
                              {"cell": [9, 0, 0], "item": null, "center": [19, -1, 1]}],
                    "points": [{"cell": [-1, 0, 1], "item": "block"}]})"));
    // Rays report the cell and its item.
    const json::Value hit =
        engine.ok("physics.raycast", R"({"from": [3, 9, 1], "to": [3, -9, 1]})");
    CHECK(*hit.find("hit")->find("id") == parse(R"("grid")"));
    CHECK(*hit.find("hit")->find("cell") == parse("[1, 0, 0]"));
    CHECK(*hit.find("hit")->find("item") == parse(R"("block")"));
    CHECK(*hit.find("hit")->find("point") == parse("[3, 0, 1]"));

    // Each edit is one undo step, and a dry run changes nothing.
    engine.ok("undo");
    CHECK(*engine.ok("blockmap.get", R"({"id": "grid"})").find("cells") == parse("7"));
    engine.ok("blockmap.set", R"({"id": "grid", "box": [-1, 0, 0, 3, 2, 2], "item": null,
                                 "dry_run": true})");
    CHECK(*engine.ok("blockmap.get", R"({"id": "grid"})").find("cells") == parse("7"));
    CHECK(engine.ok("schema.get", R"({"kind": "meshlib"})").find("$defs") != nullptr);

    auto reply = engine.fails("blockmap.set", R"({"id": "empty", "cells": [[0, 0, 0]],
                                                 "item": null})",
                              command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"empty\" has no BlockMap3D");
    reply = engine.fails("blockmap.set", R"({"id": "grid", "cells": [[0, 0, 0]], "item": "blok"})",
                         command::code::kNotFound);
    CHECK(reply.message == "/item: the mesh library has no item \"blok\"; did you mean \"block\"?");
    reply = engine.fails("blockmap.set", R"({"id": "grid", "item": "block"})",
                         command::code::kInvalidParams);
    CHECK(contains(reply.message, "give cells"));
    reply = engine.fails("blockmap.set", R"({"id": "grid", "box": [0, 0, 0, 100, 10, 100],
                                            "item": null})",
                         command::code::kInvalidParams);
    CHECK(reply.message == "/box: covers 100000 cells; the most is 65536");
    engine.fails("blockmap.set", R"({"id": "grid", "cells": [[0, 0, 0]], "item": "block",
                                    "orientation": 24})",
                 command::code::kInvalidParams);
    engine.ok("component.set", R"({"id": "grid", "components": {"BlockMap3D": {
        "mesh_library": "", "floors": [{"rows": ["q"]}]}}})");
    reply = engine.fails("blockmap.get", R"({"id": "grid"})", command::code::kInvalidArgument);
    CHECK(reply.message ==
          "/id: \"grid\"'s BlockMap3D/floors/0/rows/0: column 0: \"q\" is not in the legend");
    engine.ok("component.set",
              R"({"id": "grid", "components": {"BlockMap3D": {"legend": {}, "floors": []}}})");
    reply = engine.fails("blockmap.set", R"({"id": "grid", "cells": [[0, 0, 0]], "item": "block"})",
                         command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"grid\"'s BlockMap3D has no blocks file to place items from");
    std::filesystem::remove_all(root);
}

TEST_CASE("terrain commands make, paint and read an Terrain3D's maps") {
    const std::string root = "terrain_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "land", "components": {
        "Transform3D": {"position": [100, 0, 0]},
        "Terrain3D": {"heightmap": "terrain/land.height.png", "resolution": 65,
                     "height_range": [0, 10], "splatmap": "terrain/land.splat.png",
                     "colormap": "terrain/land.color.png", "map_scale": [2, 1, 2],
                     "textures": [{}, {}]}}})");
    engine.ok("entity.create", R"({"id": "rock", "components": {"Transform3D": {}}})");
    const auto file = [&](const std::string& path) {
        auto text = slash::platform::read_file(root + "/" + path);
        return text.ok() ? text.value() : std::string();
    };
    const auto height_at = [&](std::string_view point) {
        const json::Value got =
            engine.ok("terrain.get", R"({"id": "land", "points": [)" + std::string(point) + "]}");
        return got.find("points")->as_array()[0].find("position")->as_array()[1].as_double();
    };
    const auto height_range = [&] {
        return *engine.ok("entity.get", R"({"id": "land", "components": ["Terrain3D"]})")
                    .find("components")
                    ->find("Terrain3D")
                    ->find("height_range");
    };

    // Maps that don't exist yet read as flat ground at the bottom of height_range.
    CHECK(engine.ok("terrain.get", R"({"id": "land"})") ==
          parse(R"({"resolution": 65, "aabb": {"min": [0, 0, 0], "max": [128, 0, 128]}})"));
    // Slope limits keep paint off ground flatter or steeper than they allow.
    CHECK(engine.ok("terrain.brush", R"({"id": "land", "mode": "splat", "points": [[64, 64]],
                                         "texture": 1, "slope": [45, 90]})") ==
          parse(R"({"id": "land", "changed": 0, "unchanged": true})"));

    // terrain.generate writes the heightmap, widening height_range to whole meters that hold
    // the heights.
    CHECK(engine.ok("terrain.generate", R"({"id": "land", "seed": 7, "base_height": -2,
                                            "height_range": 30, "scale": 20})") ==
          parse(R"({"id": "land", "files": ["terrain/land.height.png"],
                    "heights": [3.4562, 22.341], "height_range": [0, 23]})"));
    CHECK(height_range() == parse("[0.0, 23.0]"));
    CHECK(std::filesystem::exists(root + "/terrain/land.height.png"));
    CHECK(engine.ok("terrain.get", R"({"id": "land"})") == parse(R"({"resolution": 65,
                    "aabb": {"min": [0, 3.4562, 0], "max": [128, 22.3409, 128]}})"));

    // Points read the ground's height, normal and texture weights there, those off the map at
    // its edge; with global, in the world's space.
    CHECK(engine.ok("terrain.get", R"({"id": "land", "points": [[20, 20], [-4, 300]]})") ==
          parse(R"({"points": [
              {"position": [20, 12.3207, 20], "normal": [-0.4988, 0.2985, 0.8137],
               "splat": [1, 0, 0, 0]},
              {"position": [0, 9.0182, 128], "normal": [-0.1808, 0.4769, 0.8601],
               "splat": [1, 0, 0, 0], "outside": true}]})"));
    CHECK(engine.ok("terrain.get", R"({"id": "land", "points": [[120, 20]], "global": true})") ==
          parse(R"({"points": [{"position": [120, 12.3207, 20],
                                "normal": [-0.4988, 0.2985, 0.8137], "splat": [1, 0, 0, 0]}]})"));

    // A brush raises the ground by amount at its middle, its radius in the terrain's space; rays
    // hit the new ground.
    CHECK(height_at("[64, 64]") == doctest::Approx(14.272).epsilon(1.0e-4));
    CHECK(engine.ok("physics.raycast", R"({"from": [164, 50, 64], "to": [164, -50, 64]})")
              .find("hit")
              ->find("point")
              ->as_array()[1]
              .as_double() == doctest::Approx(14.272).epsilon(1.0e-3));
    const std::filesystem::path heightmap = root + "/terrain/land.height.png";
    const auto generated = std::filesystem::last_write_time(heightmap);
    CHECK(engine.ok("terrain.brush", R"({"id": "land", "mode": "raise", "points": [[64, 64]],
                                         "amount": 2})") ==
          parse(R"({"id": "land", "changed": 45, "files": ["terrain/land.height.png"],
                    "heights": [3.4562, 22.3409]})"));
    // The new heightmap is the old one's size; written within one tick of the file system's
    // clock, it would keep its stamp too, and the session still reloads it.
    std::filesystem::last_write_time(heightmap, generated);
    CHECK(height_at("[64, 64]") == doctest::Approx(16.272).epsilon(1.0e-4));
    const json::Value hit =
        engine.ok("physics.raycast", R"({"from": [164, 50, 64], "to": [164, -50, 64]})");
    CHECK(*hit.find("hit")->find("id") == parse(R"("land")"));
    CHECK(hit.find("hit")->find("point")->as_array()[1].as_double() ==
          doctest::Approx(16.272).epsilon(1.0e-3));

    // Splat, color and hole brushes paint the other maps, which terrain.get then reads.
    CHECK(engine.ok("terrain.brush", R"({"id": "land", "mode": "splat", "points": [[20, 20]],
                                         "texture": 1, "radius": 6})") ==
          parse(R"({"id": "land", "changed": 25, "files": ["terrain/land.splat.png"]})"));
    engine.ok("terrain.brush", R"({"id": "land", "mode": "color", "points": [[20, 20]],
                                   "color": [1, 0.5, 0], "opacity": 0.5})");
    CHECK(engine.ok("terrain.brush", R"({"id": "land", "mode": "hole", "points": [[40, 40]],
                                         "radius": 4})") ==
          parse(R"({"id": "land", "changed": 9, "files": ["terrain/land.color.png"]})"));
    CHECK(engine.ok("terrain.get", R"({"id": "land", "points": [[20, 20], [40, 40]]})") ==
          parse(R"({"points": [
              {"position": [20, 12.3207, 20], "normal": [-0.4988, 0.2985, 0.8137],
               "splat": [0, 1, 0, 0], "color": [1, 0.749, 0.502]},
              {"position": [40, 11.0225, 40], "normal": [0.6411, 0.422, -0.641],
               "splat": [1, 0, 0, 0], "color": [1, 1, 1], "hole": true}]})"));
    CHECK(*engine.ok("terrain.get", R"({"id": "land"})").find("holes") == parse("9"));
    // A brush that misses the map changes nothing.
    CHECK(engine.ok("terrain.brush", R"({"id": "land", "mode": "raise", "points": [[500, 9]]})") ==
          parse(R"({"id": "land", "changed": 0, "unchanged": true})"));

    // Each command is one undo step: undo puts the files back as they were, removing maps it
    // made, and redo writes them again.
    const std::string with_hole = file("terrain/land.color.png");
    engine.ok("undo");
    CHECK(engine.ok("terrain.get", R"({"id": "land"})").find("holes") == nullptr);
    engine.ok("undo");
    engine.ok("undo");
    CHECK_FALSE(std::filesystem::exists(root + "/terrain/land.color.png"));
    CHECK_FALSE(std::filesystem::exists(root + "/terrain/land.splat.png"));
    engine.ok("redo");
    engine.ok("redo");
    engine.ok("redo");
    CHECK(file("terrain/land.color.png") == with_hole);
    CHECK(*engine.ok("terrain.get", R"({"id": "land"})").find("holes") == parse("9"));
    // Heights added past height_range widen it, and undo narrows it again.
    const std::string heights = file("terrain/land.height.png");
    const json::Value added = engine.ok("terrain.generate", R"({"id": "land", "base_height": 20,
                                                               "height_range": 5,
                                                               "additive": true})");
    REQUIRE(added.find("height_range") != nullptr);
    CHECK(added.find("height_range")->as_array()[1].as_double() > 40.0);
    engine.ok("undo");
    CHECK(height_range() == parse("[0.0, 23.0]"));
    CHECK(file("terrain/land.height.png") == heights);

    // A dry run writes nothing.
    engine.ok("terrain.brush", R"({"id": "land", "mode": "lower", "points": [[64, 64]],
                                   "dry_run": true})");
    CHECK(file("terrain/land.height.png") == heights);
    // In a batch, each brush paints what the one before it staged; global points are in the
    // world's space.
    engine.ok("batch", R"({"commands": [
        {"command": "terrain.brush",
         "params": {"id": "land", "mode": "raise", "points": [[64, 64]], "amount": 1}},
        {"command": "terrain.brush",
         "params": {"id": "land", "mode": "raise", "points": [[164, 64]], "amount": 1,
                    "global": true}}]})");
    CHECK(height_at("[64, 64]") == doctest::Approx(18.272).epsilon(1.0e-4));

    // Settings Terrain3D refuses come back as problems.
    engine.ok("component.set",
              R"({"id": "land", "components": {"Terrain3D": {"chunk_size": 20}}})");
    CHECK(*engine.ok("terrain.get", R"({"id": "land"})").find("problems") ==
          parse(R"([{"path": "/components/Terrain3D/chunk_size",
                     "message": "is 16, 32 or 64, not 20"}])"));

    auto reply = engine.fails("terrain.get", R"({"id": "lnd"})", command::code::kNotFound);
    CHECK(reply.message == "/id: no entity has the id \"lnd\"; did you mean \"land\"?");
    reply = engine.fails("terrain.get", R"({"id": "rock"})", command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"rock\" has no Terrain3D");
    engine.fails("terrain.brush", R"({"id": "land", "mode": "dig", "points": [[0, 0]]})",
                 command::code::kInvalidParams);
    // The maps a command writes must be named, and be files of their kind.
    engine.ok("entity.create",
              R"({"id": "bare", "components": {"Terrain3D": {"resolution": 65}}})");
    reply = engine.fails("terrain.generate", R"({"id": "bare"})", command::code::kInvalidArgument);
    CHECK(reply.message == "/id: \"bare\"'s Terrain3D names no heightmap to write: set heightmap "
                           "to a path such as \"terrain/land.height.png\"");
    reply = engine.fails("terrain.brush", R"({"id": "bare", "mode": "hole", "points": [[0, 0]]})",
                         command::code::kInvalidArgument);
    CHECK(reply.message == "/id: \"bare\"'s Terrain3D names no colormap to write: set colormap to "
                           "a path such as \"terrain/land.color.png\"");
    engine.ok("component.set",
              R"({"id": "bare", "components": {"Terrain3D": {"heightmap": "terrain/bare.png"}}})");
    reply = engine.fails("terrain.generate", R"({"id": "bare"})", command::code::kInvalidArgument);
    CHECK(reply.message ==
          "/id: \"bare\"'s heightmap \"terrain/bare.png\" is not a .height.png file");
    // Maps of another size than the resolution, and resolutions Terrain3D refuses.
    engine.ok("component.set", R"({"id": "bare", "components": {"Terrain3D": {
        "heightmap": "terrain/land.height.png", "resolution": 129}}})");
    reply = engine.fails("terrain.get", R"({"id": "bare"})", command::code::kInvalidArgument);
    CHECK(reply.message == "/id: \"bare\"'s heightmap \"terrain/land.height.png\" is 65x65 "
                           "pixels, but its resolution makes the maps 129x129");
    engine.ok("component.set",
              R"({"id": "bare", "components": {"Terrain3D": {"resolution": 100}}})");
    reply = engine.fails("terrain.get", R"({"id": "bare"})", command::code::kInvalidArgument);
    CHECK(reply.message == "/id: \"bare\"'s Terrain3D resolution is a power of two plus one from "
                           "65 to 4097, such as 513, not 100");
    std::filesystem::remove_all(root);
}

TEST_CASE("skeleton.get returns a model's bones, posed as its entity draws them") {
    const std::string root = "skeleton_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/models").ok());
    REQUIRE(slash::platform::write_file(root + "/models/arm.gltf", slash::test::arm().gltf()).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    // model.inspect lists a model's skins and animations, and which parts they deform.
    const json::Value inspected = engine.ok("model.inspect", R"({"path": "models/arm.gltf"})");
    CHECK(*inspected.find("parts") == parse(R"([{"mesh": 0, "node": "Arm", "skin": 0}])"));
    CHECK(*inspected.find("skins") == parse(R"([{"joints": 2, "name": "ArmSkin"}])"));
    CHECK(*inspected.find("animations") == parse(R"([{"length": 1, "name": "Bend", "tracks": 1},
                    {"length": 1, "loop": true, "name": "Idle-loop", "tracks": 1}])"));

    engine.ok("entity.create", R"({"id": "arm", "components": {
        "Transform3D": {"position": [2, 0, 0]}, "Model3D": {"mesh": "models/arm.gltf"},
        "Animator": {"library": "models/arm.gltf", "animation": "Bend", "time": 1}}})");
    CHECK(engine.ok("skeleton.get", R"({"id": "arm"})") == parse(R"({
        "model": "models/arm.gltf",
        "clips": [{"animation": "Bend", "time": 1}],
        "bones": [{"name": "Armature"}, {"name": "Upper", "parent": "Armature"},
                  {"name": "Lower", "parent": "Upper"}, {"name": "Arm", "parent": "Armature"}]})"));
    // Bones named get their pose: Lower bent a quarter turn, one up from where the arm stands.
    CHECK(engine.ok("skeleton.get", R"({"id": "arm", "bones": ["Lower"]})") == parse(R"({
        "model": "models/arm.gltf",
        "clips": [{"animation": "Bend", "time": 1}],
        "bones": [{"name": "Lower", "parent": "Upper", "position": [0, 1, 0],
                   "rotation": [0, 0, 1.5708], "scale": [1, 1, 1],
                   "world_position": [2, 1, 0]}]})"));
    // A Skeleton3D's bones win over the animation.
    engine.ok("component.set", R"({"id": "arm", "components": {"Skeleton3D": {
        "bone_rotations": {"Lower": [0, 0, 0]}, "bone_positions": {"Upper": [0, 0.5, 0]}}}})");
    const json::Value posed = engine.ok("skeleton.get", R"({"id": "arm", "bones": ["Lower"]})");
    CHECK(*posed.find("bones") == parse(R"([{"name": "Lower", "parent": "Upper",
        "position": [0, 1, 0], "rotation": [0, 0, 0], "scale": [1, 1, 1],
        "world_position": [2, 1.5, 0]}])"));

    auto reply = engine.fails("skeleton.get", R"({"id": "arm", "bones": ["Lowr"]})",
                              command::code::kInvalidParams);
    CHECK(reply.message ==
          "/bones/0: \"models/arm.gltf\" has no bone \"Lowr\"; did you mean \"Lower\"?");
    engine.ok("entity.create", R"({"id": "box", "components": {"Transform3D": {},
        "Model3D": {}, "BoxGeometry": {}}})");
    reply = engine.fails("skeleton.get", R"({"id": "box"})", command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"box\"'s Model3D draws no model");
    std::filesystem::remove_all(root);
}

TEST_CASE("navigation commands find paths, points and agents' progress") {
    const std::string root = "navigation_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/nav").ok());
    REQUIRE(slash::platform::write_file(root + "/nav/l.navmesh.json", R"({"format": 1,
        "vertices": [[0, 0, 0], [4, 0, 0], [8, 0, 0], [8, 0, 4], [4, 0, 4], [0, 0, 4],
                     [8, 0, 8], [4, 0, 8]],
        "polygons": [[0, 5, 4, 1], [1, 4, 3, 2], [4, 7, 6, 3]]})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/nav/room.navmesh2d.json", R"({"format": 1,
        "vertices": [[0, 0], [64, 0], [64, 64], [0, 64]], "polygons": [[0, 1, 2, 3]]})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "floor", "components": {
            "Transform3D": {}, "NavArea3D": {"navigation_mesh": "nav/l.navmesh.json"}}}},
        {"command": "entity.create", "params": {"id": "room", "components": {
            "Transform2D": {"position": [100, 50]},
            "NavArea2D": {"navigation_polygon": "nav/room.navmesh2d.json"}}}},
        {"command": "entity.create", "params": {"id": "walker", "components": {
            "Transform3D": {"position": [1, 0, 1]},
            "NavAgent3D": {"target_position": [6, 0, 7]}}}}]})");

    CHECK(engine.ok("navigation.path", R"({"from": [1, 0, 1], "to": [6, 0, 7]})") ==
          parse(R"({"points": [[1, 0, 1], [4, 0, 4], [6, 0, 7]], "length": 7.8482})"));
    CHECK(engine.ok("navigation.path", R"({"from": [110, 60], "to": [500, 100],
                                           "postprocessing": "none", "metadata": true})") ==
          parse(R"({"points": [[110, 60], [164, 100]], "length": 67.2012,
                    "owners": ["room", "room"], "types": ["region", "region"]})"));
    CHECK(engine.ok("navigation.closest", R"({"point": [-3, 2, 1]})") ==
          parse(R"({"point": [0, 0, 1], "normal": [0, 16, 0], "owner": "floor"})"));
    CHECK(engine.ok("navigation.closest", R"({"point": [0, 0]})") ==
          parse(R"({"point": [100, 50], "owner": "room"})"));
    const json::Value random = engine.ok("navigation.random", R"({"uniformly": true, "seed": 3})");
    CHECK(random == engine.ok("navigation.random", R"({"map": "3d", "uniformly": true,
                                                       "seed": 3})"));
    CHECK(random.find("point")->size() == 3);
    CHECK(engine.ok("navigation.random", R"({"map": "2d"})").find("point")->size() == 2);
    CHECK(engine.ok("navigation.map", R"({"map": "3d"})") ==
          parse(R"({"3d": {"iteration_id": 1, "regions": 1, "links": 0, "polygons": 3,
                           "edge_connections": 0, "free_edges": 8}})"));

    const json::Value agent = engine.ok("navigation.agent", R"({"id": "walker"})");
    CHECK(agent == parse(R"({"next_position": [4, 0, 4], "navigation_finished": false,
        "target_reached": false, "target_reachable": true, "distance_to_target": 7.8102,
        "path": [[1, 0, 1], [4, 0, 4], [6, 0, 7]], "path_index": 1})"));

    // An agent that avoids others also gets the safe velocity avoidance gave it last tick.
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "runner", "components": {
            "Transform2D": {"position": [110, 60]}, "NavAgent2D": {
            "target_position": [150, 100], "avoidance_enabled": true, "velocity": [30, 40]}}}},
        {"command": "step", "params": {"ticks": 1}}]})");
    CHECK(engine.ok("navigation.agent", R"({"id": "runner"})") == parse(R"({
        "next_position": [150, 100], "navigation_finished": false, "target_reached": false,
        "target_reachable": true, "distance_to_target": 56.5685, "path": [[110, 60], [150, 100]],
        "path_index": 1, "safe_velocity": [30, 40]})"));

    auto reply = engine.fails("navigation.path", R"({"from": [0, 0], "to": [1, 0, 1]})",
                              command::code::kInvalidParams);
    CHECK(reply.message == "/to: from and to need the same number of coordinates");
    reply = engine.fails("navigation.path",
                         R"({"from": [0, 0, 0], "to": [1, 0, 1], "excluded_regions": ["flor"]})",
                         command::code::kNotFound);
    CHECK(reply.message ==
          "/excluded_regions/0: no entity has the id \"flor\"; did you mean \"floor\"?");
    reply = engine.fails("navigation.agent", R"({"id": "floor"})", command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"floor\" has no NavAgent2D or NavAgent3D");

    // A region whose file is missing is left out, and navigation.map says why.
    engine.ok("entity.create", R"({"id": "lost", "components": {"Transform3D": {},
        "NavArea3D": {"navigation_mesh": "nav/gone.navmesh.json"}}})");
    const json::Value map = engine.ok("navigation.map", R"({"map": "3d"})");
    const json::Value& errors = *map.find("3d")->find("errors");
    REQUIRE(errors.size() == 1);
    CHECK(*errors.as_array()[0].find("id") == "lost");
    std::filesystem::remove_all(root);
}

TEST_CASE("npc.plan says what an NPC would choose and why") {
    const std::string root = "npc_plan_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/cook.npc.json", R"({"format": 1,
        "facts": {"hungry": true, "has_food": false, "food": 1},
        "goals": [{"name": "eat", "when": {"hungry": true}, "want": {"hungry": false}},
                  {"name": "stock_up", "want": {"food": ">=3"}}],
        "actions": [
            {"name": "cook", "needs": {"has_food": false, "food": ">0"},
             "effects": {"has_food": true, "food": "-1"}, "do": {"wait": 2}},
            {"name": "eat", "needs": {"has_food": true},
             "effects": {"has_food": false, "hungry": false}}]})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "cook", "components": {
        "NpcAgent": {"brain": "cook.npc.json", "facts": {"food": 0}}}})");

    // From the file: cook, then eat. With check, stock_up is out of reach.
    CHECK(engine.ok("npc.plan", R"({"brain": "cook.npc.json", "check": true})") == parse(R"({
        "goal": "eat", "plan": ["cook", "eat"], "cost": 2, "searched": 3,
        "facts": {"food": 1, "has_food": 0, "hungry": 1},
        "warnings": [{"path": "/goals/1",
                      "message": "goal \"stock_up\" is out of reach from the facts' defaults"}]})"));
    // The cook has no food, so no goal can be reached; npc.plan says why for each.
    CHECK(engine.ok("npc.plan", R"({"id": "cook"})") == parse(R"({"goal": null,
        "goals": {"eat": "no plan within search_limit", "stock_up": "no plan within search_limit"},
        "facts": {"food": 0, "has_food": 0, "hungry": 1}})"));
    CHECK(engine.ok("npc.plan", R"({"id": "cook", "facts": {"hungry": false}})") ==
          parse(R"({"goal": null, "goals": {"eat": "its when conditions don't hold",
                    "stock_up": "no plan within search_limit"},
                    "facts": {"food": 0, "has_food": 0, "hungry": 0}})"));
    CHECK(engine.ok("npc.plan", R"({"id": "cook", "goal": "eat", "facts": {"food": 2}})") ==
          parse(R"({"goal": "eat", "found": true, "plan": ["cook", "eat"], "cost": 2,
                    "searched": 3, "facts": {"food": 2, "has_food": 0, "hungry": 1}})"));

    auto reply = engine.fails("npc.plan", R"({"id": "cook", "goal": "eats"})",
                              command::code::kInvalidParams);
    CHECK(reply.message == "/goal: the brain has no goal named \"eats\"; did you mean \"eat\"?");
    reply = engine.fails("npc.plan", R"({"id": "cook", "facts": {"fod": 1}})",
                         command::code::kInvalidParams);
    CHECK(reply.message ==
          "/facts/fod: the brain has no fact named \"fod\"; did you mean \"food\"?");
    reply = engine.fails("npc.plan", R"({"id": "cok"})", command::code::kNotFound);
    CHECK(reply.message == "/id: no entity has the id \"cok\"; did you mean \"cook\"?");
    engine.fails("npc.plan", "{}", command::code::kInvalidParams);
    engine.fails("npc.plan", R"({"brain": "missing.npc.json"})", command::code::kInvalidParams);
    std::filesystem::remove_all(root);
}

TEST_CASE("navigation.bake bakes a region's file from what is under it, and undo puts it back") {
    const std::string root = "navigation_bake_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/nav").ok());
    const std::string yard_file = R"({"format": 1, "agent_radius": 5,
        "outlines": [[[0, 0], [100, 0], [100, 100], [0, 100]]]})";
    REQUIRE(slash::platform::write_file(root + "/nav/yard.navmesh2d.json", yard_file).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "floor", "components": {
            "Transform3D": {"position": [0, -0.5, 0]}, "StaticBody3D": {},
            "Collider3D": {"size": [10, 1, 10]}}}},
        {"command": "entity.create", "params": {"id": "level", "components": {
            "Transform3D": {"children": ["floor"]},
            "NavArea3D": {"navigation_mesh": "nav/level.navmesh.json"}}}},
        {"command": "entity.create", "params": {"id": "rock", "components": {
            "Transform2D": {"position": [50, 50]}, "StaticBody2D": {},
            "Collider2D": {"shape": "rectangle", "size": [20, 20]}}}},
        {"command": "entity.create", "params": {"id": "yard", "components": {
            "Transform2D": {"children": ["rock"]},
            "NavArea2D": {"navigation_polygon": "nav/yard.navmesh2d.json"}}}}]})");
    const auto read = [&](const std::string& path) -> std::optional<std::string> {
        if (!std::filesystem::exists(root + "/" + path)) {
            return std::nullopt;
        }
        return slash::platform::read_file(root + "/" + path).value();
    };

    // A dry run says what it would bake and writes nothing.
    CHECK(engine.ok("navigation.bake", R"({"id": "level", "dry_run": true})") ==
          parse(R"({"dry_run": true, "changes": {}, "result": {
              "file": "nav/level.navmesh.json", "vertices": 4, "polygons": 2}})"));
    CHECK_FALSE(read("nav/level.navmesh.json"));

    // A file it makes has the format and the polygons; the map takes it at the next command.
    CHECK(engine.ok("navigation.bake", R"({"id": "level"})") ==
          parse(R"({"file": "nav/level.navmesh.json", "vertices": 4, "polygons": 2})"));
    const std::optional<std::string> level = read("nav/level.navmesh.json");
    REQUIRE(level);
    // Clockwise seen from above, so their normals point down.
    CHECK(parse(*level) == parse(R"({"format": 1,
        "vertices": [[-4.5, 0.5, -4.5], [-4.5, 0.5, 4.5], [4.5, 0.5, 4.5], [4.5, 0.5, -4.5]],
        "polygons": [[3, 2, 0], [0, 2, 1]]})"));
    CHECK(engine.ok("navigation.closest", R"({"point": [0, 3, 0]})") ==
          parse(R"({"point": [0, 0.5, 0], "normal": [0, -81, 0], "owner": "level"})"));
    // Baking again changes nothing.
    CHECK(*engine.ok("navigation.bake", R"({"id": "level"})").find("unchanged") == true);

    // A 2D bake keeps the file's settings and outlines, and paths go round the rock.
    CHECK(engine.ok("navigation.bake", R"({"id": "yard"})") ==
          parse(R"({"file": "nav/yard.navmesh2d.json", "vertices": 8, "polygons": 4,
                    "obstructions": 1})"));
    const json::Value yard = parse(*read("nav/yard.navmesh2d.json"));
    CHECK(*yard.find("agent_radius") == 5);
    CHECK(yard.find("outlines")->size() == 1);
    const json::Value path = engine.ok("navigation.path", R"({"from": [10, 50], "to": [90, 50]})");
    CHECK(*path.find("points") == parse("[[10, 50], [35, 65], [65, 65], [90, 50]]"));

    // Undo puts each file back as it was, removing one the bake made, and redo bakes again.
    engine.ok("undo");
    CHECK(read("nav/yard.navmesh2d.json") == yard_file);
    engine.ok("undo");
    CHECK_FALSE(read("nav/level.navmesh.json"));
    engine.ok("redo");
    CHECK(read("nav/level.navmesh.json") == level);
    // Neither runs over a file someone changed since.
    REQUIRE(slash::platform::write_file(root + "/nav/level.navmesh.json", "{}").ok());
    auto reply = engine.fails("undo", "{}", command::code::kConflict);
    CHECK(reply.message == "could not undo \"navigation.bake\": \"nav/level.navmesh.json\" "
                           "changed since; nothing was changed");
    CHECK(read("nav/level.navmesh.json") == "{}");

    // Obstacles that affect the navigation mesh are cut out too, and counted apart.
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "cart", "components": {
            "Transform2D": {"position": [20, 80]}, "NavObstacle2D": {"radius": 5,
            "affect_navigation_mesh": true}}}},
        {"command": "component.set", "params": {"id": "yard", "components": {
            "Transform2D": {"children": ["rock", "cart"]}}}}]})");
    CHECK(engine.ok("navigation.bake", R"({"id": "yard"})") ==
          parse(R"({"file": "nav/yard.navmesh2d.json", "vertices": 20, "polygons": 14,
                    "obstructions": 1, "obstacle_outlines": 1})"));

    reply = engine.fails("navigation.bake", R"({"id": "levle"})", command::code::kNotFound);
    CHECK(reply.message == "/id: no entity has the id \"levle\"; did you mean \"level\"?");
    reply = engine.fails("navigation.bake", R"({"id": "floor"})", command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"floor\" has no NavArea2D or NavArea3D");
    reply = engine.fails("navigation.bake", R"({"id": "level"})", command::code::kInvalidArgument);
    CHECK(reply.message == "nav/level.navmesh.json: missing required property \"format\"");
    engine.ok("component.set", R"({"id": "level", "components": {
        "NavArea3D": {"navigation_mesh": ""}}})");
    reply = engine.fails("navigation.bake", R"({"id": "level"})", command::code::kInvalidArgument);
    CHECK(reply.message == "/id: \"level\" names no navmesh file to bake into, such as "
                           "\"navigation/level.navmesh.json\"");
    engine.ok("component.set", R"({"id": "level", "components": {
        "NavArea3D": {"navigation_mesh": "nav/yard.navmesh2d.json"}}})");
    reply = engine.fails("navigation.bake", R"({"id": "level"})", command::code::kInvalidArgument);
    CHECK(reply.message == "/id: its navmesh \"nav/yard.navmesh2d.json\" is not a "
                           ".navmesh.json file");
    std::filesystem::remove_all(root);
}

TEST_CASE(
    "lightmap.bake writes a BakedLighting3D's lightmap and texels, and undo takes them back") {
    const std::string root = "lightmap_bake_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "floor", "components": {
            "Transform3D": {}, "Model3D": {}, "PlaneGeometry": {"size": [4, 4]}}}},
        {"command": "entity.create", "params": {"id": "sun", "components": {
            "Transform3D": {"rotation": [-1, 0.6, 0]},
            "SunLight3D": {"light_bake_mode": "static"}}}},
        {"command": "entity.create", "params": {"id": "gi", "components": {
            "BakedLighting3D": {"quality": "low", "bounces": 1, "environment_mode": "disabled"}}}}]})");
    const auto read = [&](const std::string& path) -> std::optional<std::string> {
        if (!std::filesystem::exists(root + "/" + path)) {
            return std::nullopt;
        }
        return slash::platform::read_file(root + "/" + path).value();
    };
    const json::Value baked = parse(R"({"file": "gi.lightmap.json", "texture": "gi.lightmap.hdr",
        "meshes": 1, "lights": 1, "size": [32, 32], "slices": 1, "probes": 162})");

    // A dry run says what it would bake and writes nothing.
    const json::Value dry = engine.ok("lightmap.bake", R"({"id": "gi", "dry_run": true})");
    CHECK(*dry.find("result") == baked);
    CHECK(*dry.find("changes") ==
          parse(R"({"changed": {"gi": {"BakedLighting3D": {"light_data": "gi.lightmap.json"}}}})"));
    CHECK_FALSE(read("gi.lightmap.json"));

    // An unsaved scene's BakedLighting3D bakes beside the project's root, named after itself, and
    // keeps the file in light_data; the files load as a lightmap and its texels.
    CHECK(engine.ok("lightmap.bake", R"({"id": "gi"})") == baked);
    const std::optional<std::string> data = read("gi.lightmap.json");
    REQUIRE(data);
    const scene3d::LightmapData lightmap = scene3d::parse_lightmap(parse(*data)).value();
    CHECK(lightmap.texture == "gi.lightmap.hdr");
    REQUIRE(lightmap.users.size() == 1);
    CHECK(lightmap.users[0].entity == "floor");
    const render::HdrImage texels = render::decode_hdr(*read("gi.lightmap.hdr")).value();
    CHECK(texels.width == lightmap.width);
    const auto light_data = [&] {
        world::World& world = engine.session->world();
        return world.ecs().get<world::BakedLighting3D>(world.find("gi")).light_data;
    };
    CHECK(light_data() == "gi.lightmap.json");
    // Baking again changes nothing.
    CHECK(*engine.ok("lightmap.bake", R"({"id": "gi"})").find("unchanged") == true);

    // Undo takes both files and light_data back.
    engine.ok("undo");
    CHECK_FALSE(read("gi.lightmap.json"));
    CHECK_FALSE(read("gi.lightmap.hdr"));
    CHECK(light_data().empty());

    // file names another, which must be a .lightmap.json file.
    CHECK(*engine.ok("lightmap.bake", R"({"id": "gi", "file": "light/yard.lightmap.json"})")
               .find("texture") == "light/yard.lightmap.hdr");
    CHECK(read("light/yard.lightmap.hdr"));
    auto reply = engine.fails("lightmap.bake", R"({"id": "gi", "file": "yard.json"})",
                              command::code::kInvalidArgument);
    CHECK(reply.message == "/file: \"yard.json\" is not a .lightmap.json file");
    reply = engine.fails("lightmap.bake", R"({"id": "floor"})", command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"floor\" has no BakedLighting3D");
    reply = engine.fails("lightmap.bake", R"({"id": "g"})", command::code::kNotFound);
    CHECK(reply.message == "/id: no entity has the id \"g\"; did you mean \"gi\"?");

    // device "gpu" traces on a GPU that traces rays where there is one, and says which did.
    bool rays = false;
    for (const char* driver : {"auto", "vulkan"}) {
        auto device = render::create_device({.window = nullptr, .driver = driver, .debug = false});
        rays = rays || (device && device.value()->ray_tracing());
    }
    const json::Value on_gpu =
        engine.ok("lightmap.bake", R"({"id": "gi", "file": "gpu.lightmap.json", "device": "gpu"})");
    CHECK(*on_gpu.find("device") == (rays ? "gpu" : "cpu"));
    CHECK(*on_gpu.find("size") == *baked.find("size"));
    CHECK(read("gpu.lightmap.hdr"));
    CHECK_FALSE(engine.ok("lightmap.bake", R"({"id": "gi", "device": "cpu"})").find("device"));
    std::filesystem::remove_all(root);
}

TEST_CASE("voxel_lighting.bake writes a VoxelLighting3D's cells, and undo takes them back") {
    const std::string root = "voxel_gi_bake_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "floor", "components": {
            "Transform3D": {"position": [0, -0.5, 0]}, "Model3D": {},
            "PlaneGeometry": {"size": [3, 3]}}}},
        {"command": "entity.create", "params": {"id": "ball", "components": {
            "Transform3D": {}, "Model3D": {"gi_mode": "dynamic"}, "SphereGeometry": {}}}},
        {"command": "entity.create", "params": {"id": "gi", "components": {
            "Transform3D": {}, "VoxelLighting3D": {"size": [4, 2, 4], "subdiv": "64"}}}}]})");
    const auto read = [&](const std::string& path) -> std::optional<std::string> {
        if (!std::filesystem::exists(root + "/" + path)) {
            return std::nullopt;
        }
        return slash::platform::read_file(root + "/" + path).value();
    };

    // A dry run says what it would bake and writes nothing.
    const json::Value dry = engine.ok("voxel_lighting.bake", R"({"id": "gi", "dry_run": true})");
    const json::Value baked = *dry.find("result");
    CHECK(*baked.find("file") == "gi.voxellight.json");
    CHECK(*baked.find("meshes") == 1); // the ball is dynamic
    CHECK(*baked.find("size") == parse("[64, 32, 64]"));
    CHECK(*baked.find("levels") == 7);
    CHECK(*dry.find("changes") ==
          parse(R"({"changed": {"gi": {"VoxelLighting3D": {"data": "gi.voxellight.json"}}}})"));
    CHECK_FALSE(read("gi.voxellight.json"));

    // An unsaved scene's VoxelLighting3D bakes beside the project's root, named after itself, and
    // keeps the file in data; the file loads as the cells.
    CHECK(engine.ok("voxel_lighting.bake", R"({"id": "gi"})") == baked);
    const std::optional<std::string> data = read("gi.voxellight.json");
    REQUIRE(data);
    const scene3d::VoxelGIData cells = scene3d::parse_voxel_gi(parse(*data)).value();
    CHECK(baked.find("cells")->as_int() == static_cast<std::int64_t>(cells.cells.size()));
    CHECK(cells.cells.size() > 64 * 64);
    const auto data_path = [&] {
        world::World& world = engine.session->world();
        return world.ecs().get<world::VoxelLighting3D>(world.find("gi")).data;
    };
    CHECK(data_path() == "gi.voxellight.json");
    // Baking again changes nothing.
    CHECK(*engine.ok("voxel_lighting.bake", R"({"id": "gi"})").find("unchanged") == true);

    // Undo takes the file and data back.
    engine.ok("undo");
    CHECK_FALSE(read("gi.voxellight.json"));
    CHECK(data_path().empty());

    // A saved scene's VoxelLighting3D bakes beside it, named after it and the entity; file names
    // another, which must be a .voxellight.json file.
    engine.ok("scene.save", R"({"path": "levels/yard.scene.json"})");
    CHECK(*engine.ok("voxel_lighting.bake", R"({"id": "gi"})").find("file") ==
          "levels/yard.gi.voxellight.json");
    CHECK(*engine.ok("voxel_lighting.bake", R"({"id": "gi", "file": "light/yard.voxellight.json"})")
               .find("file") == "light/yard.voxellight.json");
    CHECK(read("light/yard.voxellight.json"));
    auto reply = engine.fails("voxel_lighting.bake", R"({"id": "gi", "file": "yard.json"})",
                              command::code::kInvalidArgument);
    CHECK(reply.message == "/file: \"yard.json\" is not a .voxellight.json file");
    reply =
        engine.fails("voxel_lighting.bake", R"({"id": "floor"})", command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"floor\" has no VoxelLighting3D");
    reply = engine.fails("voxel_lighting.bake", R"({"id": "g"})", command::code::kNotFound);
    CHECK(reply.message == "/id: no entity has the id \"g\"; did you mean \"gi\"?");
    std::filesystem::remove_all(root);
}

TEST_CASE("occluder.bake sets an occluder's shape from the meshes around it, and undo takes it "
          "back") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "wall", "components": {
            "Transform3D": {"position": [0, 1, -4]}, "Model3D": {},
            "BoxGeometry": {"size": [4, 2, 0.2]}}}},
        {"command": "entity.create", "params": {"id": "occluder", "components": {
            "Transform3D": {"position": [0, 1, 0]},
            "Occluder3D": {"bake_simplification_distance": 0}}}}]})");
    // A dry run says what it would bake and changes nothing.
    const json::Value dry = engine.ok("occluder.bake", R"({"id": "occluder", "dry_run": true})");
    CHECK(*dry.find("result") == parse(R"({"vertices": 8, "triangles": 12})"));
    const auto shape = [&] {
        world::World& world = engine.session->world();
        return world.ecs().get<world::Occluder3D>(world.find("occluder"));
    };
    CHECK(shape().shape == "quad");
    CHECK(engine.ok("occluder.bake", R"({"id": "occluder"})") ==
          parse(R"({"vertices": 8, "triangles": 12})"));
    CHECK(shape().shape == "array");
    CHECK(std::abs(shape().vertices.front().z + 4.0F) == doctest::Approx(0.1F));
    CHECK(*engine.ok("occluder.bake", R"({"id": "occluder"})").find("unchanged") == true);
    engine.ok("undo");
    CHECK(shape().shape == "quad");
    CHECK(shape().vertices.empty());
    // With nothing to bake, it fails.
    engine.ok("component.set", R"({"id": "occluder", "components": {
        "Occluder3D": {"bake_mask": 2}}})");
    auto reply =
        engine.fails("occluder.bake", R"({"id": "occluder"})", command::code::kInvalidArgument);
    CHECK(contains(reply.message, "no meshes to bake"));
    reply = engine.fails("occluder.bake", R"({"id": "wall"})", command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"wall\" has no Occluder3D");
}

TEST_CASE("particles.bake_sdf writes a collider's distances, and undo takes them back") {
    const std::string root = "particles_bake_sdf_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "rock", "components": {
            "Transform3D": {}, "Model3D": {}, "SphereGeometry": {}}}},
        {"command": "entity.create", "params": {"id": "sdf", "components": {
            "Transform3D": {}, "ParticleColliderSdf3D": {
                "size": [2, 1, 2], "resolution": "16"}}}}]})");
    const auto read = [&](const std::string& path) -> std::optional<std::string> {
        if (!std::filesystem::exists(root + "/" + path)) {
            return std::nullopt;
        }
        return slash::platform::read_file(root + "/" + path).value();
    };

    // A dry run says what it would bake and writes nothing.
    const json::Value dry = engine.ok("particles.bake_sdf", R"({"id": "sdf", "dry_run": true})");
    const json::Value baked = *dry.find("result");
    CHECK(*baked.find("file") == "sdf.sdf.png");
    CHECK(*baked.find("meshes") == 1);
    CHECK(baked.find("triangles")->as_int() > 0);
    CHECK(*baked.find("cells") == parse("[16, 8, 16]"));
    CHECK(*dry.find("changes") == parse(R"({"changed": {"sdf": {"ParticleColliderSdf3D": {
              "texture": "sdf.sdf.png", "slices_vertical": 16}}}})"));
    CHECK_FALSE(read("sdf.sdf.png"));

    // The texture holds the cells' distances, less than 0 within a cell behind the sphere's faces
    // (its thickness) and more than 0 elsewhere, deep inside too.
    CHECK(engine.ok("particles.bake_sdf", R"({"id": "sdf"})") == baked);
    const std::optional<std::string> png = read("sdf.sdf.png");
    REQUIRE(png);
    const render::Gray16 texture = render::decode_gray16(*png).value();
    const render::ParticleSdf3D sdf = scene3d::particle_sdf(texture, 1, 16).value();
    CHECK(sdf.width == 16);
    CHECK(sdf.height == 8);
    CHECK(sdf.depth == 16);
    const auto at = [&](std::uint32_t x, std::uint32_t y, std::uint32_t z) {
        return sdf.distances[x + (sdf.width * (y + (sdf.height * z)))];
    };
    CHECK((at(11, 4, 8) & 0x8000U) != 0); // just inside the surface
    CHECK((at(8, 4, 8) & 0x8000U) == 0);  // the middle
    CHECK((at(0, 0, 0) & 0x8000U) == 0);  // a corner, outside
    const auto collider = [&] {
        world::World& world = engine.session->world();
        return world.ecs().get<world::ParticleColliderSdf3D>(world.find("sdf"));
    };
    CHECK(collider().texture == "sdf.sdf.png");
    CHECK(collider().slices_vertical == 16);
    CHECK(*engine.ok("particles.bake_sdf", R"({"id": "sdf"})").find("unchanged") == true);

    // Undo takes the file and texture back.
    engine.ok("undo");
    CHECK_FALSE(read("sdf.sdf.png"));
    CHECK(collider().texture.empty());

    engine.ok("scene.save", R"({"path": "levels/cave.scene.json"})");
    CHECK(*engine.ok("particles.bake_sdf", R"({"id": "sdf"})").find("file") ==
          "levels/cave.sdf.sdf.png");
    auto reply = engine.fails("particles.bake_sdf", R"({"id": "sdf", "file": "cave.png"})",
                              command::code::kInvalidArgument);
    CHECK(reply.message == "/file: \"cave.png\" is not a .sdf.png file");
    reply = engine.fails("particles.bake_sdf", R"({"id": "rock"})", command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"rock\" has no ParticleColliderSdf3D");
    // A box with nothing in it has nothing to bake.
    engine.ok("component.set", R"({"id": "sdf", "components": {
        "ParticleColliderSdf3D": {"bake_mask": 2}}})");
    reply = engine.fails("particles.bake_sdf", R"({"id": "sdf"})", command::code::kInvalidArgument);
    CHECK(contains(reply.message, "no triangles to bake"));
    std::filesystem::remove_all(root);
}

TEST_CASE("physics commands find bodies by ray, point and shape, and what touches them") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "floor", "components": {
            "Transform2D": {"position": [160, 170]}, "StaticBody2D": {},
            "Collider2D": {"size": [320, 20]}}}},
        {"command": "entity.create", "params": {"id": "crate", "components": {
            "Transform2D": {"position": [100, 40]}, "RigidBody2D": {"contact_monitor": true},
            "Collider2D": {"size": [24, 24]}}}},
        {"command": "entity.create", "params": {"id": "coin", "components": {
            "Transform2D": {"position": [100, 100]}, "Zone2D": {},
            "Collider2D": {"shape": "circle", "radius": 8}}}}]})");
    engine.ok("events.subscribe", R"({"kinds": ["body_entered", "body_exited"]})");

    // Before any step, queries see the bodies where the components put them.
    CHECK(engine.ok("physics.raycast", R"({"from": [0, 40], "to": [200, 40]})") ==
          parse(R"({"hit": {"id": "crate", "point": [88, 40], "normal": [-1, 0],
                            "fraction": 0.44}})"));
    CHECK(engine.ok("physics.raycast", R"({"from": [100, 0], "to": [100, 300],
                                           "collide_with_areas": true, "exclude": ["crate"]})") ==
          parse(R"({"hit": {"id": "coin", "point": [100, 92], "normal": [0, -1],
                            "fraction": 0.3067}})"));
    CHECK(engine.ok("physics.raycast", R"({"from": [0, 0], "to": [10, 0]})") ==
          parse(R"({"hit": null})"));

    engine.ok("step", R"({"ticks": 60})");
    const json::Value crate = engine.ok("entity.get", R"({"id": "crate"})");
    CHECK(crate.find("components")
              ->find("Transform2D")
              ->find("position")
              ->as_array()[1]
              .as_double() == doctest::Approx(148.0).epsilon(0.001));
    CHECK(engine.ok("physics.contacts", R"({"id": "crate"})") ==
          parse(R"({"bodies": ["floor"], "areas": []})"));
    CHECK(engine.ok("physics.overlap", R"({"point": [100, 150]})") ==
          parse(R"({"ids": ["crate"]})"));
    CHECK(engine.ok("physics.overlap", R"({"point": [100, 100], "collide_with_areas": true,
                                           "collide_with_bodies": false})") ==
          parse(R"({"ids": ["coin"]})"));
    CHECK(
        engine.ok("physics.overlap", R"({"shape": {"size": [300, 40]}, "position": [150, 160]})") ==
        parse(R"({"ids": ["crate", "floor"]})"));
    CHECK(engine.ok("physics.overlap", R"({"shape": {"size": [300, 40]}, "position": [150, 160],
                                           "max_results": 1, "collision_mask": 1})") ==
          parse(R"({"ids": ["crate"]})"));
    // It fell through the coin's area on the way down.
    CHECK(*engine.ok("events.read", R"({"subscription": "events_1"})").find("events") == parse(R"([
        {"seq": 1, "tick": 17, "kind": "body_entered", "id": "coin", "data": {"body": "crate"}},
        {"seq": 2, "tick": 24, "kind": "body_exited", "id": "coin", "data": {"body": "crate"}},
        {"seq": 3, "tick": 30, "kind": "body_entered", "id": "crate", "data": {"body": "floor"}}
    ])"));

    // Undo puts the crate back in the air without a stray body_exited, and the same steps land
    // it in the same place.
    engine.ok("undo");
    CHECK(engine.ok("physics.contacts", R"({"id": "crate"})") ==
          parse(R"({"bodies": [], "areas": []})"));
    engine.ok("step");
    CHECK(engine.ok("events.read", R"({"subscription": "events_1"})").find("events")->size() == 0);
    engine.ok("step", R"({"ticks": 59})");
    CHECK(engine.ok("entity.get", R"({"id": "crate"})") == crate);

    engine.fails("physics.overlap", R"({})", command::code::kInvalidParams);
    engine.fails("physics.overlap", R"({"point": [0, 0], "shape": {}})",
                 command::code::kInvalidParams);
    CHECK(engine
              .fails("physics.overlap", R"({"shape": {"shape": "circel"}})",
                     command::code::kInvalidParams)
              .message == "/shape/shape: unknown shape \"circel\"; did you mean \"circle\"?");
    CHECK(engine
              .fails("physics.overlap", R"({"shape": {"radius": "big"}})",
                     command::code::kInvalidParams)
              .data.find("path")
              ->as_string() == "/shape/radius");
    CHECK(engine
              .fails("physics.raycast", R"({"from": [0, 0], "to": [1, 0], "exclude": ["crat"]})",
                     command::code::kNotFound)
              .message == "/exclude/0: no entity has the id \"crat\"; did you mean \"crate\"?");
    engine.fails("physics.contacts", R"({"id": "nobody"})", command::code::kNotFound);
}

TEST_CASE("physics.gravity reports the gravity and damping areas give bodies") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "low_gravity", "components": {
            "Transform2D": {"position": [100, 100]},
            "Zone2D": {"gravity_space_override": "replace", "gravity": 160,
                       "linear_damp_space_override": "combine", "linear_damp": 2},
            "Collider2D": {"size": [200, 200]}}}},
        {"command": "entity.create", "params": {"id": "crate", "components": {
            "Transform2D": {"position": [100, 100]}, "RigidBody2D": {"gravity_scale": 0.5},
            "Collider2D": {"size": [24, 24]}}}},
        {"command": "entity.create", "params": {"id": "rock", "components": {
            "Transform2D": {"position": [400, 100]}, "RigidBody2D": {},
            "Collider2D": {"size": [24, 24]}}}}]})");
    engine.ok("step");
    CHECK(engine.ok("physics.gravity", R"({"ids": ["crate", "rock"]})") == parse(R"({"bodies": {
        "crate": {"gravity": [0, 80], "linear_damp": 2.1, "angular_damp": 1,
                  "areas": ["low_gravity"]},
        "rock": {"gravity": [0, 980], "linear_damp": 0.1, "angular_damp": 1}}})"));
    CHECK(
        engine.fails("physics.gravity", R"({"ids": ["crat"]})", command::code::kNotFound).message ==
        "/ids/0: no entity has the id \"crat\"; did you mean \"crate\"?");
    CHECK(
        engine
            .fails("physics.gravity", R"({"ids": ["low_gravity"]})", command::code::kInvalidParams)
            .message == "/ids/0: \"low_gravity\" is no physics body");
    engine.fails("physics.gravity", R"({"ids": []})", command::code::kInvalidParams);
}

TEST_CASE("physics commands ask 3D physics for 3D points, shapes and bodies") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "floor", "components": {
            "Transform3D": {"position": [0, -0.5, 0]}, "StaticBody3D": {},
            "Collider3D": {"size": [20, 1, 20]}}}},
        {"command": "entity.create", "params": {"id": "crate", "components": {
            "Transform3D": {"position": [0, 2, 0]}, "RigidBody3D": {"contact_monitor": true},
            "Collider3D": {}}}},
        {"command": "entity.create", "params": {"id": "zone", "components": {
            "Transform3D": {"position": [5, 1, 0]},
            "Zone3D": {"gravity_space_override": "replace", "gravity": 2},
            "Collider3D": {"shape": "sphere", "radius": 1}}}}]})");

    // Before any step, queries see the bodies where the components put them.
    CHECK(engine.ok("physics.raycast", R"({"from": [0, 2, 5], "to": [0, 2, -5]})") ==
          parse(R"({"hit": {"id": "crate", "point": [0, 2, 0.5], "normal": [0, 0, 1],
                            "fraction": 0.45}})"));
    CHECK(engine.ok("physics.raycast", R"({"from": [5, 5, 0], "to": [5, -5, 0],
                                           "collide_with_areas": true})") ==
          parse(R"({"hit": {"id": "zone", "point": [5, 2, 0], "normal": [0, 1, 0],
                            "fraction": 0.3}})"));
    engine.ok("step", R"({"ticks": 90})");
    CHECK(engine.ok("physics.contacts", R"({"id": "crate"})") ==
          parse(R"({"bodies": ["floor"], "areas": []})"));
    CHECK(engine.ok("physics.overlap", R"({"point": [0, 0.5, 0]})") ==
          parse(R"({"ids": ["crate"]})"));
    CHECK(engine.ok("physics.overlap", R"({"shape": {"shape": "sphere", "radius": 0.8},
                                           "position": [0, 0, 0]})") ==
          parse(R"({"ids": ["crate", "floor"]})"));
    CHECK(engine.ok("physics.overlap", R"({"shape": {"size": [0.2, 4, 0.2]},
                                           "position": [0, 2.8, 0], "rotation": [0, 0, 0]})") ==
          parse(R"({"ids": ["crate"]})"));
    CHECK(engine.ok("physics.gravity", R"({"ids": ["crate"]})") == parse(R"({"bodies": {
        "crate": {"gravity": [0, -9.8, 0], "linear_damp": 0.1, "angular_damp": 0.1}}})"));

    CHECK(engine
              .fails("physics.raycast", R"({"from": [0, 0, 0], "to": [1, 0]})",
                     command::code::kInvalidParams)
              .message == "/to: from and to need the same number of coordinates");
    CHECK(engine
              .fails("physics.overlap", R"({"shape": {"shape": "sphear"}, "position": [0, 0, 0]})",
                     command::code::kInvalidParams)
              .message == "/shape/shape: unknown shape \"sphear\"; did you mean \"sphere\"?");
    engine.fails("physics.overlap", R"({"shape": {"shape": "box"}, "position": [0, 0]})",
                 command::code::kInvalidParams);
    engine.fails("physics.overlap", R"({"shape": {"size": [1, 1]}, "rotation": [0, 0, 0],
                                        "position": [0, 0]})",
                 command::code::kInvalidParams);
}

TEST_CASE("physics.soft_body reports where a soft body's points are") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "floor", "components": {
            "Transform3D": {"position": [0, -0.5, 0]}, "StaticBody3D": {},
            "Collider3D": {"size": [20, 1, 20]}}}},
        {"command": "entity.create", "params": {"id": "sheet", "components": {
            "Transform3D": {"position": [0, 1, 0]}, "Model3D": {},
            "PlaneGeometry": {"size": [1, 1], "subdivide_width": 1, "subdivide_depth": 1},
            "SoftBody3D": {}}}}]})");
    CHECK(engine.ok("physics.soft_body", R"({"id": "sheet", "at": [0, 8]})") == parse(R"({
        "points": 9, "sleeping": false, "bounds": [-0.5, 1, -0.5, 1, 0, 1],
        "at": {"0": [0.5, 1, 0.5], "8": [-0.5, 1, -0.5]}})"));
    engine.ok("step", R"({"ticks": 240})");
    const json::Value rest = engine.ok("physics.soft_body", R"({"id": "sheet"})");
    CHECK(rest.find("sleeping")->as_bool());
    CHECK(rest.find("bounds")->as_array()[1].as_double() == doctest::Approx(0.0).epsilon(0.02));
    CHECK(engine
              .fails("physics.soft_body", R"({"id": "sheet", "at": [9]})",
                     command::code::kInvalidParams)
              .message == "/at/0: point 9 is out of bounds: \"sheet\" has 9 points");
    CHECK(engine.fails("physics.soft_body", R"({"id": "floor"})", command::code::kInvalidParams)
              .message == "/id: \"floor\" has no soft body: it needs a SoftBody3D and a "
                          "Model3D drawing a primitive mesh, a Cloth3D on a model or a "
                          "Cloth2D");
    engine.fails("physics.soft_body", R"({"id": "nobody"})", command::code::kNotFound);
}

TEST_CASE("physics.break breaks a Destructible3D into pieces, and undo puts it back") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "crate", "components": {
            "Transform3D": {"position": [0, 1, 0]}, "Model3D": {}, "BoxGeometry": {},
            "StaticBody3D": {}, "Collider3D": {},
            "Destructible3D": {"pieces": 4, "seed": 3, "mass": 8}}}},
        {"command": "entity.create", "params": {"id": "floor", "components": {
            "Transform3D": {}, "StaticBody3D": {}, "Collider3D": {}}}}]})");
    const json::Value before = engine.scene();
    const json::Value dry = engine.ok("physics.break", R"({"id": "crate", "dry_run": true})");
    CHECK(dry.find("dry_run")->as_bool());
    CHECK(engine.scene() == before);

    const json::Value broken =
        engine.ok("physics.break", R"({"id": "crate", "push": 2, "from": [0, 0, 0]})");
    CHECK(broken == parse(R"({"pieces": ["crate_1", "crate_2", "crate_3", "crate_4"]})"));
    CHECK(*engine
               .ok("world.query", R"({"with": ["FracturePiece3D"], "include":
        ["FracturePiece3D"], "where": [{"component": "FracturePiece3D", "field": "index",
        "value": 1}]})")
               .find("entities") == parse(R"([{"id": "crate_2", "components": {
        "FracturePiece3D": {"pieces": 4, "seed": 3, "index": 1, "lifetime": 0, "cuts": [],
        "group": "", "links": [], "anchored": false}}}])"));
    engine.ok("undo");
    CHECK(engine.scene() == before);

    CHECK(engine.fails("physics.break", R"({"id": "floor"})", command::code::kInvalidParams)
              .message == "/id: \"floor\" has no Destructible3D");
    engine.fails("physics.break", R"({"id": "nobody"})", command::code::kNotFound);
}

TEST_CASE("streaming.state lists StreamedScene3Ds and how near the sources are") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "north", "components": {
            "Transform3D": {"position": [0, 0, -300]},
            "StreamedScene3D": {"scene": "cells/north.scene.json", "size": [200, 50, 200]}}}},
        {"command": "entity.create", "params": {"id": "player", "components": {
            "Transform3D": {}, "StreamingSource3D": {}}}}]})");
    CHECK(engine.ok("streaming.state") == parse(R"({"sources": 1, "cells": [
        {"id": "north", "scene": "cells/north.scene.json", "loaded": false, "distance": 200}]})"));
    engine.ok("component.set", R"({"id": "player", "components": {
        "StreamingSource3D": {"enabled": false}}})");
    CHECK(engine.ok("streaming.state") == parse(R"({"sources": 0, "cells": [
        {"id": "north", "scene": "cells/north.scene.json", "loaded": false, "distance": null}]})"));
}

TEST_CASE("wind.sample returns the wind WindSource3Ds blow, with gusts and point wind") {
    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "breeze", "components": {
            "Transform3D": {}, "WindSource3D": {"turbulence": 0}}}},
        {"command": "entity.create", "params": {"id": "fan", "components": {
            "Transform3D": {"position": [100, 0, 0]},
            "WindSource3D": {"point_wind": true, "radius": 4, "strength": 2,
                             "min_gust_amount": 0, "max_gust_amount": 0}}}}]})");
    // The breeze blows along its -z, from 1.1 to 1.4 times its strength as gusts come and go.
    const json::Value now = engine.ok("wind.sample", R"({"points": [[0, 0, 0]]})");
    CHECK(now.find("time")->as_double() == 0.0);
    CHECK(now.find("sources")->as_int() == 2);
    const json::Array& calm = now.find("wind")->as_array()[0].as_array();
    CHECK(calm[0].as_double() == 0.0);
    CHECK(calm[1].as_double() == 0.0);
    CHECK(-calm[2].as_double() >= 5.5);
    CHECK(-calm[2].as_double() <= 7.0);
    double low = 100.0;
    double high = 0.0;
    for (int second = 0; second < 40; ++second) {
        const json::Value sample = engine.ok("wind.sample", R"({"points": [[0, 0, 0]], "time": )" +
                                                                std::to_string(second) + "}");
        const double speed = -sample.find("wind")->as_array()[0].as_array()[2].as_double();
        low = std::min(low, speed);
        high = std::max(high, speed);
    }
    CHECK(low >= 5.5);
    CHECK(high <= 7.0);
    CHECK(high - low > 0.5);
    // A gust that reaches the origin now reaches a point 5 m downwind a second later.
    const json::Value here = engine.ok("wind.sample", R"({"points": [[0, 0, 0]], "time": 3})");
    const json::Value there = engine.ok("wind.sample", R"({"points": [[0, 0, -5]], "time": 4})");
    CHECK(here.find("wind")->as_array()[0].as_array()[2].as_double() ==
          doctest::Approx(there.find("wind")->as_array()[0].as_array()[2].as_double()));
    // The fan blows away from itself, weaker further out, and not at all past its radius.
    const json::Value fan =
        engine.ok("wind.sample", R"({"points": [[102, 0, 0], [99, 0, 0], [105, 0, 0]]})");
    const json::Array& near = fan.find("wind")->as_array();
    CHECK(near[0].as_array()[0].as_double() == doctest::Approx(1.0));
    CHECK(near[1].as_array()[0].as_double() == doctest::Approx(-1.5));
    // Only the breeze reaches past the fan's radius.
    CHECK(near[2].as_array()[0].as_double() == 0.0);
    // The wind clock runs with the world's ticks.
    engine.ok("step", R"({"ticks": 60})");
    CHECK(engine.ok("wind.sample", R"({"points": [[0, 0, 0]]})").find("time")->as_double() ==
          doctest::Approx(1.0));
    engine.ok("component.set", R"({"id": "breeze", "components": {
        "WindSource3D": {"enabled": false}}})");
    CHECK(engine.ok("wind.sample", R"({"points": [[0, 0, 0]]})") ==
          parse(R"({"time": 1, "sources": 1, "wind": [[0, 0, 0]]})"));
    // In a 2D world, WindSource2Ds blow along their x axis in pixels per second.
    engine.ok("entity.create", R"({"id": "draft", "components": {
        "Transform2D": {"rotation": 1.5707964},
        "WindSource2D": {"strength": 100, "min_gust_amount": 0, "max_gust_amount": 0,
                         "turbulence": 0}}})");
    const json::Value flat = engine.ok("wind.sample", R"({"points": [[0, 0]]})");
    CHECK(flat.find("sources")->as_int() == 1);
    CHECK(flat.find("wind")->as_array()[0].as_array()[0].as_double() ==
          doctest::Approx(0.0).epsilon(0.001));
    CHECK(flat.find("wind")->as_array()[0].as_array()[1].as_double() == doctest::Approx(100.0));
    CHECK(engine
              .fails("wind.sample", R"({"points": [[0, 0], [0, 0, 0]]})",
                     command::code::kInvalidParams)
              .message == "/points/1: expected [x, y] as the first point is; ask about 2D and 3D "
                          "apart");
    engine.fails("wind.sample", R"({"points": [[0]]})", command::code::kInvalidParams);
}

TEST_CASE("wind pushes soft bodies by their drag, Area3Ds blow them, and CPU "
          "particles drift") {
    // A sheet held up by its corners, in wind blowing straight down through it.
    const auto sag = [](std::string_view extra) {
        Engine engine;
        engine.ok("batch", R"({"commands": [
            {"command": "entity.create", "params": {"id": "sheet", "components": {
                "Transform3D": {"position": [0, 2, 0]}, "Model3D": {},
                "PlaneGeometry": {"size": [1, 1], "subdivide_width": 1, "subdivide_depth": 1},
                "SoftBody3D": {"drag_coefficient": 0.5,
                               "pinned_points": [{"point": 0}, {"point": 2}, {"point": 6},
                                                 {"point": 8}]}}}}
            )" + std::string(extra) +
                               "]}");
        engine.ok("step", R"({"ticks": 120})");
        const json::Value middle = engine.ok("physics.soft_body", R"({"id": "sheet", "at": [4]})");
        return middle.find("at")->find("4")->as_array()[1].as_double();
    };
    const double still = sag("");
    const double blown = sag(R"(, {"command": "entity.create", "params": {"id": "gale",
        "components": {"Transform3D": {"rotation": [-1.5707964, 0, 0]},
                       "WindSource3D": {"strength": 30, "turbulence": 0}}}})");
    // An Zone3D's wind, from a source above it blowing down its -z.
    const double area = sag(R"(, {"command": "entity.create", "params": {"id": "vent",
        "components": {"Transform3D": {"position": [0, 4, 0], "rotation": [-1.5707964, 0, 0]}}}},
        {"command": "entity.create", "params": {"id": "draft", "components": {
            "Transform3D": {"position": [0, 2, 0]}, "Zone3D": {"wind_force_magnitude": 40,
            "wind_source_path": "vent"}, "Collider3D": {"size": [4, 4, 4]}}}})");
    CHECK(blown < still - 0.01);
    CHECK(area < still - 0.01);

    Engine engine;
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "seeds", "components": {
            "Transform3D": {}, "Emitter3D": {"amount": 1, "lifetime": 10,
                "explosiveness": 1, "gravity": [0, 0, 0], "initial_velocity_min": 0,
                "initial_velocity_max": 0, "wind_influence": 1}}}},
        {"command": "entity.create", "params": {"id": "breeze", "components": {
            "Transform3D": {"rotation": [0, -1.5707964, 0]},
            "WindSource3D": {"strength": 3, "min_gust_amount": 0, "max_gust_amount": 0,
                             "turbulence": 0}}}}]})");
    engine.ok("step", R"({"ticks": 60})");
    const json::Value seeds = engine.ok("particles.eval", R"({"id": "seeds", "list": true})");
    const json::Array& place = seeds.find("particles")->as_array()[0].find("position")->as_array();
    // A second at 3 m/s^2 along +x moves it about 1.5 m.
    CHECK(place[0].as_double() == doctest::Approx(1.5).epsilon(0.05));
    CHECK(place[2].as_double() == doctest::Approx(0.0).epsilon(0.001));

    // And 2D particles by WindSource2Ds.
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "petals", "components": {
            "Transform2D": {}, "Emitter2D": {"amount": 1, "lifetime": 10,
                "explosiveness": 1, "gravity": [0, 0], "initial_velocity_min": 0,
                "initial_velocity_max": 0, "wind_influence": 0.5}}}},
        {"command": "entity.create", "params": {"id": "draft", "components": {
            "Transform2D": {}, "WindSource2D": {"strength": 200, "min_gust_amount": 0,
                "max_gust_amount": 0, "turbulence": 0}}}}]})");
    engine.ok("step", R"({"ticks": 60})");
    const json::Value petals = engine.ok("particles.eval", R"({"id": "petals", "list": true})");
    const json::Array& drifted =
        petals.find("particles")->as_array()[0].find("position")->as_array();
    // A second at 100 px/s^2 along +x moves it about 50 px.
    CHECK(drifted[0].as_double() == doctest::Approx(50.0).epsilon(0.05));
    CHECK(drifted[1].as_double() == doctest::Approx(0.0).epsilon(0.001));
}

TEST_CASE("particles.eval counts and lists particles, as they are or after a time") {
    Engine engine;
    engine.ok("entity.create", R"({"id": "sparkler", "components": {
        "Transform2D": {"position": [100, 50]},
        "Emitter2D": {"amount": 10, "spread": 0, "gravity": [0, 0],
                           "initial_velocity_min": 100, "initial_velocity_max": 100}}})");
    CHECK(engine.ok("particles.eval", R"({"id": "sparkler"})") ==
          parse(R"({"alive": 0, "bounds": null})"));
    engine.ok("step", R"({"ticks": 45})");
    // Positions add up a float's rounding a tick at a time, which doubles leave out.
    const auto moved = [](std::string text) {
        if constexpr (std::is_same_v<slash::real_t, double>) {
            for (std::size_t at = text.find(".0001"); at != std::string::npos;
                 at = text.find(".0001")) {
                text.erase(at, 5);
            }
        }
        return parse(text);
    };
    CHECK(engine.ok("particles.eval", R"({"id": "sparkler", "list": true, "max_results": 2})") ==
          moved(R"({"alive": 8, "bounds": [105, 50, 70.0001, 0], "particles": [
              {"age": 0.75, "color": [1, 1, 1, 1], "position": [175.0001, 50], "rotation": 0,
               "scale": 1},
              {"age": 0.65, "color": [1, 1, 1, 1], "position": [165.0001, 50], "rotation": 0,
               "scale": 1}]})"));
    // A time runs the settings from the start, apart from the world, as stepping would.
    CHECK(engine.ok("particles.eval", R"({"id": "sparkler", "time": 0.75})") ==
          moved(R"({"alive": 8, "bounds": [105, 50, 70.0001, 0]})"));
    // A failed command and a dry run put back a copy of the world; the particles stay.
    engine.fails("component.set",
                 R"({"id": "sparkler", "components": {"Emitter2D": {"amount": 0}}})",
                 command::code::kInvalidParams);
    engine.ok("entity.destroy", R"({"id": "sparkler", "dry_run": true})");
    CHECK(engine.ok("particles.eval", R"({"id": "sparkler"})") ==
          moved(R"({"alive": 8, "bounds": [105, 50, 70.0001, 0]})"));

    // Particles in local coordinates are placed in the world by the entity's transform.
    engine.ok("component.set", R"({"id": "sparkler", "components": {
        "Transform2D": {"rotation": 1.5707964}, "Emitter2D": {"local_coords": true}}})");
    CHECK(engine.ok("particles.eval", R"({"id": "sparkler", "time": 0.25, "list": true,
                                          "max_results": 1})") ==
          parse(R"({"alive": 3, "bounds": [100, 55, 0, 20], "particles": [
              {"age": 0.25, "color": [1, 1, 1, 1], "position": [100, 75], "rotation": 1.5708,
               "scale": 1}]})"));

    CHECK(
        engine.fails("particles.eval", R"({"id": "sparkle"})", command::code::kNotFound).message ==
        "/id: no entity has the id \"sparkle\"; did you mean \"sparkler\"?");
    engine.ok("entity.create", R"({"id": "rock", "components": {"Transform2D": {}}})");
    CHECK(engine.fails("particles.eval", R"({"id": "rock"})", command::code::kInvalidParams)
              .message ==
          "/id: \"rock\" has no Emitter2D, GpuEmitter2D, Emitter3D or GpuEmitter3D");
    engine.fails("particles.eval", R"({"id": "sparkler", "time": -1})",
                 command::code::kInvalidParams);
}

TEST_CASE("particles.eval runs a GpuEmitter2D's steps on the CPU") {
    const std::string root = "command_gpu_particles_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/up.particles.json",
                                        R"({"format": 1, "direction": [0, -1], "spread": 0,
                                            "gravity": [0, 0], "initial_velocity_min": 60,
                                            "initial_velocity_max": 60})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "jet", "components": {
        "Transform2D": {"position": [100, 50]},
        "GpuEmitter2D": {"amount": 4, "explosiveness": 1, "fixed_fps": 0,
                           "process_material": "up.particles.json"}}})");
    CHECK(engine.ok("particles.eval", R"({"id": "jet"})") ==
          parse(R"({"alive": 0, "bounds": null})"));
    engine.ok("step", R"({"ticks": 30})");
    // White is the hue matrix's white, as its particles are.
    CHECK(engine.ok("particles.eval", R"({"id": "jet", "list": true, "max_results": 1})") ==
          parse(R"({"alive": 4, "bounds": [100, 20, 0, 0], "particles": [
              {"age": 0.5, "color": [0.999, 0.999, 1, 1], "position": [100, 20], "rotation": 0,
               "scale": 1}]})"));
    // A time runs the settings from the start, apart from the world, as stepping would.
    CHECK(engine.ok("particles.eval", R"({"id": "jet", "time": 0.5})") ==
          parse(R"({"alive": 4, "bounds": [100, 20, 0, 0]})"));
    CHECK(*engine.ok("schema.get", R"({"kind": "process_material"})").find("title") ==
          "SlashEngine particle process material");
    engine.ok("component.set", R"({"id": "jet", "components": {
        "GpuEmitter2D": {"process_material": "gone.particles.json"}}})");
    CHECK(contains(
        engine.fails("particles.eval", R"({"id": "jet"})", command::code::kInvalidArgument).message,
        "gone.particles.json"));
    std::filesystem::remove_all(root);
}

TEST_CASE("ui.layout returns where controls are and the lines labels show") {
    const std::string root = "ui_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/project.json",
                                        R"({"format": 1, "name": "UI", "version": "0.1.0",
                                            "main_scene": "main.scene.json",
                                            "window": {"width": 400, "height": 300},
                                            "ui": {"system_font_fallback": false}})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "title", "components": {
            "Widget": {"anchor_right": 1, "offset_top": 10},
            "Label": {"text": "Paused", "horizontal_alignment": "center"}}}},
        {"command": "entity.create", "params": {"id": "hint", "components": {
            "Widget": {"offset_left": 20, "offset_top": 60, "offset_right": 80,
                        "visible": false},
            "Label": {"text": "Press any key", "autowrap_mode": "word"}}}},
        {"command": "entity.create", "params": {"id": "panel", "components": {
            "Widget": {"offset_right": 100, "offset_bottom": 50, "children": ["title"],
                        "rotation": 1.5707964},
            "ColorFill": {}}}}]})");
    // The project's window is the viewport; the panel turns a quarter, so its bounds do too.
    CHECK(engine.ok("ui.layout") == parse(R"({"viewport": [400, 300], "controls": [
        {"id": "hint", "rect": [20, 60, 60, 47], "visible": false,
         "lines": ["Press", "any key"]},
        {"id": "panel", "rect": [-50, 0, 50, 100]},
        {"id": "title", "rect": [-32, 0, 22, 100], "lines": ["Paused"]}]})"));
    CHECK(engine.ok("ui.layout", R"({"ids": ["hint"], "viewport": [800, 600]})") ==
          parse(R"({"viewport": [800, 600], "controls": [
              {"id": "hint", "rect": [20, 60, 60, 47], "visible": false,
               "lines": ["Press", "any key"]}]})"));

    // Text that doesn't fit, a missing glyph and a font that doesn't load are reported.
    engine.ok("component.set", R"({"id": "hint", "components": {
        "Widget": {"visible": true, "theme_override_fonts": {"font": "missing.ttf"}},
        "Label": {"text": "Press any key \u4e00", "clip_text": true, "autowrap_mode": "off"}}})");
    json::Value hint = engine.ok("ui.layout", R"({"ids": ["hint"]})");
    CHECK(hint["controls"].as_array().at(0) == parse(R"({"id": "hint", "rect": [20, 60, 60, 22],
        "lines": ["Press any key \u4e00"], "overflow": true, "missing_glyphs": 1,
        "font_error": "asset \"missing.ttf\" could not be read: no such file"})"));

    // A child listed twice is a problem, with its JSON Pointer.
    engine.ok("component.set", R"({"id": "hint", "components": {"Widget": {
        "children": ["title"]}}})");
    CHECK(engine.ok("ui.layout", R"({"ids": ["panel"]})")["problems"] == parse(R"([
        {"id": "panel", "path": "/components/Widget/children/0",
         "message": "\"title\" is already a child of \"hint\""}])"));
    // So is a theme override its type doesn't have.
    engine.ok("component.set", R"({"id": "title", "components": {"Widget": {
        "theme_override_colors": {"font_colour": [1, 0, 0, 1]}}}})");
    CHECK(engine.ok("ui.layout", R"({"ids": ["title"]})")["problems"] == parse(R"([
        {"id": "title", "path": "/components/Widget/theme_colors/font_colour",
         "message": "Label has no colors item \"font_colour\"; did you mean \"font_color\"?"}])"));

    CHECK(engine.fails("ui.layout", R"({"ids": ["titel"]})", command::code::kNotFound).message ==
          "/ids/0: no entity has the id \"titel\"; did you mean \"title\"?");
    engine.ok("entity.create", R"({"id": "rock", "components": {"Transform2D": {}}})");
    CHECK(
        engine.fails("ui.layout", R"({"ids": ["rock"]})", command::code::kInvalidParams).message ==
        "/ids/0: \"rock\" isn't a control: it has no Widget or UI component");
    std::filesystem::remove_all(root);
}

TEST_CASE("a session applies project.json's settings again when the file changes") {
    const std::string root = "command_project_settings";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "box", "components": {
        "Transform2D": {}, "RigidBody2D": {}, "Collider2D": {}}})");
    engine.fails("input.actions", R"({"names": ["jump"]})", command::code::kInvalidParams);

    // A project.json written after the session started, as project.import writes one, takes
    // effect at the next command: its window is the viewport, its actions bind and its gravity
    // pulls.
    REQUIRE(slash::platform::write_file(root + "/project.json",
                                        R"({"format": 1, "name": "Late", "version": "0.1.0",
                                            "main_scene": "main.scene.json",
                                            "window": {"width": 400, "height": 300},
                                            "physics_2d": {"gravity": 100, "linear_damp": 0},
                                            "input": {"jump": {"events": [
                                                {"type": "key", "key": "Space"}]}}})")
                .ok());
    CHECK(engine.ok("ui.layout")["viewport"] == parse("[400, 300]"));
    CHECK(engine.ok("input.actions", R"({"names": ["jump"]})")["actions"]["jump"]["events"] ==
          parse(R"([{"key": "Space", "type": "key"}])"));
    engine.ok("step", R"({"ticks": 60})");
    const json::Value box =
        engine.ok("entity.get", R"({"id": "box", "components": ["RigidBody2D"]})");
    CHECK(box.find("components")
              ->find("RigidBody2D")
              ->find("linear_velocity")
              ->as_array()[1]
              .as_double() == doctest::Approx(100.0).epsilon(0.01));
    std::filesystem::remove_all(root);
}

TEST_CASE("ui.theme returns the theme items a control uses and where each comes from") {
    const std::string root = "ui_theme_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/ui").ok());
    REQUIRE(slash::platform::write_file(root + "/project.json",
                                        R"({"format": 1, "name": "UI", "version": "0.1.0",
                                            "main_scene": "main.scene.json",
                                            "ui": {"theme": "ui/game.theme.json"}})")
                .ok());
    REQUIRE(slash::platform::write_file(
                root + "/ui/game.theme.json",
                R"({"format": 1, "types": {"StackBox": {"constants": {"separation": 8}}}})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "box", "components": {
            "StackBox": {"vertical": true}}}},
        {"command": "entity.create", "params": {"id": "panel", "components": {
            "Widget": {"theme_override_styles": {"panel": {"corner_radius": 4}}},
            "Panel": {}}}},
        {"command": "entity.create", "params": {"id": "label", "components": {
            "Label": {"text": "Hi"}}}}]})");
    CHECK(engine.ok("ui.theme", R"({"id": "box"})") == parse(R"({"items": [
        {"item": "constants/separation", "value": 8, "from": "ui/game.theme.json"}]})"));
    CHECK(engine.ok("ui.theme", R"({"id": "panel"})") == parse(R"({"items": [
        {"item": "styles/panel", "value": {"corner_radius": 4}, "from": "override"}]})"));
    CHECK(
        engine.ok("ui.theme", R"({"id": "label", "items": ["font_sizes", "colors/font_color"]})") ==
        parse(R"({"items": [
              {"item": "colors/font_color", "value": [1.0, 1.0, 1.0, 1.0], "from": "default"},
              {"item": "font_sizes/font_size", "value": 16, "from": "default"}]})"));
    CHECK(engine
              .fails("ui.theme", R"({"id": "box", "items": ["constants/separaton"]})",
                     command::code::kInvalidParams)
              .message == "/items/0: \"box\" uses no theme item \"constants/separaton\"; did you "
                          "mean \"constants/separation\"?");
    engine.ok("entity.create", R"({"id": "rock", "components": {"Transform2D": {}}})");
    CHECK(engine.fails("ui.theme", R"({"id": "rock"})", command::code::kInvalidParams).message ==
          "/id: \"rock\" isn't a control: it has no Widget or UI component");
    std::filesystem::remove_all(root);
}

TEST_CASE("text.measure returns text's size and lines in a font") {
    Engine engine;
    CHECK(engine.ok("text.measure", R"({"text": "Hello\nHello, world"})") ==
          parse(R"({"size": [82, 44], "line_height": 22, "ascent": 17,
                    "lines": ["Hello", "Hello, world"]})"));
    CHECK(engine.ok("text.measure", R"({"text": "Hello world again", "autowrap_mode": "word",
                                        "width": 60, "font_size": 16})")["lines"] ==
          parse(R"(["Hello", "world", "again"])"));
    {
        // Characters no font has are counted, unless the machine has a font for them and the
        // project lets text use it.
        const std::string root = "measure_test_project";
        std::filesystem::remove_all(root);
        REQUIRE(slash::platform::create_directories(root).ok());
        REQUIRE(slash::platform::write_file(root + "/project.json",
                                            R"({"format": 1, "name": "M", "version": "0.1.0",
                                                "main_scene": "main.scene.json",
                                                "ui": {"system_font_fallback": false}})")
                    .ok());
        command::SessionOptions options;
        options.project_root = root;
        Engine strict(options);
        CHECK(strict.ok("text.measure", R"({"text": "\u4e00"})")["missing_glyphs"] == parse("1"));
        const json::Value any = engine.ok("text.measure", R"({"text": "\u4e00"})");
        const bool counted =
            any.find("missing_glyphs") != nullptr || any.find("system_glyphs") != nullptr;
        CHECK(counted);
        // Lines that go right to left are named: a Hebrew paragraph, or any text made to.
        json::Value hebrew =
            strict.ok("text.measure", R"({"text": "abc\n\u05e9\u05dc\u05d5\u05dd"})");
        CHECK(hebrew["rtl"] == parse("[false, true]"));
        CHECK(hebrew["missing_glyphs"] == parse("4"));
        CHECK(strict.ok("text.measure", R"({"text": "abc", "direction": "rtl"})")["rtl"] ==
              parse("true"));
        CHECK(strict.ok("text.measure", R"({"text": "abc"})").find("rtl") == nullptr);
        CHECK(strict
                  .fails("text.measure", R"({"text": "abc", "language": "arabic"})",
                         command::code::kInvalidParams)
                  .message ==
              "/language: \"arabic\" isn't a BCP 47 language tag, such as \"ar\" or \"zh-Hant\"");
        std::filesystem::remove_all(root);
    }
    CHECK(engine
              .fails("text.measure", R"({"text": "x", "autowrap_mode": "word"})",
                     command::code::kInvalidParams)
              .message == "/width: autowrap_mode needs a width to wrap to");
    CHECK(engine
              .fails("text.measure", R"({"text": "x", "font": "missing.otf"})",
                     command::code::kInvalidParams)
              .message == "/font: asset \"missing.otf\" could not be read: no such file");
    engine.fails("text.measure", R"({"text": "x", "font_size": 0})", command::code::kInvalidParams);
}

TEST_CASE("light.sample returns how lit points are, and which lights reach them") {
    const std::string root = "light_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    render::Image white;
    white.width = 4;
    white.height = 4;
    white.pixels.assign(std::size_t{4} * 4 * 4, 255);
    REQUIRE(
        slash::platform::write_file(root + "/white.png", render::encode_png(white).value()).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    // No lights and no AmbientTint2D: draws are unshaded.
    CHECK(engine.ok("light.sample", R"({"points": [[0, 0]]})") ==
          parse(R"({"lit": false, "ambient": [1, 1, 1],
                    "points": [{"color": [1, 1, 1], "lights": []}]})"));

    // A 200-pixel square lamp with shadows, and a wall to its right.
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "dark", "components": {
            "AmbientTint2D": {"color": [0.2, 0.2, 0.2, 1]}}}},
        {"command": "entity.create", "params": {"id": "lamp", "components": {
            "Transform2D": {},
            "PointLight2D": {"texture": "white.png", "texture_scale": 50,
                             "color": [1, 0.5, 0, 1], "energy": 2, "shadow_enabled": true}}}},
        {"command": "entity.create", "params": {"id": "wall", "components": {
            "Transform2D": {"position": [50, 0]},
            "Occluder2D": {"polygon": [[0, -10], [10, -10], [10, 10], [0, 10]]}}}},
        {"command": "entity.create", "params": {"id": "hero", "components": {
            "Transform2D": {"position": [0, 30]}, "Sprite2D": {"light_mask": 2}}}},
        {"command": "entity.create", "params": {"id": "empty"}}]})");
    CHECK(engine.ok("light.sample", R"({"points": [[0, 30], [80, 0], [150, 0]]})") ==
          parse(R"({"lit": true, "ambient": [0.2, 0.2, 0.2], "points": [
              {"color": [2.2, 1.2, 0.2],
               "lights": [{"id": "lamp", "color": [2, 1, 0], "shadow": 0}]},
              {"color": [0.2, 0.2, 0.2],
               "lights": [{"id": "lamp", "color": [0, 0, 0], "shadow": 1}]},
              {"color": [0.2, 0.2, 0.2], "lights": []}]})"));
    // The lamp's range_item_cull_mask is 1, so draws on light mask 2 stay dark.
    const json::Value dark = parse(R"({"lit": true, "ambient": [0.2, 0.2, 0.2],
                                       "points": [{"color": [0.2, 0.2, 0.2], "lights": []}]})");
    CHECK(engine.ok("light.sample", R"({"points": [[0, 30]], "light_mask": 2})") == dark);
    // An entity: its position and its sprite's light mask, unless given.
    CHECK(engine.ok("light.sample", R"({"id": "hero"})") == dark);
    CHECK(engine.ok("light.sample", R"({"id": "hero", "light_mask": 1})")
              .find("points")
              ->as_array()[0]
              .find("color")
              ->as_array()[0]
              .as_double() == 2.2);
    // z ranges: the lamp lights z indexes from -1024 to 1024.
    CHECK(engine.ok("light.sample", R"({"points": [[0, 30]], "z_index": 2000})") == dark);

    // A light that can't shine is left out with a warning.
    engine.ok("entity.create", R"({"id": "broken", "components": {"Transform2D": {},
        "PointLight2D": {"texture": "gone.png"}}})");
    auto result = engine.ok("light.sample", R"({"points": [[150, 0]]})");
    REQUIRE(result.find("warnings") != nullptr);
    CHECK(result.find("warnings")->as_array()[0].find("id")->as_string() == "broken");
    CHECK(
        contains(result.find("warnings")->as_array()[0].find("message")->as_string(), "gone.png"));

    auto reply = engine.fails("light.sample", "{}", command::code::kInvalidParams);
    CHECK(contains(reply.message, "give points"));
    engine.fails("light.sample", R"({"id": "hero", "points": [[0, 0]]})",
                 command::code::kInvalidParams);
    reply = engine.fails("light.sample", R"({"id": "hreo"})", command::code::kNotFound);
    CHECK(contains(reply.message, "did you mean \"hero\""));
    reply = engine.fails("light.sample", R"({"id": "empty"})", command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"empty\" has no Transform2D");
    engine.fails("light.sample", R"({"points": []})", command::code::kInvalidParams);
    engine.fails("light.sample", R"({"points": [[0, 0]], "light_mask": -1})",
                 command::code::kInvalidParams);
    std::filesystem::remove_all(root);
}

TEST_CASE("lighting.check measures a 3D frame's exposure and what each light lights") {
    const std::string root = "command_lighting_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/project.json", R"({"format": 1,
        "name": "Lighting", "main_scene": "main.scene.json", "version": "1.0.0",
        "window": {"width": 64, "height": 36}})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    // Nothing 3D to look at.
    CHECK(engine.fails("lighting.check", "{}", command::code::kInvalidParams).message ==
          "the frame draws no 3D meshes and has no 2D lights; lighting.check looks at a 3D world "
          "through its current Camera3D or a 2D one's lights");

    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "camera", "components": {
            "Camera3D": {"current": true},
            "Transform3D": {"position": [0, 2, 5], "rotation": [-0.35, 0, 0]}}}},
        {"command": "entity.create", "params": {"id": "ground", "components": {
            "Model3D": {}, "PlaneGeometry": {"size": [20, 20]},
            "Surface3D": {"albedo_color": [0.6, 0.6, 0.6, 1]}, "Transform3D": {}}}},
        {"command": "entity.create", "params": {"id": "sun", "components": {
            "SunLight3D": {}, "Transform3D": {"rotation": [-0.9, 0.3, 0]}}}},
        {"command": "entity.create", "params": {"id": "far", "components": {
            "PointLight3D": {"omni_range": 1}, "Transform3D": {"position": [0, 1, -40]}}}},
        {"command": "entity.create", "params": {"id": "blaze", "components": {
            "PointLight3D": {"light_energy": 60, "omni_range": 4},
            "Transform3D": {"position": [0, 0.5, 1]}}}}]})");
    json::Value checked = engine.ok("lighting.check", R"({"scale": 1})");
    CHECK(checked["size"] == parse("[64, 36]"));
    CHECK(checked["exposure"]["clipped"].as_double() > 0.05);
    std::vector<std::string> kinds;
    for (json::Value& found : checked["problems"].as_array()) {
        kinds.push_back(found["kind"].as_string() +
                        (found.find("id") != nullptr ? ":" + found["id"].as_string() : ""));
    }
    // The blaze and the sun together clip the ground under the blaze, so taking either away
    // brings it back.
    CHECK(kinds ==
          std::vector<std::string>{"overexposed", "clips:blaze", "unlit:far", "clips:sun"});
    // The lights in ID order, each measured without the others taken away.
    json::Array lights = checked["lights"].as_array();
    REQUIRE(lights.size() == 3);
    CHECK(lights[0]["id"] == "blaze");
    CHECK(lights[1]["id"] == "far");
    CHECK(lights[1]["lit"].as_double() == 0.0);
    CHECK(lights[2]["id"] == "sun");
    CHECK(lights[2]["lit"].as_double() > 0.3);
    // The check puts the lights back and changes nothing to undo.
    CHECK(engine.ok(
              "entity.get",
              R"({"id": "blaze", "components": ["PointLight3D"]})")["components"]["PointLight3D"]
                                                                   ["light_energy"] == 60);
    engine.ok("undo");
    CHECK(engine.fails("entity.get", R"({"id": "blaze"})", command::code::kNotFound)
              .message.starts_with("/id"));

    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "camera", "components": {
            "Camera3D": {"current": true},
            "Transform3D": {"position": [0, 2, 5], "rotation": [-0.35, 0, 0]}}}},
        {"command": "entity.create", "params": {"id": "ground", "components": {
            "Model3D": {}, "PlaneGeometry": {"size": [20, 20]}, "Transform3D": {}}}},
        {"command": "entity.create", "params": {"id": "sun", "components": {
            "SunLight3D": {}, "Transform3D": {"rotation": [-0.9, 0.3, 0]}}}}]})");
    // Exposure alone draws once, and a misspelled light gets a "did you mean".
    json::Value alone = engine.ok("lighting.check", R"({"lights": false, "scale": 0.5})");
    CHECK(alone.find("lights") == nullptr);
    CHECK(alone["size"] == parse("[32, 18]"));
    CHECK(engine.fails("lighting.check", R"({"ids": ["son"]})", command::code::kNotFound).message ==
          "/ids/0: no light that shines has the id \"son\"; did you mean "
          "\"sun\"?");
    std::filesystem::remove_all(root);
}

TEST_CASE("frame.capture draws the window on the CPU and returns pixels, a PNG or a file") {
    const std::string root = "command_capture_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/project.json", R"({"format": 1, "name": "Capture",
        "main_scene": "main.scene.json", "version": "1.0.0", "window": {"width": 160, "height": 90},
        "rendering": {"clear_color": [0, 0, 0.5, 1]}})")
                .ok());
    render::Image white;
    white.width = 4;
    white.height = 4;
    white.pixels.assign(std::size_t{4} * 4 * 4, 255);
    REQUIRE(
        slash::platform::write_file(root + "/white.png", render::encode_png(white).value()).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    // An empty world is the project's clear color.
    CHECK(engine.ok("frame.capture", R"({"points": [[0, 0]]})") ==
          parse(R"({"width": 160, "height": 90, "drawn": {}, "colors": [[0, 0, 0.502, 1]]})"));

    // A red 40-pixel square around (40, 30), and a label's background.
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "box", "components": {
            "Transform2D": {"position": [40, 30], "scale": [10, 10]},
            "Sprite2D": {"texture": "white.png", "modulate": [1, 0, 0, 1]}}}},
        {"command": "entity.create", "params": {"id": "bar", "components": {
            "Widget": {"offset_left": 100, "offset_top": 60, "offset_right": 160,
                        "offset_bottom": 90},
            "ColorFill": {"color": [0, 1, 0, 0.5]}}}}]})");
    CHECK(engine.ok("frame.capture", R"({"points": [[40, 30], [20, 10], [59.5, 49.5], [60, 50],
                                                     [130, 80]]})") ==
          parse(R"({"width": 160, "height": 90, "drawn": {"sprites": 1, "controls": 1},
                    "colors": [[1, 0, 0, 1], [1, 0, 0, 1], [1, 0, 0, 1], [0, 0, 0.502, 1],
                               [0, 0.502, 0.251, 1]]})"));

    // A region crops, and scale sizes the image; points stay window pixels.
    CHECK(engine.ok("frame.capture", R"({"region": [20, 10, 50, 40], "scale": 0.5,
                                         "points": [[65, 45]]})") ==
          parse(R"({"width": 25, "height": 20, "drawn": {"sprites": 1, "controls": 1},
                    "colors": [[0, 0, 0.502, 1]]})"));

    // "image" returns the PNG as base64; MCP clients get it as an image.
    const json::Value image =
        engine.ok("frame.capture", R"({"image": true, "region": [20, 10, 40, 40]})");
    CHECK(image.find("png")->as_string().starts_with("iVBORw0KGgo"));

    // "path" writes the PNG.
    CHECK(
        *engine.ok("frame.capture", R"({"path": "shots/frame.png", "scale": 0.25})").find("path") ==
        parse(R"("shots/frame.png")"));
    const auto png = slash::platform::read_file(root + "/shots/frame.png");
    REQUIRE(png.ok());
    const auto decoded = render::decode_image(png.value());
    REQUIRE(decoded.ok());
    CHECK(decoded.value().width == 40);
    CHECK(decoded.value().height == 23);

    const auto outside = engine.fails("frame.capture", R"({"points": [[0, 0], [160, 0]]})",
                                      command::code::kInvalidArgument);
    CHECK(outside.message == "/points/1: outside the 160x90 window");
    engine.fails("frame.capture", R"({"region": [100, 50, 80, 10]})",
                 command::code::kInvalidArgument);
    engine.fails("frame.capture", R"({"path": "frame.jpg"})", command::code::kInvalidArgument);
    engine.fails("frame.capture", R"({"scale": 8})", command::code::kInvalidParams);
    // Path tracing is for the 3D world; a frame with none has no paths to add up.
    CHECK(engine.ok("frame.capture", R"({"points": [[0, 0]], "path_trace": {"samples": 4}})")
              .find("path_samples")
              ->as_int() == 0);
    engine.fails("frame.capture", R"({"path_trace": {"samples": 0}})",
                 command::code::kInvalidParams);
    engine.fails("frame.capture", R"({"path_trace": {"bounces": 33}})",
                 command::code::kInvalidParams);

    // Writing a capture needs the filesystem capability.
    options.capabilities = {Capability::Read};
    Engine reader(options);
    reader.fails("frame.capture", R"({"path": "x.png"})", command::code::kPermissionDenied);
    CHECK(reader.ok("frame.capture").find("width")->as_int() == 160);
}

TEST_CASE("animation.eval returns the values an animation's tracks set, and step plays them") {
    const std::string root = "animation_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/hero.anim.json", R"({
      "animations": {
        "bob": {"length": 1, "loop": "linear", "tracks": [
          {"path": "Transform2D/position/y", "interpolation": "cubic",
           "keys": [{"time": 0, "value": 0}, {"time": 0.5, "value": -8}]},
          {"path": "Sprite2D/frame", "keys": [{"time": 0, "value": 0}, {"time": 0.5, "value": 1}]},
          {"event": "footstep", "keys": [{"time": 0.5, "data": {"foot": "left"}}]}]},
        "fade": {"length": 0.5, "tracks": [
          {"path": "Sprite2D/modulate/a", "keys": [{"time": 0, "value": 1}, {"time": 0.5, "value": 0}]},
          {"target": "shadow", "path": "Sprite2D/modulate/a",
           "keys": [{"time": 0, "value": 0.5}, {"time": 0.5, "value": 0}]},
          {"path": "Health/current", "keys": [{"time": 0, "value": 10}]}]}
      },
      "format": 1
    })")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "hero", "components": {"Transform2D": {},
        "Animator": {"library": "hero.anim.json", "animation": "bob"}}})");
    engine.ok("entity.create", R"({"id": "empty", "components": {"Transform2D": {}}})");

    // An entity's player: its library and animation. Values are rounded to four decimals.
    CHECK(engine.ok("animation.eval", R"({"id": "hero", "times": [0, 0.125, 0.25, 0.5]})") ==
          parse(R"({"length": 1, "loop": "linear", "tracks": {
                      "Sprite2D/frame": [0, 0, 0, 1],
                      "Transform2D/position/y": [0, -1.25, -4, -8]}})"));
    // Another animation from its library, and only some tracks.
    CHECK(engine.ok("animation.eval", R"({"id": "hero", "animation": "fade", "times": [0.125],
                                          "tracks": ["Sprite2D/modulate/a"]})") ==
          parse(R"({"length": 0.5, "loop": "none", "tracks": {"Sprite2D/modulate/a": [0.75]}})"));
    // A track with a target is named after it as "Node:property".
    CHECK(engine.ok("animation.eval", R"({"path": "hero.anim.json", "animation": "fade",
                                          "times": [0.5]})") ==
          parse(R"({"length": 0.5, "loop": "none",
                    "tracks": {"Health/current": [10], "Sprite2D/modulate/a": [0],
                               "shadow:Sprite2D/modulate/a": [0]}})"));
    CHECK(engine.ok("animation.eval", R"({"id": "hero", "animation": "fade", "times": [0.25],
                                          "tracks": ["shadow:Sprite2D/modulate/a"]})") ==
          parse(R"({"length": 0.5, "loop": "none",
                    "tracks": {"shadow:Sprite2D/modulate/a": [0.25]}})"));

    // Node tracks come back under nodes, by node and what they move: rotations as Euler angles.
    REQUIRE(slash::platform::write_file(root + "/arm.anim.json", R"({"format": 1, "animations": {
        "wave": {"length": 1, "tracks": [
          {"node": "Lower", "property": "rotation",
           "keys": [{"time": 0, "value": [0, 0, 0]}, {"time": 1, "value": [0, 0, 1]}]},
          {"node": "Lower", "property": "position", "interpolation": "nearest",
           "keys": [{"time": 0, "value": [0, 1, 0]}, {"time": 0.5, "value": [0, 2, 0]}]},
          {"path": "Transform3D/visible", "keys": [{"time": 0, "value": true}]}]}}})")
                .ok());
    CHECK(engine.ok("animation.eval", R"({"path": "arm.anim.json", "animation": "wave",
                                          "times": [0.5]})") ==
          parse(R"({"length": 1, "loop": "none", "tracks": {"Transform3D/visible": [true]},
                    "nodes": {"Lower": {"position": [[0, 2, 0]], "rotation": [[0, 0, 0.5]]}}})"));
    CHECK(engine.ok("animation.eval", R"({"path": "arm.anim.json", "animation": "wave",
                                          "times": [0.25], "tracks": ["Lower"]})") ==
          parse(R"({"length": 1, "loop": "none", "tracks": {},
                    "nodes": {"Lower": {"position": [[0, 1, 0]], "rotation": [[0, 0, 0.25]]}}})"));

    // step plays it: the frame jumps at its key and the event fires as playback passes it.
    engine.ok("events.subscribe");
    CHECK(engine.ok("step", R"({"ticks": 31})").find("tick")->as_int() == 31);
    const json::Value hero = engine.ok("entity.get", R"({"id": "hero"})");
    CHECK(hero.find("components")->find("Sprite2D")->find("frame")->as_int() == 1);
    CHECK(
        hero.find("components")->find("Transform2D")->find("position")->as_array()[1].as_double() ==
        doctest::Approx(-8.0).epsilon(0.01));
    const json::Value events = engine.ok("events.read", R"({"subscription": "events_1"})");
    REQUIRE(events.find("events")->size() == 2);
    CHECK(events.find("events")->as_array()[0] ==
          parse(R"({"data": {"foot": "left"}, "id": "hero", "kind": "footstep", "seq": 1,
                    "tick": 29})"));

    auto reply = engine.fails("animation.eval", R"({"times": [0]})", command::code::kInvalidParams);
    CHECK(contains(reply.message, "give id"));
    reply = engine.fails("animation.eval", R"({"id": "empty", "times": [0]})",
                         command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"empty\" has no Animator");
    reply = engine.fails("animation.eval", R"({"id": "hero", "animation": "bop", "times": [0]})",
                         command::code::kNotFound);
    CHECK(reply.message == "/animation: hero.anim.json has no animation \"bop\"; did you mean "
                           "\"bob\"?");
    reply = engine.fails("animation.eval", R"({"path": "hero.anim.json", "times": [0]})",
                         command::code::kInvalidParams);
    CHECK(reply.message ==
          "/animation: name one of hero.anim.json's animations: \"bob\", \"fade\"");
    reply = engine.fails("animation.eval", R"({"id": "hero", "times": [0.5, 2]})",
                         command::code::kInvalidParams);
    CHECK(reply.message == "/times/1: 2 is past the animation's length, 1");
    reply = engine.fails("animation.eval", R"({"id": "hero", "times": [0],
                                              "tracks": ["Sprite2D/fram"]})",
                         command::code::kNotFound);
    CHECK(reply.message == "/tracks/0: bob has no value or node track \"Sprite2D/fram\"; did "
                           "you mean \"Sprite2D/frame\"?");
    reply = engine.fails("animation.eval", R"({"path": "gone.anim.json", "animation": "a",
                                              "times": [0]})",
                         command::code::kNotFound);
    CHECK(reply.data.find("path")->as_string() == "/path");
    engine.fails("animation.eval", R"({"id": "hero", "times": []})", command::code::kInvalidParams);
    std::filesystem::remove_all(root);
}

TEST_CASE("animation.seek moves a cinematic to a time or marker and sets its shot at once") {
    const std::string root = "animation_seek_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/door.anim.json", R"({"format": 1, "animations": {
        "open": {"length": 2, "tracks": [{"path": "Transform3D/rotation/y",
          "keys": [{"time": 0, "value": 0}, {"time": 2, "value": 1.5}]}]}}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/intro.anim.json", R"({"format": 1, "animations": {
        "intro": {"length": 6, "markers": {"close_up": 4}, "tracks": [
          {"type": "bezier", "target": "wide", "path": "Camera3D/fov",
           "keys": [{"time": 0, "value": 70, "out": [1, 0]}, {"time": 4, "value": 50}]},
          {"target": "close", "path": "Camera3D/current", "keys": [{"time": 4, "value": true}]},
          {"type": "animation", "target": "door", "keys": [{"time": 3, "animation": "open"}]}
        ]}}})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "wide", "components": {"Camera3D": {"current": true}}})");
    engine.ok("entity.create", R"({"id": "close", "components": {"Camera3D": {}}})");
    engine.ok("entity.create", R"({"id": "door", "components": {"Transform3D": {},
        "Animator": {"library": "door.anim.json", "playing": false}}})");
    engine.ok("entity.create", R"({"id": "director", "components": {"Animator": {
        "library": "intro.anim.json", "animation": "intro", "playing": false,
        "targets": {"wide": "wide", "close": "close", "door": "door"}}}})");

    CHECK(engine.ok("animation.seek", R"({"id": "director", "marker": "close_up"})") ==
          parse(R"({"animation": "intro", "time": 4})"));
    const auto field = [&](std::string_view id, std::string_view component, std::string_view name) {
        const json::Value entity = engine.ok("entity.get", R"({"id": ")" + std::string(id) + "\"}");
        return *entity.find("components")->find(component)->find(name);
    };
    // The cut to the close camera, the dolly's end and the door a second into opening.
    CHECK(field("close", "Camera3D", "current").as_bool());
    CHECK_FALSE(field("wide", "Camera3D", "current").as_bool());
    CHECK(field("wide", "Camera3D", "fov").as_double() == doctest::Approx(50.0));
    CHECK(field("door", "Animator", "time").as_double() == 1.0);
    CHECK(field("door", "Transform3D", "rotation").as_array()[1].as_double() ==
          doctest::Approx(0.75));
    // Undo takes it all back.
    engine.ok("undo");
    CHECK(field("wide", "Camera3D", "current").as_bool());

    auto reply = engine.fails("animation.seek", R"({"id": "director", "marker": "closeup"})",
                              command::code::kNotFound);
    CHECK(reply.message == "/marker: intro has no marker \"closeup\"; did you mean \"close_up\"?");
    reply = engine.fails("animation.seek", R"({"id": "director", "time": 7})",
                         command::code::kInvalidParams);
    CHECK(reply.message == "/time: 7 is past the animation's length, 6");
    reply = engine.fails("animation.seek", R"({"id": "director"})", command::code::kInvalidParams);
    CHECK(reply.message == ": give time (seconds) or marker");
    reply = engine.fails("animation.seek", R"({"id": "door", "time": 1, "animation": "opne"})",
                         command::code::kNotFound);
    CHECK(reply.message ==
          "/animation: door.anim.json has no animation \"opne\"; did you mean \"open\"?");
    std::filesystem::remove_all(root);
}

TEST_CASE("animation.tree lists a tree's parameters and animation.set_parameters checks and sets "
          "them") {
    const std::string root = "animation_tree_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/hero.anim.json", R"({"format": 1, "animations": {
        "RESET": {"length": 1, "tracks": [{"path": "Transform2D/position/x",
                                           "keys": [{"time": 0, "value": 0}]}]},
        "walk": {"length": 1, "loop": "linear", "tracks": [{"path": "Transform2D/position/x",
            "keys": [{"time": 0, "value": 0}, {"time": 1, "value": 10}]}]},
        "wave": {"length": 0.5, "tracks": [{"path": "Transform2D/position/y",
            "keys": [{"time": 0, "value": 5}]}]}}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/hero.animtree.json", R"({"format": 1,
        "root": {"type": "BlendTree", "nodes": {
            "walk": {"type": "Animation", "animation": "walk"},
            "wave": {"type": "Animation", "animation": "wave"},
            "speed": {"type": "TimeScale", "inputs": {"in": "walk"}},
            "shot": {"type": "OneShot", "inputs": {"in": "speed", "shot": "wave"}}},
        "output": "shot"}})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "hero", "components": {"Transform2D": {},
        "AnimationGraph": {"tree_root": "hero.animtree.json", "libraries": {"": "hero.anim.json"}}}})");
    engine.ok("entity.create", R"({"id": "empty", "components": {"Transform2D": {}}})");

    // A file's parameters: what callers set, with defaults and docs.
    const json::Value file = engine.ok("animation.tree", R"({"path": "hero.animtree.json"})");
    CHECK(*file.find("parameters") == parse(R"({
        "shot/request": {"default": "none",
            "doc": "\"fire\" plays the shot, \"abort\" stops it, \"fade_out\" fades it out; the tree sets it back to \"none\"."},
        "speed/scale": {"default": 1.0,
            "doc": "How fast its input plays; negative plays backward."}})"));
    CHECK(file.find("state") == nullptr);

    // An entity's: their values, the state the tree keeps and what plays.
    CHECK(engine.ok("animation.set_parameters", R"({"id": "hero", "parameters": {
              "speed/scale": 2}})") == parse(R"({"id": "hero", "changed": {"speed/scale": 2}})"));
    engine.ok("step", R"({"ticks": 2})");
    json::Value tree = engine.ok("animation.tree", R"({"id": "hero"})");
    CHECK(*tree.find("parameters")->find("speed/scale")->find("value") == parse("2"));
    CHECK(*tree.find("playing") ==
          parse(R"([{"animation": "walk", "time": 0.0333, "weight": 1}])"));
    CHECK_FALSE(tree.find("state")->find("shot/active")->as_bool());
    CHECK(tree.find("invalid") == nullptr);
    // The tree acts on a request and sets it back.
    engine.ok("animation.set_parameters",
              R"({"id": "hero", "parameters": {"shot/request": "fire"}})");
    engine.ok("step");
    tree = engine.ok("animation.tree", R"({"id": "hero"})");
    CHECK(*tree.find("parameters")->find("shot/request")->find("value") == parse(R"("none")"));
    CHECK(tree.find("state")->find("shot/active")->as_bool());
    CHECK(*tree.find("playing") == parse(R"([{"animation": "walk", "time": 0.0333, "weight": 0},
                                             {"animation": "wave", "time": 0, "weight": 1}])"));
    // Setting a value it already has changes nothing; null resets one to its default.
    CHECK(
        *engine
             .ok("animation.set_parameters", R"({"id": "hero", "parameters": {"speed/scale": 2}})")
             .find("changed") == parse("{}"));
    CHECK(*engine
               .ok("animation.set_parameters",
                   R"({"id": "hero", "parameters": {"speed/scale": null}})")
               .find("changed") == parse(R"({"speed/scale": null})"));

    auto reply = engine.fails("animation.set_parameters",
                              R"({"id": "hero", "parameters": {"speed/scal": 1}})",
                              command::code::kNotFound);
    CHECK(reply.message ==
          "/parameters/speed~1scal: the tree has no parameter \"speed/scal\"; did you mean "
          "\"speed/scale\"?");
    reply =
        engine.fails("animation.set_parameters",
                     R"({"id": "hero", "parameters": {"speed/scale": 3, "shot/request": "go"}})",
                     command::code::kInvalidParams);
    CHECK(reply.message ==
          R"(/parameters/shot~1request: expected "none", "fire", "abort" or "fade_out")");
    // A bad value changes nothing, the good ones included.
    CHECK(engine.ok("animation.tree", R"({"id": "hero"})")
              .find("parameters")
              ->find("speed/scale")
              ->find("value")
              ->as_double() == 1.0);
    reply = engine.fails("animation.set_parameters",
                         R"({"id": "hero", "parameters": {"shot/active": true}})",
                         command::code::kInvalidParams);
    CHECK(reply.message ==
          "/parameters/shot~1active: \"shot/active\" is set by the tree as it plays, not by "
          "callers");
    reply = engine.fails("animation.tree", R"({"id": "empty"})", command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"empty\" has no AnimationGraph");
    reply = engine.fails("animation.tree", "{}", command::code::kInvalidParams);
    CHECK(contains(reply.message, "give id"));
    engine.fails("animation.set_parameters", R"({"id": "hero", "parameters": {}})",
                 command::code::kInvalidParams);
    std::filesystem::remove_all(root);
}

namespace {

// A tile set whose grass tiles match by side: water at 0,0, and grass at column 1 + the sides
// facing water (1 n, 2 e, 4 s, 8 w), named for them, as "grass_ns".
std::string sides_tileset() {
    std::string tiles = R"("0,0": {"name": "water", "terrain": "water"})";
    for (int mask = 0; mask < 16; ++mask) {
        std::string name = "grass";
        std::string peering;
        for (int side = 0; side < 4; ++side) {
            if ((mask & (1 << side)) != 0) {
                const std::string letter(1, "nesw"[side]);
                name += (name == "grass" ? "_" : "") + letter;
                peering += (peering.empty() ? "" : ", ") + ("\"" + letter + "\": \"water\"");
            }
        }
        tiles += ", \"" + std::to_string(mask + 1) + ",0\": {\"name\": \"" + name +
                 R"(", "terrain": "grass", "peering": {)" + peering + "}}";
    }
    return R"({"format": 1, "terrain_sets": {"ground": {"mode": "match_sides",
        "terrains": ["grass", "water"]}}, "sources": {"ground": {"texture": "ground.png",
        "tiles": {)" +
           tiles + "}}}}";
}

} // namespace

TEST_CASE("tilemap commands set, paint and read a TileLayer2D's cells") {
    const std::string root = "tilemap_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/ground.tileset.json", sides_tileset()).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "map", "components": {
        "TileLayer2D": {"tile_set": "ground.tileset.json"}}})");
    engine.ok("entity.create", R"({"id": "empty", "components": {"Transform2D": {}}})");

    // Painting grass in empty space draws its edges, as if water were all around.
    CHECK(
        engine.ok("tilemap.paint", R"({"id": "map", "rect": [0, 0, 3, 1], "terrain": "grass"})") ==
        parse(R"({"id": "map", "changed": 3})"));
    CHECK(engine.ok("tilemap.get", R"({"id": "map"})") ==
          parse(R"({"origin": [0, 0], "legend": {"G": "grass_ns", "a": "grass_nes",
                    "g": "grass_nsw"}, "rows": ["gGa"]})"));
    // Water below joins up: the grass keeps its edges, now facing water.
    CHECK(engine.ok("tilemap.paint", R"({"id": "map", "cells": [[0, 1], [1, 1], [2, 1]],
                                         "terrain": "water"})") ==
          parse(R"({"id": "map", "changed": 3})"));
    // Grass over the middle water cell turns its neighbors.
    CHECK(engine.ok("tilemap.paint", R"({"id": "map", "cells": [[1, 1]], "terrain": "grass"})") ==
          parse(R"({"id": "map", "changed": 2})"));
    CHECK(engine.ok("tilemap.get", R"({"id": "map"})") ==
          parse(R"({"origin": [0, 0], "legend": {"G": "grass_n", "a": "grass_nes",
                    "b": "grass_esw", "g": "grass_nsw", "w": "water"}, "rows": ["gGa", "wbw"]})"));

    // tilemap.set places one tile, by name or source and grid cell, or erases with null.
    CHECK(engine.ok("tilemap.set", R"({"id": "map", "cells": [[4, -1]], "tile": "ground:1,0"})") ==
          parse(R"({"id": "map", "changed": 1})"));
    CHECK(engine.ok("tilemap.set", R"({"id": "map", "rect": [0, 1, 3, 1], "tile": null})") ==
          parse(R"({"id": "map", "changed": 3})"));
    CHECK(engine.ok("tilemap.get", R"({"id": "map"})") ==
          parse(R"({"origin": [0, -1], "legend": {"G": "grass_n", "a": "grass_nes",
                    "c": "grass", "g": "grass_nsw"}, "rows": ["....c", "gGa"]})"));
    // A window of the layer, in the layer's own keys.
    CHECK(engine.ok("tilemap.get", R"({"id": "map", "rect": [1, -1, 4, 3]})") ==
          parse(R"({"origin": [1, -1], "legend": {"G": "grass_n", "a": "grass_nes",
                    "c": "grass"}, "rows": ["...c", "Ga", ""]})"));

    // Each edit is one undo step, and a dry run changes nothing.
    engine.ok("undo");
    CHECK(engine.ok("tilemap.get", R"({"id": "map", "rect": [0, 1, 3, 1]})")
              .find("rows")
              ->as_array()
              .at(0) == "wbw");
    CHECK(engine.ok("tilemap.set", R"({"id": "map", "cells": [[4, -1]], "tile": "grass"})") ==
          parse(R"({"id": "map", "changed": 0})"));
    engine.ok("tilemap.paint", R"({"id": "map", "rect": [0, 0, 3, 2], "terrain": null,
                                   "dry_run": true})");
    CHECK(engine.ok("tilemap.get", R"({"id": "map"})").find("rows")->size() == 3);

    auto reply = engine.fails("tilemap.set", R"({"id": "nobody", "cells": [[0, 0]], "tile": null})",
                              command::code::kNotFound);
    CHECK(reply.message == "/id: no entity has the id \"nobody\"");
    reply = engine.fails("tilemap.get", R"({"id": "empty"})", command::code::kInvalidParams);
    CHECK(reply.message == "/id: \"empty\" has no TileLayer2D");
    reply = engine.fails("tilemap.set", R"({"id": "map", "cells": [[0, 0]], "tile": "gras"})",
                         command::code::kNotFound);
    CHECK(reply.message ==
          "/tile: the tile set has no tile named \"gras\"; did you mean \"grass\"?");
    reply = engine.fails("tilemap.paint", R"({"id": "map", "cells": [[0, 0]], "terrain": "watr"})",
                         command::code::kNotFound);
    CHECK(reply.message ==
          "/terrain: the tile set has no terrain \"watr\"; did you mean \"water\"?");
    reply = engine.fails("tilemap.paint", R"({"id": "map", "terrain": "water"})",
                         command::code::kInvalidParams);
    CHECK(contains(reply.message, "give cells"));
    reply = engine.fails("tilemap.set", R"({"id": "map", "rect": [0, 0, 300, 300], "tile": null})",
                         command::code::kInvalidParams);
    CHECK(reply.message == "/rect: covers 90000 cells; the most is 65536");
    engine.fails("tilemap.set", R"({"id": "map", "cells": [[0, 40000]], "tile": null})",
                 command::code::kInvalidParams);
    engine.ok("component.set", R"({"id": "map", "components": {"TileLayer2D": {"rows": ["q"]}}})");
    reply = engine.fails("tilemap.get", R"({"id": "map"})", command::code::kInvalidArgument);
    CHECK(reply.message == "/id: \"map\"'s TileLayer2D/rows/0: column 0: \"q\" is not in the "
                           "legend");
    std::filesystem::remove_all(root);
}

TEST_CASE("tilemap.generate fills a TileLayer2D from noise by bands") {
    const std::string root = "tilemap_generate_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/ground.tileset.json", sides_tileset()).ok());
    REQUIRE(slash::platform::write_file(root + "/islands.texture.json", R"({"format": 1,
        "type": "noise", "invert": true, "noise": {"frequency": 0.2}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/sky.texture.json", R"({"format": 1,
        "type": "gradient_1d"})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "map", "components": {
        "TileLayer2D": {"tile_set": "ground.tileset.json"}}})");
    const auto water_cells = [&] {
        std::string cells;
        for (int row = 0; row < 8; ++row) {
            for (int column = 0; column < 8; ++column) {
                cells += (cells.empty() ? "" : ", ") +
                         ("[" + std::to_string(column) + ", " + std::to_string(row) + "]");
            }
        }
        const json::Value got =
            engine.ok("tilemap.get", R"({"id": "map", "cells": [)" + cells + "]}");
        std::vector<std::string> water;
        for (const json::Value& cell : got.find("cells")->as_array()) {
            if (cell.find("tile")->is_string() && cell.find("tile")->as_string() == "water") {
                water.push_back(
                    slash::json::write(*cell.find("cell"), slash::json::Style::Compact));
            }
        }
        return water;
    };

    // Each cell takes the band its noise is in; terrains are painted so edges connect.
    const json::Value filled = engine.ok("tilemap.generate", R"({"id": "map", "rect": [0, 0, 8, 8],
        "noise": {"frequency": 0.2}, "bands": [{"below": 0.5, "terrain": "water"},
                                               {"terrain": "grass"}]})");
    CHECK(filled.find("changed")->as_int() == 64);
    const json::Array& counts = filled.find("bands")->as_array();
    REQUIRE(counts.size() == 2);
    const std::int64_t water = counts[0].as_int();
    CHECK(water > 8);
    CHECK(water < 56);
    CHECK(water + counts[1].as_int() == 64);
    const std::vector<std::string> first = water_cells();
    CHECK(static_cast<std::int64_t>(first.size()) == water);
    // The same noise gives the same cells.
    CHECK(*engine
               .ok("tilemap.generate", R"({"id": "map", "rect": [0, 0, 8, 8],
        "noise": {"frequency": 0.2}, "bands": [{"below": 0.5, "terrain": "water"},
                                               {"terrain": "grass"}]})")
               .find("changed") == parse("0"));
    // A noise texture's file brings its noise and inverts it as it says, so water and land
    // swap but for the cells right at the middle.
    engine.ok("tilemap.generate", R"({"id": "map", "rect": [0, 0, 8, 8],
        "noise": "islands.texture.json", "bands": [{"below": 0.5, "terrain": "water"},
                                                   {"terrain": "grass"}]})");
    const std::vector<std::string> inverted = water_cells();
    std::size_t both = 0;
    for (const std::string& cell : inverted) {
        both += static_cast<std::size_t>(std::ranges::count(first, cell));
    }
    CHECK(both <= 1);
    CHECK(inverted.size() + first.size() >= 63);
    // Tile bands set a tile or erase; cells over every band's below keep what they have.
    const json::Value erased = engine.ok("tilemap.generate", R"({"id": "map", "rect": [0, 0, 8, 8],
        "noise": {"frequency": 0.2}, "bands": [{"below": 0.5, "tile": null}]})");
    CHECK(erased.find("bands")->as_array()[0].as_int() == water);
    CHECK(erased.find("changed")->as_int() == water);

    auto reply = engine.fails("tilemap.generate", R"({"id": "map", "rect": [0, 0, 2, 2],
        "noise": {}, "bands": [{"below": 0.6, "terrain": "water"},
                               {"below": 0.4, "terrain": "grass"}]})",
                              command::code::kInvalidParams);
    CHECK(reply.message ==
          "/bands/1/below: bands go from low to high: this is not above the band before's");
    reply = engine.fails("tilemap.generate", R"({"id": "map", "rect": [0, 0, 2, 2],
        "noise": {}, "bands": [{"terrain": "water"}, {"terrain": "grass"}]})",
                         command::code::kInvalidParams);
    CHECK(reply.message == "/bands/0: only the last band may leave out below, taking the rest");
    reply = engine.fails("tilemap.generate", R"({"id": "map", "rect": [0, 0, 2, 2],
        "noise": {}, "bands": [{"terrain": "watr"}]})",
                         command::code::kNotFound);
    CHECK(reply.message ==
          "/bands/0/terrain: the tile set has no terrain \"watr\"; did you mean \"water\"?");
    reply = engine.fails("tilemap.generate", R"({"id": "map", "rect": [0, 0, 2, 2],
        "noise": {}, "bands": [{"below": 0.5}]})",
                         command::code::kInvalidParams);
    CHECK(reply.message == "/bands/0: give terrain, a terrain to paint, or tile, a tile to set");
    reply = engine.fails("tilemap.generate", R"({"id": "map", "rect": [0, 0, 2, 2],
        "noise": {"frequncy": 0.1}, "bands": [{"tile": null}]})",
                         command::code::kInvalidParams);
    CHECK(contains(reply.message, "/noise"));
    CHECK(contains(reply.message, "frequency"));
    reply = engine.fails("tilemap.generate", R"({"id": "map", "rect": [0, 0, 2, 2],
        "noise": "sky.texture.json", "bands": [{"tile": null}]})",
                         command::code::kInvalidArgument);
    CHECK(reply.message ==
          "/noise: \"sky.texture.json\" is a gradient texture; name a noise texture");
    reply = engine.fails("tilemap.generate", R"({"id": "map", "rect": [0, 0, 2, 2],
        "noise": "ground.png", "bands": [{"tile": null}]})",
                         command::code::kInvalidArgument);
    CHECK(contains(reply.message, "expected a .texture.json file"));
    std::filesystem::remove_all(root);
}

TEST_CASE("terrain.generate makes heights from a FastNoiseLite of one's own") {
    const std::string root = "terrain_noise_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/hills.texture.json", R"({"format": 1,
        "type": "noise", "invert": true, "noise": {"frequency": 0.05}})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "land", "components": {"Transform3D": {},
        "Terrain3D": {"heightmap": "land.height.png", "resolution": 65,
                     "height_range": [0, 10]}}})");
    const auto height_at = [&](std::string_view point) {
        const json::Value got =
            engine.ok("terrain.get", R"({"id": "land", "points": [)" + std::string(point) + "]}");
        return got.find("points")->as_array()[0].find("position")->as_array()[1].as_double();
    };

    // Normalized noise fills base_height to base_height + height_range exactly.
    const json::Value made = engine.ok("terrain.generate", R"({"id": "land", "base_height": 0,
        "height_range": 10, "noise": {"frequency": 0.05}})");
    CHECK(*made.find("heights") == parse("[0, 10]"));
    const double at = height_at("[5, 7]");
    // The file's noise is the same but inverted, so heights turn upside down.
    engine.ok("terrain.generate", R"({"id": "land", "base_height": 0, "height_range": 10,
                                      "noise": "hills.texture.json"})");
    CHECK(height_at("[5, 7]") == doctest::Approx(10.0 - at).epsilon(2.0e-3));
    // seed replaces the noise's seed; the island and curve shape it as they shape Terrain3D's.
    engine.ok("terrain.generate", R"({"id": "land", "base_height": 0, "height_range": 10,
                                      "noise": {"frequency": 0.05}, "seed": 3})");
    CHECK(height_at("[5, 7]") != doctest::Approx(at).epsilon(1.0e-3));
    const json::Value island = engine.ok("terrain.generate", R"({"id": "land",
        "base_height": 0, "height_range": 10, "noise": {"frequency": 0.05},
        "island_weight": 1, "island_sharpness": 0.5})");
    CHECK(height_at("[0, 0]") == doctest::Approx(0.0).epsilon(1.0e-3));
    CHECK(island.find("heights")->as_array()[0].as_double() == 0.0);

    auto reply = engine.fails("terrain.generate", R"({"id": "land", "noise": {"noise_type": "x"}})",
                              command::code::kInvalidParams);
    CHECK(contains(reply.message, "/noise/noise_type"));
    reply = engine.fails("terrain.generate", R"({"id": "land", "noise": "missing.texture.json"})",
                         command::code::kNotFound);
    CHECK(reply.message == "/noise: the project has no file \"missing.texture.json\"");
    std::filesystem::remove_all(root);
}

TEST_CASE("terrain.import reads heightmaps and maps other tools export") {
    const std::string root = "terrain_import_test_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    // A 16-bit PNG 100 by 80 rising to the east; a 65 by 65 red color map the terrain has.
    render::Gray16 ramp{.width = 100, .height = 80, .values = {}};
    for (std::uint32_t y = 0; y < 80; ++y) {
        for (std::uint32_t x = 0; x < 100; ++x) {
            ramp.values.push_back(static_cast<std::uint16_t>(x * 600));
        }
    }
    REQUIRE(slash::platform::write_file(root + "/ramp.png", render::encode_gray16_png(ramp).value())
                .ok());
    render::Image red{.width = 65, .height = 65, .pixels = {}};
    red.pixels.resize(65 * 65 * 4, 255);
    for (std::size_t i = 0; i < red.pixels.size(); i += 4) {
        red.pixels[i + 1] = 0;
        red.pixels[i + 2] = 0;
    }
    REQUIRE(slash::platform::write_file(root + "/land.color.png", render::encode_png(red).value())
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "land", "components": {"Transform3D": {},
        "Terrain3D": {"heightmap": "land.height.png", "splatmap": "land.splat.png",
                     "colormap": "land.color.png", "resolution": 65}}})");
    const auto height_at = [&](std::string_view point) {
        const json::Value got =
            engine.ok("terrain.get", R"({"id": "land", "points": [)" + std::string(point) + "]}");
        return got.find("points")->as_array()[0].find("position")->as_array()[1].as_double();
    };

    // The terrain grows to 129, the smaller side's next power of two plus one, and the PNG's
    // values go from min_height to max_height; past the file its last column repeats.
    const json::Value png = engine.ok("terrain.import", R"({"id": "land", "heightmap": "ramp.png",
                                                            "min_height": -10, "max_height": 30})");
    CHECK(png.find("resolution")->as_int() == 129);
    CHECK(*png.find("height_range") == parse("[-10, 30]"));
    CHECK(*png.find("source_size") == parse("[100, 80]"));
    CHECK(*png.find("files") == parse(R"(["land.color.png", "land.height.png"])"));
    CHECK(height_at("[10, 5]") == doctest::Approx(-10.0 + (40.0 * 6000.0 / 65535.0)).epsilon(1e-3));
    CHECK(height_at("[120, 100]") == height_at("[99, 79]"));
    // The color map it had is stretched to the new size.
    const auto color =
        render::decode_image(slash::platform::read_file(root + "/land.color.png").value());
    REQUIRE(color.ok());
    CHECK(color.value().width == 129);
    CHECK(color.value().pixels[(64 * 129 + 64) * 4] == 255);
    CHECK(color.value().pixels[((64 * 129 + 64) * 4) + 1] == 0);

    // A big-endian .r16 file of 65 by 65 values shrinks it back.
    std::string r16;
    for (int y = 0; y < 65; ++y) {
        for (int x = 0; x < 65; ++x) {
            const auto v = static_cast<std::uint16_t>((x + y) * 256);
            r16.push_back(static_cast<char>(v >> 8));
            r16.push_back(static_cast<char>(v & 0xFF));
        }
    }
    REQUIRE(slash::platform::write_file(root + "/dunes.r16", r16).ok());
    const json::Value raw = engine.ok("terrain.import", R"({"id": "land", "heightmap": "dunes.r16",
        "big_endian": true, "max_height": 100})");
    CHECK(raw.find("resolution")->as_int() == 65);
    CHECK(height_at("[3, 4]") == doctest::Approx(100.0 * 7.0 * 256.0 / 65535.0).epsilon(1e-3));

#if SLASH_HAS_TINYEXR
    // EXR heights are meters as they are, and height_range widens to whole meters around them.
    std::vector<float> meters;
    for (int y = 0; y < 65; ++y) {
        for (int x = 0; x < 65; ++x) {
            meters.push_back(2.5F + (static_cast<float>(x) * 0.1F));
        }
    }
    const std::string exr_path = root + "/peaks.exr";
    REQUIRE(SaveEXR(meters.data(), 65, 65, 1, 0, exr_path.c_str(), nullptr) == TINYEXR_SUCCESS);
    const json::Value exr =
        engine.ok("terrain.import", R"({"id": "land", "heightmap": "peaks.exr"})");
    CHECK(*exr.find("height_range") == parse("[2, 9]"));
    CHECK(height_at("[10, 30]") == doctest::Approx(3.5).epsilon(1e-3));
#endif

    // Splat maps come in at the terrain's size; undo puts each import back.
    render::Image splat{.width = 65, .height = 65, .pixels = {}};
    splat.pixels.resize(65 * 65 * 4, 0);
    for (std::size_t i = 1; i < splat.pixels.size(); i += 4) {
        splat.pixels[i] = 255;
    }
    REQUIRE(
        slash::platform::write_file(root + "/rocks.png", render::encode_png(splat).value()).ok());
    CHECK(
        *engine.ok("terrain.import", R"({"id": "land", "splatmap": "rocks.png"})").find("files") ==
        parse(R"(["land.splat.png"])"));
    engine.ok("undo");
    engine.ok("undo");
    CHECK(engine.ok("terrain.get", R"({"id": "land"})").find("resolution")->as_int() == 65);
    engine.ok("undo");
    CHECK(engine.ok("terrain.get", R"({"id": "land"})").find("resolution")->as_int() == 129);

    auto reply = engine.fails("terrain.import", R"({"id": "land", "splatmap": "red.png"})",
                              command::code::kNotFound);
    CHECK(reply.message == "/splatmap: the project has no file \"red.png\"");
    reply = engine.fails("terrain.import", R"({"id": "land", "splatmap": "rocks.png"})",
                         command::code::kInvalidArgument);
    CHECK(contains(reply.message, "is 65x65 pixels, but the terrain's maps are 129x129"));
    REQUIRE(slash::platform::write_file(root + "/odd.raw", std::string(7, '\0')).ok());
    reply = engine.fails("terrain.import", R"({"id": "land", "heightmap": "odd.raw"})",
                         command::code::kInvalidArgument);
    CHECK(contains(reply.message, "is 7 bytes, not a square of 16-bit values"));
    reply = engine.fails("terrain.import", R"({"id": "land", "heightmap": "ramp.png",
                                               "min_height": 5, "max_height": 5})",
                         command::code::kInvalidArgument);
    CHECK(reply.message == "/max_height: max_height must be above min_height");
    CHECK(contains(
        engine.fails("terrain.import", R"({"id": "land"})", command::code::kInvalidParams).message,
        "give heightmap"));
    std::filesystem::remove_all(root);
}

TEST_CASE("tilemap.convert finds where cells are and which cell a point is in") {
    const std::string root = "tilemap_convert_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/iso.tileset.json",
                                        R"({"format": 1, "tile_shape": "isometric",
                                            "tile_size": [64, 32],
                                            "sources": {"a": {"texture": "a.png"}}})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "map", "components": {"Transform2D":
        {"position": [100, 50]}, "TileLayer2D": {"tile_set": "iso.tileset.json"}}})");
    // Odd rows of diamonds sit half a cell over and half a cell down.
    CHECK(engine.ok("tilemap.convert", R"({"id": "map", "cells": [[0, 0], [0, 1]]})") ==
          parse(R"({"points": [[132, 66], [164, 82]]})"));
    // The corner of cell 0,0's box is in the diamond up and to the left of it.
    CHECK(engine.ok("tilemap.convert", R"({"id": "map", "points": [[164, 82], [102, 52]]})") ==
          parse(R"({"cells": [[0, 1], [-1, -1]]})"));
    CHECK(contains(
        engine.fails("tilemap.convert", R"({"id": "map"})", command::code::kInvalidParams).message,
        "give cells"));
    std::filesystem::remove_all(root);
}

TEST_CASE("tilemap.get reads cells' custom data, and light.sample sees tiles' shadows") {
    const std::string root = "tilemap_data_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    render::Image white;
    white.width = 32;
    white.height = 16;
    white.pixels.assign(std::size_t{32} * 16 * 4, 255);
    REQUIRE(
        slash::platform::write_file(root + "/white.png", render::encode_png(white).value()).ok());
    REQUIRE(slash::platform::write_file(root + "/dungeon.tileset.json", R"({"format": 1,
        "occlusion_layers": [{}],
        "custom_data_layers": [{"name": "damage", "type": "int"},
                               {"name": "kind", "type": "string"}],
        "sources": {"white": {"texture": "white.png", "tiles": {
            "0,0": {"name": "lava", "custom_data": {"damage": 5, "kind": "lava"}},
            "1,0": {"name": "wall", "custom_data": {"kind": "wall"},
                    "occlusion": [{"points": [[-8, -8], [8, -8], [8, 8], [-8, 8]]}]}}}}})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("batch", R"({"commands": [
        {"command": "entity.create", "params": {"id": "map", "components": {
            "TileLayer2D": {"tile_set": "dungeon.tileset.json",
                             "legend": {"l": "lava", "w": "wall"}, "rows": ["l..w"]}}}},
        {"command": "entity.create", "params": {"id": "lamp", "components": {
            "Transform2D": {"position": [8, 8]},
            "PointLight2D": {"texture": "white.png", "texture_scale": 20,
                             "shadow_enabled": true}}}}]})");

    // Each cell's tile and its value in every custom data layer, or the layer's default.
    CHECK(engine.ok("tilemap.get", R"({"id": "map", "cells": [[0, 0], [3, 0], [1, 0]]})") ==
          parse(R"({"cells": [
              {"cell": [0, 0], "tile": "lava", "data": {"damage": 5, "kind": "lava"}},
              {"cell": [3, 0], "tile": "wall", "data": {"damage": 0, "kind": "wall"}},
              {"cell": [1, 0], "tile": null}]})"));
    CHECK(contains(engine
                       .fails("tilemap.get",
                              R"({"id": "map", "cells": [[0, 0]], "rect": [0, 0, 1, 1]})",
                              command::code::kInvalidParams)
                       .message,
                   "give cells"));

    // The wall at cell (3, 0), x 48 to 64, shadows the lamp's light beyond it.
    const json::Value lit = engine.ok("light.sample", R"({"points": [[40, 8], [80, 8]]})");
    CHECK(*lit.find("points")->as_array()[0].find("lights") ==
          parse(R"([{"id": "lamp", "color": [1, 1, 1], "shadow": 0}])"));
    CHECK(*lit.find("points")->as_array()[1].find("lights") ==
          parse(R"([{"id": "lamp", "color": [0, 0, 0], "shadow": 1}])"));
    // With the layer's occlusion off, nothing shadows the lamp.
    engine.ok("component.set",
              R"({"id": "map", "components": {"TileLayer2D": {"occlusion_enabled": false}}})");
    CHECK(*engine.ok("light.sample", R"({"points": [[80, 8]]})")
               .find("points")
               ->as_array()[0]
               .find("lights") == parse(R"([{"id": "lamp", "color": [1, 1, 1]}])"));
    std::filesystem::remove_all(root);
}

TEST_CASE("audio.play plays streams on a polyphonic player, and audio.state reports them") {
    const std::string root = "command_polyphonic_project";
    REQUIRE(slash::platform::create_directories(root).ok());
    const std::vector<slash::audio::Frame> hit(4410, slash::audio::Frame{0.25F, 0.25F});
    REQUIRE(
        slash::platform::write_file(root + "/hit.wav", slash::audio::encode_wav(hit, 44100)).ok());
    REQUIRE(slash::platform::write_file(root + "/sfx.audio.json",
                                        R"({"format": 1, "polyphonic": {"polyphony": 8}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/synth.audio.json",
                                        R"({"format": 1, "generator": {"buffer_length": 0.1}})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create",
              R"({"id": "sfx", "components": {"SoundPlayer": {"stream": "sfx.audio.json"}}})");
    engine.ok("entity.create", R"({"id": "synth", "components": {"SoundPlayer":
        {"stream": "synth.audio.json", "autoplay": true}}})");

    CHECK(engine.ok("audio.play", R"({"id": "sfx", "stream": "hit.wav", "volume_db": -6})") ==
          parse(R"({"tick": 0})"));
    engine.ok("audio.play", R"({"id": "sfx", "stream": "hit.wav", "pitch_scale": 0.5})");
    engine.ok("step");
    const json::Value state = engine.ok("audio.state", R"({"ids": ["sfx", "synth"]})");
    const json::Array& players = state.find("players")->as_array();
    REQUIRE(players.size() == 2);
    CHECK(*players[0].find("polyphonic") == parse(R"({"playing": 2, "polyphony": 8})"));
    CHECK(players[0].find("voices")->as_int() == 1);
    // Nothing pushes frames to the generator, so every mix runs out.
    CHECK(players[1].find("generator")->find("frames_available")->as_int() == 8191);
    CHECK(players[1].find("generator")->find("skips")->as_int() > 0);

    // A failed batch takes a play back, as it does play().
    engine.call("batch", R"({"commands": [
        {"command": "audio.play", "params": {"id": "sfx", "stream": "hit.wav"}},
        {"command": "entity.destroy", "params": {"id": "nobody"}}]})");
    engine.ok("step");
    CHECK(*engine.ok("audio.state", R"({"ids": ["sfx"]})")
               .find("players")
               ->as_array()[0]
               .find("polyphonic") == parse(R"({"playing": 2, "polyphony": 8})"));

    const auto refused = engine.fails("audio.play", R"({"id": "synth", "stream": "hit.wav"})",
                                      command::code::kInvalidParams);
    CHECK(refused.data.find("path")->as_string() == "/id");
    CHECK(contains(refused.message, "isn't polyphonic"));
    const auto missing = engine.fails("audio.play", R"({"id": "sfx", "stream": "miss.wav"})",
                                      command::code::kNotFound);
    CHECK(missing.data.find("path")->as_string() == "/stream");
    const auto alone = engine.fails("audio.play", R"({"id": "sfx", "volume_db": -6})",
                                    command::code::kInvalidParams);
    CHECK(alone.data.find("path")->as_string() == "/volume_db");
    std::filesystem::remove_all(root);
}

TEST_CASE("step, run.until and playtest.run report the music's clips: a music timeline") {
    const std::string root = "command_music_timeline_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    // An intro of a quarter of a second, then a loop that plays on.
    const auto write_wav = [&](const std::string& path, int frames, float level) {
        const std::vector<slash::audio::Frame> sound(static_cast<std::size_t>(frames),
                                                     slash::audio::Frame{level, level});
        REQUIRE(
            slash::platform::write_file(root + "/" + path, slash::audio::encode_wav(sound, 44100))
                .ok());
    };
    write_wav("intro.wav", 11025, 0.5F);
    write_wav("loop.wav", 44100, 0.25F);
    REQUIRE(slash::platform::write_file(root + "/loop.audio.json", R"({"format": 1,
        "source": "loop.wav", "loop_mode": "forward"})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/score.audio.json", R"({"format": 1, "clips": [
        {"name": "intro", "stream": "intro.wav", "auto_advance": "enabled", "next_clip": "loop"},
        {"name": "loop", "stream": "loop.audio.json"}],
        "transitions": [{"fade_mode": "disabled"}]})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "music", "components": {"SoundPlayer":
        {"stream": "score.audio.json", "autoplay": true}}})");

    // The intro starts with the music, and the loop follows at its end by itself.
    CHECK(engine.ok("step", R"({"ticks": 30})") == parse(R"({"ticks": 30, "tick": 30, "music": [
        {"tick": 0, "id": "music", "clip": "intro"},
        {"tick": 13, "id": "music", "clip": "loop", "from": "intro", "transition": 0,
         "automatic": true, "waited": 0.235}]})"));
    // Ticks with no change say nothing about the music.
    CHECK(engine.ok("run.until", R"({"with": ["Health"], "ticks": 30})").find("music") == nullptr);
    // Music that stops says so.
    engine.ok("audio.stop", R"({"id": "music"})");
    CHECK(*engine.ok("run.until", R"({"with": ["Health"], "ticks": 1})").find("music") ==
          parse(R"([{"tick": 60, "id": "music", "clip": "", "from": "loop"}])"));

    // A playtest sums it up over runs: how many heard each clip and how soon, and how often
    // each transition came.
    const json::Value summary = engine.ok("playtest.run", R"({"runs": 2, "ticks": 30})");
    CHECK(*summary.find("results")->as_array()[0].find("music") == parse(R"({"music": {
        "clips": {"intro": {"runs": 2, "first_tick": {"min": 0, "mean": 0, "max": 0}},
                  "loop": {"runs": 2, "first_tick": {"min": 13, "mean": 13, "max": 13}}},
        "transitions": {"intro -> loop": 1}}})"));
    std::filesystem::remove_all(root);
}

TEST_CASE("audio.input plays a sound into the microphone input, and audio.state reports it") {
    const std::string root = "command_microphone_project";
    REQUIRE(slash::platform::create_directories(root).ok());
    const std::vector<slash::audio::Frame> voice(44100, slash::audio::Frame{0.25F, 0.25F});
    REQUIRE(slash::platform::write_file(root + "/voice.wav", slash::audio::encode_wav(voice, 44100))
                .ok());
    REQUIRE(
        slash::platform::write_file(root + "/mic.audio.json", R"({"format": 1, "microphone": {}})")
            .ok());
    REQUIRE(
        slash::platform::write_file(root + "/sfx.audio.json", R"({"format": 1, "polyphonic": {}})")
            .ok());
    // Without audio.input_enabled, nothing records.
    {
        command::SessionOptions options;
        options.project_root = root;
        Engine engine(options);
        const auto off = engine.fails("audio.input", R"({"stream": "voice.wav"})",
                                      command::code::kInvalidArgument);
        CHECK(contains(off.message, "audio.input_enabled"));
        CHECK(engine.ok("audio.state").find("input") == nullptr);
    }
    REQUIRE(slash::platform::write_file(root + "/project.json",
                                        R"({"format": 1, "name": "Mic", "version": "0.1.0",
                                            "main_scene": "main.scene.json",
                                            "audio": {"enable_input": true}})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "voice", "components": {"SoundPlayer":
        {"stream": "mic.audio.json", "autoplay": true}}})");
    engine.ok("entity.create",
              R"({"id": "sfx", "components": {"SoundPlayer": {"stream": "sfx.audio.json"}}})");
    engine.ok("step");
    CHECK(*engine.ok("audio.state", R"({"ids": []})").find("input") ==
          parse(R"({"active": true, "source": "", "peak_db": null})"));

    // A failed batch takes the sound back.
    engine.call("batch", R"({"commands": [
        {"command": "audio.input", "params": {"stream": "voice.wav"}},
        {"command": "entity.destroy", "params": {"id": "nobody"}}]})");
    CHECK(engine.ok("audio.state").find("input")->find("source")->as_string().empty());

    CHECK(engine.ok("audio.input", R"({"stream": "voice.wav"})") == parse(R"({"tick": 1})"));
    engine.ok("step", R"({"ticks": 10})");
    const json::Value state = engine.ok("audio.state");
    CHECK(*state.find("input") ==
          parse(R"({"active": true, "source": "voice.wav", "peak_db": -12.0})"));
    // The microphone player plays it, 50 ms late.
    const json::Value heard = engine.ok("audio.capture", R"({"seconds": 0.05, "slices": 0})");
    CHECK(heard.find("peak_db")->as_double() == -12.0);

    const auto missing =
        engine.fails("audio.input", R"({"stream": "miss.wav"})", command::code::kNotFound);
    CHECK(missing.data.find("path")->as_string() == "/stream");
    const auto nested = engine.fails("audio.play", R"({"id": "sfx", "stream": "mic.audio.json"})",
                                     command::code::kInvalidArgument);
    CHECK(nested.data.find("path")->as_string() == "/stream");
    CHECK(contains(nested.message, "plays only as a player's own stream"));
    std::filesystem::remove_all(root);
}

TEST_CASE("log.tail returns recent log lines as objects") {
    Engine engine({}, /*capture_logs=*/true);
    slash::log::info("first", {{"n", 1}});
    slash::log::warn("second");
    slash::log::error("third");
    const json::Value last = engine.ok("log.tail", R"({"lines": 2})");
    REQUIRE(last.find("lines")->size() == 2);
    CHECK(last.find("lines")->as_array()[0].find("msg")->as_string() == "second");
    CHECK(last.find("lines")->as_array()[1].find("msg")->as_string() == "third");

    const json::Value errors = engine.ok("log.tail", R"({"level": "error"})");
    REQUIRE(errors.find("lines")->size() == 1);
    CHECK(errors.find("lines")->as_array()[0].find("msg")->as_string() == "third");
}

TEST_CASE("audio commands play players, report buses and capture what was heard") {
    const std::string root = "command_audio_project";
    REQUIRE(slash::platform::create_directories(root).ok());
    const std::vector<slash::audio::Frame> hum(44100, slash::audio::Frame{0.5F, 0.5F});
    REQUIRE(
        slash::platform::write_file(root + "/hum.wav", slash::audio::encode_wav(hum, 44100)).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create",
              R"({"id": "music", "components": {"SoundPlayer": {"stream": "hum.wav"}}})");
    engine.ok("entity.create", R"({"id": "rock"})");

    CHECK(engine.ok("audio.state") == parse(R"({"mix_rate": 44100,
        "buses": [{"name": "Master", "volume_db": 0, "peak_db": null}], "players": []})"));
    CHECK(engine.ok("audio.play", R"({"id": "music"})") == parse(R"({"tick": 0})"));
    engine.ok("step", R"({"ticks": 3})");
    json::Value state = engine.ok("audio.state");
    CHECK(*state.find("buses") == parse(R"([{"name": "Master", "volume_db": 0, "peak_db": -6}])"));
    const json::Value& player = state.find("players")->as_array().at(0);
    CHECK(player.find("id")->as_string() == "music");
    CHECK(player.find("kind")->as_string() == "SoundPlayer");
    CHECK(player.find("voices")->as_int() == 1);
    CHECK(player.find("length")->as_double() == 1.0);
    CHECK(player.find("position")->as_double() > 0.04);
    CHECK(*player.find("volume") == parse("[1, 1]"));
    CHECK(engine.ok("audio.state", R"({"ids": ["other"]})").find("players")->size() == 0);

    // Peak and RMS in dB to a tenth, and the peak of each slice of the time asked for.
    CHECK(engine.ok("audio.capture", R"({"seconds": 0.02, "slices": 2})") ==
          parse(R"({"seconds": 0.02, "peak_db": -6, "rms_db": -6, "slices": [-6, -6]})"));
    engine.fails("audio.capture", R"({"bus": "Mastr"})", command::code::kNotFound);
    engine.fails("audio.capture", R"({"path": "capture.mp3"})", command::code::kInvalidArgument);
    const json::Value written = engine.ok("audio.capture", R"({"path": "out/capture.wav"})");
    CHECK(written.find("path")->as_string() == "out/capture.wav");
    const auto wav = slash::platform::read_file(root + "/out/capture.wav");
    REQUIRE(wav.ok());
    auto heard = slash::audio::decode_sound(wav.value(), "capture.wav");
    REQUIRE(heard.ok());
    CHECK(heard.value().channels == 2);
    CHECK(heard.value().frames > 2000);

    // Bus changes last until the layout is loaded again; a failed batch puts them back.
    CHECK(engine.ok("audio.set_bus", R"({"bus": "Master", "volume_db": -12, "mute": true})") ==
          parse(R"({"name": "Master", "volume_db": -12, "peak_db": -6, "mute": true})"));
    const auto typo =
        engine.fails("audio.set_bus", R"({"bus": "Mastre"})", command::code::kNotFound);
    CHECK(contains(typo.message, "did you mean \"Master\""));
    engine.fails("audio.set_bus", R"({"bus": "Master", "effect": 0, "enabled": true})",
                 command::code::kInvalidArgument);
    engine.fails("audio.set_bus", R"({"bus": "Master", "enabled": true})",
                 command::code::kInvalidParams);
    engine.call("batch", R"({"commands": [
        {"command": "audio.set_bus", "params": {"bus": "Master", "volume_db": 0, "mute": false}},
        {"command": "entity.destroy", "params": {"id": "nobody"}}]})");
    CHECK(engine.ok("audio.state").find("buses")->as_array().at(0).find("mute") != nullptr);
    engine.ok("audio.set_bus", R"({"bus": "Master", "volume_db": 0, "mute": false})");

    CHECK(engine.ok("audio.stop", R"({"id": "music"})") == parse(R"({"tick": 3})"));
    engine.ok("step");
    CHECK(engine.ok("audio.state").find("players")->as_array().at(0).find("voices")->as_int() == 0);
    const auto rock =
        engine.fails("audio.play", R"({"id": "rock"})", command::code::kInvalidParams);
    CHECK(contains(rock.message, "has no SoundPlayer, SoundPlayer2D or SoundPlayer3D"));
    engine.fails("audio.play", R"({"id": "musik"})", command::code::kNotFound);

    // A 3D player says how high it plays and how much its highs are cut.
    engine.ok("entity.create", R"({"id": "ears", "components": {"Listener3D": {},
        "Transform3D": {}}})");
    engine.ok("entity.create", R"({"id": "buzz", "components": {"SoundPlayer3D":
        {"stream": "hum.wav", "max_distance": 40}, "Transform3D": {"position": [0, 0, -20]}}})");
    CHECK(engine.ok("audio.play", R"({"id": "buzz"})").find("tick") != nullptr);
    engine.ok("step");
    const json::Value buzz =
        engine.ok("audio.state", R"({"ids": ["buzz"]})").find("players")->as_array().at(0);
    CHECK(buzz.find("kind")->as_string() == "SoundPlayer3D");
    CHECK(buzz.find("voices")->as_int() == 1);
    CHECK(buzz.find("pitch_scale")->as_double() == 1.0);
    // Half way to max_distance and at twice unit_size: a quarter as loud, so three quarters of
    // attenuation_filter_db's -24.
    CHECK(buzz.find("filter_db")->as_double() == -18.0);
    CHECK(buzz.find("sends") == nullptr);

    CHECK(engine.ok("schema.get", R"({"kind": "bus_layout"})").find("title")->as_string() ==
          "SlashEngine bus layout");
    CHECK(engine.ok("schema.get", R"({"kind": "audio"})").find("title")->as_string() ==
          "SlashEngine audio stream");

    // Writing a capture needs the filesystem capability.
    options.capabilities = {Capability::Read, Capability::Run};
    Engine reader(options);
    reader.fails("audio.capture", R"({"path": "x.wav"})", command::code::kPermissionDenied);
    CHECK(reader.ok("audio.capture").find("seconds")->as_double() == 0.0);
}

TEST_CASE("in surround, audio.state and audio.capture report each speaker") {
    const std::string root = "command_surround_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/project.json",
                                        R"({"format": 1, "name": "Surround", "version": "0.1.0",
                                            "main_scene": "main.scene.json",
                                            "audio": {"speaker_mode": "surround_51"}})")
                .ok());
    const std::vector<slash::audio::Frame> hum(44100, slash::audio::Frame{0.5F, 0.5F});
    REQUIRE(
        slash::platform::write_file(root + "/hum.wav", slash::audio::encode_wav(hum, 44100)).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "voice", "components": {"SoundPlayer":
        {"stream": "hum.wav", "autoplay": true, "mix_target": "center"}}})");
    engine.ok("entity.create", R"({"id": "ears", "components": {"Listener3D": {},
        "Transform3D": {}}})");
    engine.ok("entity.create", R"({"id": "buzz", "components": {"SoundPlayer3D":
        {"stream": "hum.wav", "autoplay": true}, "Transform3D": {"position": [0, 0, -10]}}})");
    engine.ok("step", R"({"ticks": 10})");

    const json::Value state = engine.ok("audio.state");
    CHECK(state.find("speaker_mode")->as_string() == "surround_51");
    const json::Value& voice = state.find("players")->as_array().at(1);
    CHECK(voice.find("id")->as_string() == "voice");
    CHECK(*voice.find("volume") == parse("[0, 0]"));
    CHECK(*voice.find("speakers") == parse(R"({"center": 1, "lfe": 1, "rear": [0, 0]})"));
    // Straight ahead, Spcap puts most of it on the center and front speakers.
    const json::Value& buzz = state.find("players")->as_array().at(0);
    CHECK(buzz.find("id")->as_string() == "buzz");
    CHECK(*buzz.find("volume") == parse("[0.5467, 0.5467]"));
    CHECK(*buzz.find("speakers") ==
          parse(R"({"center": 0.6092, "lfe": 1, "rear": [0.1247, 0.1247]})"));
    // The bus's peak is its loudest speaker's: both LFEs add up to full scale.
    CHECK(state.find("buses")->as_array().at(0).find("peak_db")->as_double() == 0.0);

    const json::Value heard = engine.ok("audio.capture", R"({"seconds": 0.02, "slices": 0})");
    CHECK(*heard.find("speakers") == parse(R"({"front_left": -11.3, "front_right": -11.3,
        "center": -1.9, "lfe": 0, "rear_left": -24.1, "rear_right": -24.1})"));
    const json::Value written =
        engine.ok("audio.capture", R"({"seconds": 0.1, "path": "surround.wav"})");
    CHECK(written.find("path")->as_string() == "surround.wav");
    const auto wav = slash::platform::read_file(root + "/surround.wav");
    REQUIRE(wav.ok());
    CHECK(static_cast<unsigned char>(wav.value().at(22)) == 6); // channels
    // audio.analyze measures it folded to stereo.
    const json::Value analyzed = engine.ok("audio.analyze", R"({"bus": "Master", "seconds": 0.1})");
    CHECK(analyzed.find("peak_db") != nullptr);

    // In stereo, audio.state leaves the speakers out.
    command::SessionOptions plain;
    plain.project_root = "command_audio_project";
    REQUIRE(slash::platform::create_directories(plain.project_root).ok());
    Engine stereo(plain);
    CHECK(stereo.ok("audio.state").find("speaker_mode") == nullptr);
}

TEST_CASE("audio.spectrum reads a bus's analyzer and audio.record drives its recorder") {
    const std::string root = "command_audio_effects_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root).ok());
    REQUIRE(slash::platform::write_file(root + "/project.json", R"({"format": 1, "name": "Effects",
        "main_scene": "main.scene.json", "version": "1.0.0",
        "audio": {"bus_layout": "buses.bus_layout.json"}})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/buses.bus_layout.json", R"({"format": 1, "buses": [
        {"name": "Master", "effects": [{"type": "spectrum_analyzer"}, {"type": "record"},
                                       {"type": "capture"}]},
        {"name": "Music"}]})")
                .ok());
    // A steady 0.5 is all in the lowest bin.
    const std::vector<slash::audio::Frame> hum(44100, slash::audio::Frame{0.5F, 0.5F});
    REQUIRE(
        slash::platform::write_file(root + "/hum.wav", slash::audio::encode_wav(hum, 44100)).ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    engine.ok("entity.create", R"({"id": "music", "components": {"SoundPlayer":
        {"stream": "hum.wav", "autoplay": true}}})");
    engine.ok("step", R"({"ticks": 6})");

    // Ten octave bands by default, returned with the levels; ranges given come back as levels.
    const json::Value bands = engine.ok("audio.spectrum");
    CHECK(bands.find("ranges")->size() == 10);
    CHECK(bands.find("ranges")->as_array()[0] == parse("[22, 44]"));
    REQUIRE(bands.find("db")->size() == 10);
    // The Hann window spreads the steady sound into the next bin, 21.5 Hz, and no further.
    CHECK(bands.find("db")->as_array()[0] == json::Value(-12));
    CHECK(bands.find("db")->as_array()[1].is_null());
    CHECK(engine.ok("audio.spectrum", R"({"ranges": [[0, 10]], "mode": "average"})") ==
          parse(R"({"db": [-6]})"));
    CHECK(engine.ok("audio.spectrum", R"({"bus": "Master", "effect": 0, "ranges": [[0, 10],
        [1000, 2000]]})") == parse(R"({"db": [-6, null]})"));
    const auto none =
        engine.fails("audio.spectrum", R"({"bus": "Music"})", command::code::kInvalidArgument);
    CHECK(none.message == R"(/bus: "Music" has no "spectrum_analyzer" effect)");
    const auto other =
        engine.fails("audio.spectrum", R"({"effect": 1})", command::code::kInvalidArgument);
    CHECK(other.message == R"(/effect: effect 1 of "Master" is "record", not "spectrum_analyzer")");
    CHECK(engine.fails("audio.spectrum", R"({"effect": 5})", command::code::kInvalidArgument)
              .message == R"(/effect: "Master" has 3 effects)");
    engine.fails("audio.spectrum", R"({"bus": "Musik"})", command::code::kNotFound);
    engine.fails("audio.spectrum", R"({"ranges": [[1]]})", command::code::kInvalidParams);

    // Nothing recorded yet: there is nothing to write.
    CHECK(engine.ok("audio.record") == parse(R"({"recording": false, "seconds": 0})"));
    CHECK(engine.fails("audio.record", R"({"path": "take.wav"})", command::code::kInvalidArgument)
              .message == "/path: nothing has been recorded");
    CHECK(engine.ok("audio.record", R"({"recording": true})") ==
          parse(R"({"recording": true, "seconds": 0})"));
    CHECK(engine.ok("audio.state").find("buses")->as_array()[0].find("effects")->as_array()[1] ==
          parse(R"({"type": "record", "recording": true})"));
    engine.fails("audio.record", R"({"recording": true, "path": "take.wav"})",
                 command::code::kInvalidArgument);
    // A start waits for the next tick, as audio.play does, so a failed batch takes it back with
    // the recording it would have dropped.
    engine.ok("step", R"({"ticks": 2})");
    CHECK(engine.ok("audio.record") == parse(R"({"recording": true, "seconds": 0.0348})"));
    engine.fails("batch",
                 R"({"commands": [{"command": "audio.record", "params": {"recording": true}},
                                  {"command": "audio.record", "params": {"bus": "Music"}}]})",
                 command::code::kInvalidArgument);
    CHECK(engine.ok("audio.record", R"({"recording": false})") ==
          parse(R"({"recording": false, "seconds": 0.0348})"));
    CHECK(engine.ok("audio.state").find("buses")->as_array()[0].find("effects")->as_array()[1] ==
          parse(R"({"type": "record", "seconds": 0.0348})"));
    CHECK(engine.ok("audio.record", R"({"recording": true})") ==
          parse(R"({"recording": true, "seconds": 0})"));
    // The mixer runs a step of 512 frames whenever it needs more: ten ticks of 735 frames start
    // 14 steps here, each recorded whole.
    engine.ok("step", R"({"ticks": 10})");
    CHECK(engine.ok("audio.record") == parse(R"({"recording": true, "seconds": 0.1625})"));
    CHECK(engine.ok("audio.record", R"({"recording": false, "path": "takes/one.wav"})") ==
          parse(R"({"recording": false, "seconds": 0.1625, "path": "takes/one.wav"})"));
    const auto wav = slash::platform::read_file(root + "/takes/one.wav");
    REQUIRE(wav.ok());
    auto take = slash::audio::decode_sound(wav.value(), "one.wav");
    REQUIRE(take.ok());
    CHECK(take.value().frames == 14 * 512);
    CHECK(take.value().samples[100] == doctest::Approx(0.5F).epsilon(0.001));
    engine.fails("audio.record", R"({"path": "take.ogg"})", command::code::kInvalidArgument);
    engine.fails("audio.record", R"({"bus": "Music"})", command::code::kInvalidArgument);
    // Stopped, the recording stays; the capture beside it holds what it could and shows what
    // it discarded.
    engine.ok("step", R"({"ticks": 5})");
    const json::Value effects =
        *engine.ok("audio.state").find("buses")->as_array()[0].find("effects");
    CHECK(effects.as_array()[1] == parse(R"({"type": "record", "seconds": 0.1625})"));
    CHECK(effects.as_array()[2].find("frames_available")->as_int() == 15 * 512);
    CHECK(effects.as_array()[2].find("discarded_frames")->as_int() > 0);

    // Writing a recording needs the filesystem capability.
    options.capabilities = {Capability::Read, Capability::Run};
    Engine reader(options);
    reader.fails("audio.record", R"({"path": "x.wav"})", command::code::kPermissionDenied);
    std::filesystem::remove_all(root);
}

TEST_CASE("the call listener hears each command that ran, with the tick it started at") {
    Engine engine;
    std::vector<std::string> heard;
    engine.session->set_call_listener(
        [&](std::string_view name, const json::Value& params, std::uint64_t tick) {
            heard.push_back(std::to_string(tick) + " " + std::string(name) + " " +
                            json::write(params, json::Style::Compact));
        });
    engine.ok("entity.create", R"({"id": "a"})");
    engine.ok("step", R"({"ticks": 3})");
    engine.ok("entity.get", R"({"id": "a"})");
    // Not failures, dry runs or the commands inside a batch.
    engine.fails("entity.get", R"({"id": "b"})", command::code::kNotFound);
    engine.ok("entity.create", R"({"id": "b", "dry_run": true})");
    engine.ok("batch", R"({"commands": [{"command": "entity.destroy", "params": {"id": "a"}}]})");
    CHECK(heard ==
          std::vector<std::string>{
              R"(0 entity.create {"id":"a"})", R"(0 step {"ticks":3})",
              R"(3 entity.get {"id":"a"})",
              R"(3 batch {"commands":[{"command":"entity.destroy","params":{"id":"a"}}]})"});
    engine.session->set_call_listener({});
    engine.ok("step");
    CHECK(heard.size() == 4);
}

TEST_CASE("the session's revision counts the calls that may change the world") {
    Engine engine;
    const std::uint64_t start = engine.session->revision();
    engine.ok("entity.create", R"({"id": "a"})");
    engine.ok("entity.get", R"({"id": "a"})");
    engine.ok("world.query", R"({"with": ["Transform2D"]})");
    CHECK(engine.session->revision() == start + 1);
    // Failures, dry runs and undo count too, as they may have stepped or changed state outside
    // the components; the commands inside a batch count as the batch.
    engine.fails("entity.destroy", R"({"id": "b"})", command::code::kNotFound);
    engine.ok("entity.create", R"({"id": "b", "dry_run": true})");
    engine.ok("undo");
    engine.ok("batch", R"({"commands": [{"command": "entity.create", "params": {"id": "c"}},
                                        {"command": "step"}]})");
    CHECK(engine.session->revision() == start + 5);
}

TEST_CASE("model.cleanup writes a model game-ready as a .glb file, under its storyboard budget") {
    const std::string root = "command_cleanup_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/source").ok());
    REQUIRE(slash::platform::create_directories(root + "/storyboard").ok());
    REQUIRE(slash::platform::write_file(root + "/source/lamp.model.json", R"({"format": 1,
        "parts": [{"name": "shade", "shape": "sphere", "radius": 0.2, "rings": 24,
                   "radial_segments": 48},
                  {"name": "post", "shape": "box", "size": [0.1, 0.1, 1.0],
                   "position": [0, 0, 0.5]}]})")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/storyboard/style.json", R"({"format": 1,
        "entries": {"budget/props": {"name": "Props", "triangles": 400,
                                     "links": ["props"]}}})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    const json::Value made = engine.ok("model.cleanup", R"({"path": "source/lamp.model.json",
        "out": "props/lamp.glb", "up": "z", "height": 1.2, "pivot": [0.5, 0, 0.5]})");
    CHECK(made.find("out")->as_string() == "props/lamp.glb");
    CHECK(made.find("budget")->as_string() == "budget/props");
    CHECK(made.find("triangles")->as_array()[0].as_int() > 2000);
    CHECK(made.find("triangles")->as_array()[1].as_int() <= 400);
    CHECK(made.find("size")->as_array()[1].as_double() == doctest::Approx(1.2));
    CHECK(*made.find("pivot") == parse("[0.5, 0, 0.5]"));
    CHECK(std::filesystem::exists(root + "/props/lamp.glb"));
    // The file it wrote is a model like any other, and keeps to the budget.
    const json::Value inspected = engine.ok("model.inspect", R"({"path": "props/lamp.glb"})");
    CHECK(inspected.find("meshes")->size() == 2);
    const json::Value checked = engine.ok("storyboard.check");
    CHECK(checked.find("errors") == nullptr);
    // The same call again changes nothing, and undo takes the file away.
    CHECK(engine
              .ok("model.cleanup", R"({"path": "source/lamp.model.json",
        "out": "props/lamp.glb", "up": "z", "height": 1.2, "pivot": [0.5, 0, 0.5]})")
              .find("unchanged")
              ->as_bool());
    engine.ok("undo");
    CHECK_FALSE(std::filesystem::exists(root + "/props/lamp.glb"));

    // Errors point at the value.
    const command::Reply budget =
        engine.fails("model.cleanup", R"({"path": "source/lamp.model.json", "triangles": 1})",
                     command::code::kInvalidParams);
    CHECK(budget.data.find("path")->as_string() == "/triangles");
    const command::Reply both = engine.fails(
        "model.cleanup", R"({"path": "source/lamp.model.json", "scale": 2, "height": 1})",
        command::code::kInvalidParams);
    CHECK(both.data.find("path")->as_string() == "/height");
    const command::Reply out =
        engine.fails("model.cleanup", R"({"path": "source/lamp.model.json", "out": "lamp.gltf"})",
                     command::code::kInvalidParams);
    CHECK(out.data.find("path")->as_string() == "/out");
    engine.fails("model.cleanup", R"({"path": "props/lamp.png"})", command::code::kInvalidParams);
    std::filesystem::remove_all(root);
}

TEST_CASE("model.bake_maps bakes a model's mesh maps beside it, once") {
    const std::string root = "command_mesh_maps_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/props").ok());
    // Two boxes whose texture coordinates lie on each other.
    REQUIRE(slash::platform::write_file(root + "/props/pair.model.json", R"({"format": 1,
        "parts": [{"name": "low", "shape": "box", "size": [1, 1, 1], "position": [0, 0.5, 0]},
                  {"name": "high", "shape": "box", "size": [0.5, 0.5, 0.5],
                   "position": [0, 1.25, 0]}]})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    const json::Value made = engine.ok(
        "model.bake_maps",
        R"({"path": "props/pair.model.json", "size": 32, "rays": 4, "maps": ["ao", "part_id"]})");
    CHECK(made.find("out")->as_string() == "props/pair.maps");
    CHECK(*made.find("files") ==
          parse(R"(["props/pair.maps/ao.png", "props/pair.maps/part_id.png"])"));
    CHECK(made.find("coverage")->as_double() > 0.1);
    CHECK(made.find("overlap")->as_double() > 0.1);
    CHECK(made.find("warnings")->as_array()[0].as_string().find("overlap") != std::string::npos);
    CHECK(made.find("parts")->size() == 2);
    CHECK(made.find("stats")->find("ao")->size() == 3);
    CHECK(std::filesystem::exists(root + "/props/pair.maps/ao.png"));
    CHECK(std::filesystem::exists(root + "/props/pair.maps/maps.json"));
    // The same call again bakes nothing; other params bake again.
    const json::Value again = engine.ok(
        "model.bake_maps",
        R"({"path": "props/pair.model.json", "size": 32, "rays": 4, "maps": ["ao", "part_id"]})");
    CHECK(again.find("cached")->as_bool());
    CHECK(again.find("coverage")->as_double() == made.find("coverage")->as_double());
    CHECK(engine
              .ok("model.bake_maps",
                  R"({"path": "props/pair.model.json", "size": 16, "maps": ["ao"]})")
              .find("cached") == nullptr);
    // The height map needs a high model.
    const command::Reply refused =
        engine.call("model.bake_maps", R"({"path": "props/pair.model.json", "maps": ["height"]})");
    CHECK_FALSE(refused.ok);
    CHECK(refused.data.find("path")->as_string() == "/maps/0");
    // Undo takes the files back.
    engine.ok("undo");
    engine.ok("undo");
    CHECK_FALSE(std::filesystem::exists(root + "/props/pair.maps/ao.png"));
    std::filesystem::remove_all(root);
}

TEST_CASE("model.cleanup gives a model collision, which model.inspect reports") {
    const std::string root = "command_collision_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/source").ok());
    // An arch: two posts and a beam, which one convex hull would fill in.
    REQUIRE(slash::platform::write_file(root + "/source/arch.model.json", R"({"format": 1,
        "parts": [{"name": "left", "shape": "box", "size": [0.4, 2, 0.4],
                   "position": [-1, 1, 0]},
                  {"name": "right", "shape": "box", "size": [0.4, 2, 0.4],
                   "position": [1, 1, 0]},
                  {"name": "beam", "shape": "box", "size": [2.4, 0.4, 0.4],
                   "position": [0, 2.2, 0]}]})")
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    const json::Value made = engine.ok("model.cleanup", R"({"path": "source/arch.model.json",
        "out": "props/arch.glb", "collision": "decompose", "max_hulls": 6})");
    const std::int64_t hulls = made.find("collision")->find("convex")->as_int();
    CHECK(hulls >= 2);
    CHECK(hulls <= 6);
    CHECK(made.find("collision")->find("trimesh") == nullptr);
    // The file keeps them as collision hints, so it reads back with them.
    const json::Value brief =
        engine.ok("model.inspect", R"({"path": "props/arch.glb", "brief": true})");
    const json::Value* collision = brief.find("collision");
    REQUIRE(collision != nullptr);
    CHECK(static_cast<std::int64_t>(collision->size()) == hulls);
    CHECK(collision->as_array()[0].find("shape")->as_string() == "convex");

    const json::Value trimesh = engine.ok("model.cleanup", R"({"path": "source/arch.model.json",
        "out": "props/arch.glb", "collision": "trimesh"})");
    CHECK(*trimesh.find("collision") == parse(R"({"trimesh": 1})"));

    const command::Reply hull_count =
        engine.fails("model.cleanup", R"({"path": "source/arch.model.json", "max_hulls": 4})",
                     command::code::kInvalidParams);
    CHECK(hull_count.data.find("path")->as_string() == "/max_hulls");
    const command::Reply kind =
        engine.fails("model.cleanup", R"({"path": "source/arch.model.json", "collision": "box"})",
                     command::code::kInvalidParams);
    CHECK(kind.message.find("collision") != std::string::npos);
    std::filesystem::remove_all(root);
}

TEST_CASE("model.cleanup takes the light baked into a model's textures out of them") {
    const std::string root = "command_delight_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/source").ok());
    // A card painted bright on its top and dark underneath, as a light above baked it.
    REQUIRE(slash::platform::write_file(root + "/source/card.obj", R"(mtllib card.mtl
usemtl Paint
v -1 0 -1
v 1 0 -1
v 1 0 1
v -1 0 1
v -1 -0.01 -1
v 1 -0.01 -1
v 1 -0.01 1
v -1 -0.01 1
vt 0 1
vt 0.5 1
vt 0.5 0
vt 0 0
vt 0.5 1
vt 1 1
vt 1 0
vt 0.5 0
vn 0 1 0
vn 0 -1 0
f 1/1/1 4/4/1 3/3/1 2/2/1
f 5/5/2 6/6/2 7/7/2 8/8/2
)")
                .ok());
    REQUIRE(slash::platform::write_file(root + "/source/card.mtl", "newmtl Paint\nmap_Kd lit.png\n")
                .ok());
    render::Image lit;
    lit.width = 32;
    lit.height = 16;
    lit.pixels.assign(static_cast<std::size_t>(32) * 16 * 4, 255);
    for (std::size_t y = 0; y < 16; ++y) {
        for (std::size_t x = 0; x < 32; ++x) {
            const std::size_t at = ((y * 32) + x) * 4;
            const std::uint8_t code = x < 16 ? 200 : 60;
            lit.pixels[at] = lit.pixels[at + 1] = lit.pixels[at + 2] = code;
        }
    }
    REQUIRE(slash::platform::write_file(root + "/source/lit.png", render::encode_png(lit).value())
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    const json::Value made = engine.ok("model.cleanup", R"({"path": "source/card.obj",
        "out": "props/card.glb", "delight": 1})");
    CHECK(made.find("delit")->as_int() == 1);
    CHECK(*made.find("light") == parse("[0, 1, 0]"));
    // Its sides come out alike, inside the .glb file.
    const auto glb = slash::platform::read_file(root + "/props/card.glb");
    REQUIRE(glb.ok());
    CHECK(glb.value().find("lit.png") == std::string::npos);

    std::filesystem::remove(root + "/source/lit.png");
    const command::Reply missing = engine.fails(
        "model.cleanup", R"({"path": "source/card.obj", "out": "props/other.glb", "delight": 1})",
        command::code::kInvalidParams);
    INFO(missing.message);
    REQUIRE(missing.data.find("path") != nullptr);
    CHECK(missing.data.find("path")->as_string() == "/delight");
    std::filesystem::remove_all(root);
}

TEST_CASE("model.retarget renames a rigged humanoid's bones for the humanoid skeleton") {
    const std::string root = "command_retarget_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/source").ok());
    scene3d::Model hero = test_humanoid::make(test_humanoid::mixamo());
    const scene3d::ModelReader none = [](std::string_view) -> slash::Result<std::string> {
        return slash::make_error(slash::ErrorCode::NotFound, "no files");
    };
    REQUIRE(slash::platform::write_file(root + "/source/hero.glb",
                                        scene3d::write_glb(hero, "source/hero.glb", none).value())
                .ok());
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);

    const json::Value made =
        engine.ok("model.retarget", R"({"path": "source/hero.glb", "out": "characters/hero.glb",
        "bone_map": {"Chest": "", "UpperChest": "mixamorig_Spine1"}})");
    CHECK(made.find("out")->as_string() == "characters/hero.glb");
    const json::Value& map = *made.find("bone_map");
    CHECK(map.find("LeftUpperArm")->as_string() == "mixamorig_LeftArm");
    CHECK(map.find("UpperChest")->as_string() == "mixamorig_Spine1");
    CHECK(map.find("Chest") == nullptr);
    CHECK(made.find("missing") == nullptr);
    CHECK(made.find("motion_scale")->as_double() == doctest::Approx(1.0));
    const json::Value& unmapped = *made.find("unmapped");
    CHECK(std::ranges::find(unmapped.as_array(), json::Value("mixamorig_Spine2")) !=
          unmapped.as_array().end());

    // The file it wrote has the profile's bone names.
    const auto written =
        scene3d::load_model(slash::platform::read_file(root + "/characters/hero.glb").value(),
                            "characters/hero.glb", none);
    REQUIRE(written.ok());
    CHECK(scene3d::find_node(written.value(), "LeftUpperArm") >= 0);
    CHECK(scene3d::motion_scale(written.value()) == doctest::Approx(1.0F));
    engine.ok("undo");
    CHECK_FALSE(std::filesystem::exists(root + "/characters/hero.glb"));

    // Errors point at the value.
    const command::Reply bone = engine.fails(
        "model.retarget", R"({"path": "source/hero.glb", "bone_map": {"LeftUperArm": "x"}})",
        command::code::kInvalidParams);
    CHECK(bone.data.find("path")->as_string() == "/bone_map/LeftUperArm");
    CHECK(bone.message.find("did you mean \"LeftUpperArm\"?") != std::string::npos);
    const command::Reply node = engine.fails(
        "model.retarget",
        R"({"path": "source/hero.glb", "bone_map": {"LeftUpperArm": "mixamorig_LeftArn"}})",
        command::code::kInvalidParams);
    CHECK(node.data.find("path")->as_string() == "/bone_map/LeftUpperArm");
    CHECK(node.message.find("did you mean \"mixamorig_LeftArm\"?") != std::string::npos);
    const command::Reply twice =
        engine.fails("model.retarget",
                     R"({"path": "source/hero.glb", "bone_map": {"Chest": "mixamorig_Spine2"}})",
                     command::code::kInvalidParams);
    CHECK(twice.data.find("path")->as_string() == "/bone_map");
    engine.fails("model.retarget", R"({"path": "source/hero.glb", "out": "hero.gltf"})",
                 command::code::kInvalidParams);
    std::filesystem::remove_all(root);
}

TEST_CASE("scene.save leaves the scene root as it was when the save fails") {
    command::SessionOptions options;
    options.write_files = false;
    Engine engine(options);
    engine.ok("scene.new", R"({"path": "player.scene.json"})");
    engine.ok("entity.create", R"({"id": "player"})");

    engine.fails("scene.save", R"({"root": "player"})", command::code::kPermissionDenied);
    CHECK(engine.session->world().scene_root().empty());

    // A dry run's batch puts the root back with the rest of the world.
    engine.ok("batch", R"({"dry_run": true, "commands": [
        {"command": "scene.save", "params": {"root": "player"}}]})");
    CHECK(engine.session->world().scene_root().empty());
}

TEST_CASE(
    "model.bake_maps bakes again when a part or material is renamed and nothing else changes") {
    const std::string root = "command_mesh_maps_rename_project";
    std::filesystem::remove_all(root);
    REQUIRE(slash::platform::create_directories(root + "/props").ok());
    const auto write_model = [&](std::string_view low_name) {
        REQUIRE(slash::platform::write_file(
                    root + "/props/pair.model.json",
                    R"({"format": 1, "parts": [{"name": ")" + std::string(low_name) +
                        R"(", "shape": "box", "size": [1, 1, 1], "position": [0, 0.5, 0]},
                  {"name": "high", "shape": "box", "size": [0.5, 0.5, 0.5],
                   "position": [0, 1.25, 0]}]})")
                    .ok());
    };
    write_model("low");
    command::SessionOptions options;
    options.project_root = root;
    Engine engine(options);
    const char* const call =
        R"({"path": "props/pair.model.json", "size": 16, "rays": 2, "maps": ["part_id"]})";

    const json::Value made = engine.ok("model.bake_maps", call);
    CHECK(made.find("parts")->as_array()[0].find("name")->as_string() == "low");
    CHECK(engine.ok("model.bake_maps", call).find("cached")->as_bool());

    write_model("base_box");
    const json::Value renamed = engine.ok("model.bake_maps", call);
    CHECK(renamed.find("cached") == nullptr);
    CHECK(renamed.find("parts")->as_array()[0].find("name")->as_string() == "base_box");
    std::filesystem::remove_all(root);
}

TEST_CASE("display.set changes nothing when its path_trace can't be applied") {
    auto platform = slash::platform::Platform::create({.headless = true});
    REQUIRE(platform.ok());
    auto loop = slash::platform::Loop::create(platform.value(), {.tick_hz = 60.0, .max_ticks = 10});
    REQUIRE(loop.ok());
    const auto device = render::create_software_device();
    Engine engine;
    command::register_live_commands(
        engine.commands,
        {.platform = &platform.value(), .loop = &loop.value(), .renderer = device.get()});
    const json::Value before = *engine.ok("display.list").find("scaling");
    const command::Reply refused =
        engine.fails("display.set", R"({"scaling": {"scale": 0.5}, "path_trace": {}})",
                     command::code::kInvalidArgument);
    CHECK(contains(refused.message, "/path_trace"));
    CHECK(*engine.ok("display.list").find("scaling") == before);
}
