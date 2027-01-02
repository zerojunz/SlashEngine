#include "slash/command/builtin.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/history/recorder.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/scene.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <sstream>
#include <string>
#include <thread>

using namespace slash;

namespace {

std::filesystem::path make_temp_dir(const char* prefix) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::ostringstream tid;
    tid << std::this_thread::get_id();
    return std::filesystem::temp_directory_path() /
           (std::string(prefix) + "-" + std::to_string(stamp) + "-" + tid.str());
}

}

TEST_CASE("Delta undo stores only touched entities and roundtrips create/edit/destroy") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions opts;
    opts.capture_logs = false;
    command::Session session(components, commands, opts);

    for (int i = 0; i < 120; ++i) {
        const std::string id = "prop_" + std::to_string(i);
        auto e = session.world().create(id);
        REQUIRE(e.ok());
        world::Transform3D tr;
        tr.position = {static_cast<real_t>(i), static_cast<real_t>(0), static_cast<real_t>(0)};
        session.world().ecs().emplace<world::Transform3D>(e.value(), tr);
    }

    const json::Value initial_scene = world::save_scene(session.world());

    json::Value move_params = json::Object{};
    move_params["id"] = "prop_42";
    move_params["components"] =
        json::Object{{"Transform3D", json::Object{{"position", json::Array{99.0, 5.0, -3.0}}}}};
    const command::Reply r1 = session.call("component.set", move_params);
    REQUIRE_MESSAGE(r1.ok, r1.message);

    CHECK(session.undo_delta_steps() == 1U);
    CHECK(session.undo_full_snapshot_steps() == 0U);
    CHECK(session.undo_touched_entities(0U) == 1U);

    const json::Value moved_scene = world::save_scene(session.world());
    CHECK(moved_scene != initial_scene);

    json::Value spawn_params = json::Object{};
    spawn_params["id"] = "hero";
    spawn_params["components"] =
        json::Object{{"Transform3D", json::Object{{"position", json::Array{1.0, 2.0, 3.0}}}}};
    const command::Reply r2 = session.call("entity.create", spawn_params);
    REQUIRE_MESSAGE(r2.ok, r2.message);
    CHECK(session.undo_delta_steps() == 2U);
    CHECK(session.undo_touched_entities(1U) == 1U);

    json::Value del_params = json::Object{};
    del_params["id"] = "prop_7";
    const command::Reply r3 = session.call("entity.destroy", del_params);
    REQUIRE_MESSAGE(r3.ok, r3.message);
    CHECK(session.undo_delta_steps() == 3U);
    CHECK(session.undo_touched_entities(2U) == 1U);

    const json::Value final_scene = world::save_scene(session.world());

    REQUIRE(session.undo().ok);
    CHECK((session.world().find("prop_7") != entt::null));
    REQUIRE(session.undo().ok);
    CHECK((session.world().find("hero") == entt::null));
    REQUIRE(session.undo().ok);
    CHECK(world::save_scene(session.world()) == initial_scene);

    REQUIRE(session.redo().ok);
    CHECK(world::save_scene(session.world()) == moved_scene);
    REQUIRE(session.redo().ok);
    CHECK((session.world().find("hero") != entt::null));
    REQUIRE(session.redo().ok);
    CHECK(world::save_scene(session.world()) == final_scene);
}

TEST_CASE("Delta undo composes across merge_undo and cancels no-op create-destroy") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions opts;
    opts.capture_logs = false;
    command::Session session(components, commands, opts);

    auto base_e = session.world().create("actor");
    REQUIRE(base_e.ok());
    session.world().ecs().emplace<world::Transform3D>(base_e.value());
    const json::Value start_scene = world::save_scene(session.world());

    REQUIRE(session
                .call("component.set",
                      json::Object{
                          {"id", "actor"},
                          {"components",
                           json::Object{{"Transform3D",
                                         json::Object{{"position", json::Array{1.0, 0.0, 0.0}}}}}}})
                .ok);
    REQUIRE(session
                .call("entity.create",
                      json::Object{{"id", "temp_item"},
                                   {"components", json::Object{{"Transform3D", json::Object{}}}}})
                .ok);
    REQUIRE(session.call("entity.destroy", json::Object{{"id", "temp_item"}}).ok);
    REQUIRE(session
                .call("component.set",
                      json::Object{
                          {"id", "actor"},
                          {"components",
                           json::Object{{"Transform3D",
                                         json::Object{{"position", json::Array{5.0, 2.0, 0.0}}}}}}})
                .ok);

    session.merge_undo(4U, "Move actor cleanly");
    CHECK(session.undo_labels().size() == 1U);
    CHECK(session.undo_delta_steps() == 1U);
    CHECK(session.undo_full_snapshot_steps() == 0U);
    CHECK(session.undo_touched_entities(0U) == 1U);

    const json::Value after_scene = world::save_scene(session.world());
    REQUIRE(session.undo().ok);
    CHECK(world::save_scene(session.world()) == start_scene);
    REQUIRE(session.redo().ok);
    CHECK(world::save_scene(session.world()) == after_scene);
}

TEST_CASE("Delta undo preserves hierarchy references, history recording, and dry_run rollback") {
    const std::filesystem::path dir = make_temp_dir("slash_delta_undo");
    struct CleanDir {
        std::filesystem::path path;
        ~CleanDir() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } clean{dir};
    REQUIRE(platform::create_directories(dir.string()).ok());

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);

    history::RecorderOptions hopt;
    hopt.project_root = dir.string();
    hopt.writer = {.machine = "test-machine", .session = "test-session"};
    auto recorder = history::Recorder::open(std::move(hopt));
    REQUIRE_MESSAGE(recorder.ok(), recorder.error().message);

    command::SessionOptions opts;
    opts.project_root = dir.string();
    opts.capture_logs = false;
    opts.history = recorder.value().get();
    command::Session session(components, commands, opts);

    auto sub = session.subscribe({"command"}, {});
    REQUIRE(sub.ok());

    REQUIRE(session
                .call("entity.create",
                      json::Object{{"id", "child_node"},
                                   {"components", json::Object{{"Transform3D", json::Object{}}}}})
                .ok);
    REQUIRE(session
                .call("entity.create",
                      json::Object{
                          {"id", "parent_node"},
                          {"components",
                           json::Object{{"Transform3D",
                                         json::Object{{"children", json::Array{"child_node"}}}}}}})
                .ok);

    const json::Value linked_scene = world::save_scene(session.world());

    const command::Reply dry = session.call(
        "component.set",
        json::Object{
            {"id", "child_node"},
            {"components",
             json::Object{{"Transform3D", json::Object{{"position", json::Array{7.0, 8.0, 9.0}}}}}},
            {"dry_run", true}});
    REQUIRE_MESSAGE(dry.ok, dry.message);
    CHECK(world::save_scene(session.world()) == linked_scene);

    REQUIRE(session.undo().ok);
    CHECK((session.world().find("parent_node") == entt::null));
    REQUIRE(session.undo().ok);
    CHECK((session.world().find("child_node") == entt::null));
    REQUIRE(session.redo().ok);
    REQUIRE(session.redo().ok);
    CHECK(world::save_scene(session.world()) == linked_scene);

    auto events = session.read_events(sub.value(), 32U);
    REQUIRE(events.has_value());
    CHECK(events->events.size() >= 6U);
}
