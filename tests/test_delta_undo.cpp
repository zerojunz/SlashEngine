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
    REQUIRE(events->events.size() >= 6U);
    bool saw_undo_remove = false;
    bool saw_redo_add = false;
    for (const json::Value& ev : events->events) {
        const json::Value* cmd = ev.find("command");
        const json::Value* changes = ev.find("changes");
        if (cmd == nullptr || changes == nullptr || !cmd->is_string() || !changes->is_object()) {
            continue;
        }
        if (cmd->as_string() == "undo") {
            if (const json::Value* rem = changes->find("removed");
                rem != nullptr && rem->is_array() && !rem->as_array().empty()) {
                saw_undo_remove = true;
            }
        }
        if (cmd->as_string() == "redo") {
            if (const json::Value* add = changes->find("added");
                add != nullptr && add->is_array() && !add->as_array().empty()) {
                saw_redo_add = true;
            }
        }
    }
    CHECK(saw_undo_remove);
    CHECK(saw_redo_add);
}

TEST_CASE("Delta undo handles prefabs, scene parts, scene_root, component add/remove and "
          "mixed merge_undo") {
    const std::filesystem::path dir = make_temp_dir("slash_delta_undo_prefabs");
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
    command::Session::SavedWorld alt_world;
    commands.add(command::Command{
        .name = "test.open_world",
        .description = "Opens a saved world snapshot.",
        .capabilities = {command::Capability::Edit},
        .effect = command::Effect::Edit,
        .params = json::Object{{"type", "object"}, {"additionalProperties", false}},
        .handler = [&](command::Session& s, const json::Value&) -> command::Reply {
            auto opened = s.open_world(alt_world, "alt.scene.json", false, alt_world.scene);
            return opened ? command::Reply::success(json::Object{})
                          : command::Reply::failure(opened.error());
        },
    });
    command::SessionOptions opts;
    opts.project_root = dir.string();
    opts.capture_logs = false;
    command::Session session(components, commands, opts);

    REQUIRE(session.call("scene.new", json::Object{{"path", "tmpl.scene.json"}}).ok);
    REQUIRE(session
                .call("entity.create",
                      json::Object{
                          {"id", "hat"},
                          {"components",
                           json::Object{{"Transform2D",
                                         json::Object{{"position", json::Array{0.0, -8.0}}}}}}})
                .ok);
    REQUIRE(session
                .call("entity.create",
                      json::Object{{"id", "body"},
                                   {"components",
                                    json::Object{{"Transform2D",
                                                  json::Object{{"children", json::Array{"hat"}}}},
                                                 {"Sprite2D", json::Object{}}}}})
                .ok);
    REQUIRE(session.call("scene.save", json::Object{{"root", "body"}}).ok);

    REQUIRE(session.call("scene.new", json::Object{{"path", "main.scene.json"}}).ok);
    const json::Value empty_main = world::save_scene(session.world());

    REQUIRE(session
                .call("entity.create",
                      json::Object{
                          {"id", "hero"},
                          {"extends", "tmpl.scene.json"},
                          {"components",
                           json::Object{{"Transform2D",
                                         json::Object{{"position", json::Array{10.0, 0.0}}}}}}})
                .ok);
    CHECK(session.undo_delta_steps() >= 1U);
    const json::Value with_hero = world::save_scene(session.world());

    REQUIRE(session
                .call("component.set",
                      json::Object{
                          {"id", "hero/hat"},
                          {"components",
                           json::Object{{"Transform2D",
                                         json::Object{{"position", json::Array{0.0, -14.0}}}}}}})
                .ok);
    const json::Value with_hat_override = world::save_scene(session.world());

    REQUIRE(session.call("entity.destroy", json::Object{{"id", "hero/hat"}}).ok);
    CHECK((session.world().find("hero/hat") == entt::null));
    REQUIRE(session.undo().ok);
    CHECK((session.world().find("hero/hat") != entt::null));
    CHECK(world::save_scene(session.world()) == with_hat_override);

    REQUIRE(session.undo().ok);
    CHECK(world::save_scene(session.world()) == with_hero);
    REQUIRE(session.undo().ok);
    CHECK(world::save_scene(session.world()) == empty_main);
    REQUIRE(session.redo().ok);
    CHECK(world::save_scene(session.world()) == with_hero);

    REQUIRE(session
                .call("component.set",
                      json::Object{{"id", "hero"},
                                   {"components", json::Object{{"Collider2D", json::Object{}}}}})
                .ok);
    CHECK(session.world().ecs().all_of<world::Collider2D>(session.world().find("hero")));
    REQUIRE(session
                .call("component.remove",
                      json::Object{{"id", "hero"}, {"components", json::Array{"Collider2D"}}})
                .ok);
    CHECK_FALSE(session.world().ecs().all_of<world::Collider2D>(session.world().find("hero")));
    REQUIRE(session.undo().ok);
    CHECK(session.world().ecs().all_of<world::Collider2D>(session.world().find("hero")));
    REQUIRE(session.undo().ok);
    CHECK_FALSE(session.world().ecs().all_of<world::Collider2D>(session.world().find("hero")));

    REQUIRE(session.call("scene.save", json::Object{{"root", "hero"}}).ok);
    const json::Value before_mixed = world::save_scene(session.world());
    {
        world::World alt(components);
        auto alt_e = alt.create("alt_root");
        REQUIRE(alt_e.ok());
        alt.ecs().emplace<world::Transform2D>(alt_e.value());
        alt_world = {world::save_scene(alt), alt.prefab_links()};
    }
    REQUIRE(session
                .call("entity.create",
                      json::Object{{"id", "extra"},
                                   {"components", json::Object{{"Transform2D", json::Object{}}}}})
                .ok);
    REQUIRE(session.call("test.open_world", json::Object{}).ok);
    CHECK((session.world().find("alt_root") != entt::null));
    session.merge_undo(2U, "Edit then open alt");
    CHECK(session.undo_full_snapshot_steps() >= 1U);
    REQUIRE(session.undo().ok);
    CHECK(world::save_scene(session.world()) == before_mixed);
    CHECK((session.world().find("extra") == entt::null));
    REQUIRE(session.redo().ok);
    CHECK((session.world().find("alt_root") != entt::null));
}

TEST_CASE("compose_world_deltas handles destroy-recreate, modify-destroy, root changes, and "
          "revert cancellation") {
    world::ComponentRegistry components;
    world::register_builtin_components(components);

    world::World w(components);
    auto a = w.create("a");
    REQUIRE(a.ok());
    w.ecs().emplace<world::Transform3D>(a.value());
    w.set_scene_root("a");
    const json::Value s0 = world::save_scene(w);
    const world::PrefabLinks l0 = w.prefab_links();

    w.destroy(a.value());
    w.set_scene_root("");
    const json::Value s1 = world::save_scene(w);
    const world::PrefabLinks l1 = w.prefab_links();

    auto a2 = w.create("a");
    REQUIRE(a2.ok());
    world::Transform3D moved;
    moved.position = {static_cast<real_t>(3), static_cast<real_t>(4), static_cast<real_t>(5)};
    w.ecs().emplace<world::Transform3D>(a2.value(), moved);
    w.set_scene_root("a");
    const json::Value s2 = world::save_scene(w);
    const world::PrefabLinks l2 = w.prefab_links();

    const world::WorldDelta d01 = world::compute_world_delta(components, s0, l0, s1, l1);
    const world::WorldDelta d12 = world::compute_world_delta(components, s1, l1, s2, l2);
    const world::WorldDelta d02 = world::compose_world_deltas(d01, d12);

    REQUIRE(world::apply_world_delta(w, d02, true).ok());
    CHECK(world::save_scene(w) == s0);
    CHECK(w.scene_root() == "a");
    REQUIRE(world::apply_world_delta(w, d01, false).ok());
    CHECK(world::save_scene(w) == s1);
    CHECK(w.scene_root().empty());
    REQUIRE(world::apply_world_delta(w, d01, true).ok());
    CHECK(world::save_scene(w) == s0);
    CHECK(w.scene_root() == "a");
    REQUIRE(world::apply_world_delta(w, d02, false).ok());
    CHECK(world::save_scene(w) == s2);
    CHECK(w.scene_root() == "a");

    const world::WorldDelta d20 = world::compute_world_delta(components, s2, l2, s0, l0);
    const world::WorldDelta roundtrip = world::compose_world_deltas(d02, d20);
    CHECK(roundtrip.empty());

    REQUIRE(world::apply_world_delta(w, d02, true).ok());
    const world::WorldDelta d_mod_del = world::compose_world_deltas(d02, d20);
    CHECK(d_mod_del.empty());
    const world::WorldDelta d_modify_then_destroy =
        world::compose_world_deltas(d02, world::compute_world_delta(components, s2, l2, s1, l1));
    CHECK(d_modify_then_destroy.root_before == "a");
    CHECK(d_modify_then_destroy.root_after.empty());
    REQUIRE(world::apply_world_delta(w, d_modify_then_destroy, false).ok());
    CHECK(world::save_scene(w) == s1);
    CHECK(w.scene_root().empty());
    REQUIRE(world::apply_world_delta(w, d_modify_then_destroy, true).ok());
    CHECK(world::save_scene(w) == s0);
    CHECK(w.scene_root() == "a");
}
