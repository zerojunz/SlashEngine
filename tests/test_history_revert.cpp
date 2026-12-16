#include "../engine/history/src/pointer.hpp"

#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/history/diff.hpp"
#include "slash/history/log.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/revert.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace json = slash::json;
namespace history = slash::history;
namespace platform = slash::platform;

namespace {

struct TempDir {
    std::string path;

    explicit TempDir(std::string name) : path(std::move(name)) {
        std::filesystem::remove_all(path);
        REQUIRE(platform::create_directories(path).ok());
    }
    ~TempDir() { std::filesystem::remove_all(path); }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
};

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

json::Value change_value(std::optional<json::Value> before, std::optional<json::Value> after) {
    json::Object object;
    if (before.has_value()) {
        object["before"] = std::move(*before);
    }
    if (after.has_value()) {
        object["after"] = std::move(*after);
    }
    return json::Value(std::move(object));
}

history::EntryInput world_entry(std::string client, std::string command, std::string scene) {
    history::EntryInput input;
    input.client = std::move(client);
    input.command = std::move(command);
    input.params = json::Object{};
    input.world.scene = std::move(scene);
    return input;
}

history::EntryInput file_entry(std::string path, std::optional<std::string> before,
                               std::optional<std::string> after) {
    history::EntryInput input;
    input.client = "agent";
    input.command = "file.write";
    input.params = json::Object{};
    input.files.push_back(history::FileEdit{std::move(path), std::move(before), std::move(after)});
    return input;
}

struct RevertFixture {
    TempDir root;
    std::shared_ptr<std::int64_t> now;
    std::unique_ptr<history::Recorder> recorder;
    std::map<std::string, json::Value, std::less<>> scenes;
    std::map<std::string, std::optional<std::string>, std::less<>> files;
    bool fail_scene = false;
    history::Writer writer{"m1", "s1"};

    explicit RevertFixture(std::string name)
        : root("history_revert_" + std::move(name)),
          now(std::make_shared<std::int64_t>(1795352703120)) {
        history::RecorderOptions options;
        options.project_root = root.path;
        options.writer = writer;
        options.clock = [this] { return *now; };
        auto opened = history::Recorder::open(std::move(options));
        REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? std::string() : opened.error().message));
        recorder = std::move(opened).value();
    }

    std::string record(history::EntryInput input) {
        *now += 4000;
        auto id = recorder->record(input);
        REQUIRE_MESSAGE(id.ok(), (id.ok() ? std::string() : id.error().message));
        REQUIRE(id.value().size() == 64);
        return id.value();
    }

    std::vector<history::Change> changes() {
        auto read = history::read_changes(recorder->store());
        REQUIRE_MESSAGE(read.ok(), (read.ok() ? std::string() : read.error().message));
        return std::move(read).value();
    }

    history::RevertSource source() {
        history::RevertSource out;
        out.scene = [this](const std::string& scene) -> slash::Result<json::Value> {
            if (fail_scene) {
                return slash::make_error(slash::ErrorCode::NotFound, "scene cannot be read");
            }
            const auto it = scenes.find(scene);
            if (it == scenes.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no scene " + scene);
            }
            return it->second;
        };
        out.file = [this](const std::string& path) -> slash::Result<std::optional<std::string>> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return std::optional<std::string>{};
            }
            return it->second;
        };
        return out;
    }

    slash::Result<history::RevertPlan> plan(std::vector<std::string> targets,
                                            bool include_later = false) {
        return history::plan_revert(recorder->store(), changes(), std::move(targets), include_later,
                                    source());
    }
};

} // namespace

TEST_CASE("test_history_revert reverting a field set puts its before back") {
    RevertFixture f("field");
    const std::string scene = "levels/yard.scene.json";
    f.scenes[scene] = parse(R"({
        "entities": {
            "crate": {"components": {"Transform2D": {"position": [96, 180]}}}
        }
    })");
    history::EntryInput input = world_entry("agent", "component.set", scene);
    input.world.changed = json::Object{
        {"crate", json::Object{{"Transform2D",
                                json::Object{{"/position",
                                              change_value(json::Value(json::Array{64, 180}),
                                                           json::Value(json::Array{96, 180}))}}}}}};
    const std::string id = f.record(std::move(input));

    auto plan = f.plan({id});
    REQUIRE(plan.ok());
    CHECK(plan.value().entries == std::vector<std::string>{id});
    CHECK(plan.value().conflicts.empty());
    CHECK(plan.value().files.empty());
    REQUIRE(plan.value().scenes.contains(scene));
    CHECK(plan.value().scenes.at(scene) == parse(R"({
        "entities": {
            "crate": {"components": {"Transform2D": {"position": [64, 180]}}}
        }
    })"));
}

TEST_CASE("test_history_revert a change in the middle of ten reverts alone when nothing later "
          "touched it") {
    RevertFixture f("ten");
    const std::string scene = "levels/ten.scene.json";
    std::vector<std::string> ids(11);
    json::Object after_entities;
    for (int i = 1; i <= 10; ++i) {
        const std::string name = "e" + std::to_string(i);
        after_entities[name] = parse(json::write(json::Value(json::Object{
            {"components",
             json::Object{
                 {"Transform2D", json::Object{{"position", json::Value(json::Array{i, 0})}}}}}})));
        history::EntryInput input = world_entry("agent", "component.set", scene);
        input.world.changed = json::Object{
            {name, json::Object{{"Transform2D",
                                 json::Object{{"/position",
                                               change_value(json::Value(json::Array{0, 0}),
                                                            json::Value(json::Array{i, 0}))}}}}}};
        ids[static_cast<std::size_t>(i)] = f.record(std::move(input));
    }
    f.scenes[scene] = json::Value(json::Object{{"entities", std::move(after_entities)}});

    auto plan = f.plan({ids[5]});
    REQUIRE(plan.ok());
    CHECK(plan.value().entries == std::vector<std::string>{ids[5]});
    CHECK(plan.value().conflicts.empty());
    REQUIRE(plan.value().scenes.contains(scene));
    const json::Value& changed = plan.value().scenes.at(scene);
    json::Value expected = f.scenes.at(scene);
    expected.find("entities")
        ->find("e5")
        ->find("components")
        ->find("Transform2D")
        ->as_object()["position"] = json::Value(json::Array{0, 0});
    CHECK(changed == expected);
    for (int i = 1; i <= 10; ++i) {
        const std::string name = "e" + std::to_string(i);
        const json::Value* position = changed.find("entities")
                                          ->find(name)
                                          ->find("components")
                                          ->find("Transform2D")
                                          ->find("position");
        REQUIRE(position != nullptr);
        CHECK(*position ==
              (i == 5 ? json::Value(json::Array{0, 0}) : json::Value(json::Array{i, 0})));
    }
}

TEST_CASE("test_history_revert a field changed later is a conflict naming the later entry") {
    RevertFixture f("conflict");
    const std::string scene = "levels/yard.scene.json";
    f.scenes[scene] =
        parse(R"({"entities": {"crate": {"components": {"Transform2D": {"x": 3}}}}})");
    history::EntryInput a = world_entry("agent", "component.set", scene);
    a.world.changed = json::Object{
        {"crate",
         json::Object{
             {"Transform2D", json::Object{{"/x", change_value(json::Value(1), json::Value(2))}}}}}};
    const std::string id_a = f.record(std::move(a));
    history::EntryInput b = world_entry("editor", "component.set", scene);
    b.world.changed = json::Object{
        {"crate",
         json::Object{
             {"Transform2D", json::Object{{"/x", change_value(json::Value(2), json::Value(3))}}}}}};
    const std::string id_b = f.record(std::move(b));
    REQUIRE(f.recorder->label_client("nudged the crate", "editor").ok());

    auto plan = f.plan({id_a});
    REQUIRE(plan.ok());
    CHECK(plan.value().entries == std::vector<std::string>{id_a});
    REQUIRE(plan.value().conflicts.size() == 1);
    const history::RevertConflict& conflict = plan.value().conflicts.front();
    CHECK(conflict.kind == "field");
    CHECK(conflict.entry == id_a);
    CHECK(conflict.scene == scene);
    CHECK(conflict.id == "crate");
    CHECK(conflict.component == "Transform2D");
    CHECK(conflict.pointer == "/x");
    REQUIRE(conflict.expected.has_value());
    CHECK(*conflict.expected == json::Value(2));
    REQUIRE(conflict.now.has_value());
    CHECK(*conflict.now == json::Value(3));
    REQUIRE(conflict.later.size() == 1);
    CHECK(conflict.later.front().id == id_b);
    CHECK(conflict.later.front().client == "editor");
    CHECK(conflict.later.front().label == "nudged the crate");
    CHECK(plan.value().scenes.empty());
}

TEST_CASE("test_history_revert include_later reverts the blockers first, newest first") {
    RevertFixture f("include_later");
    const std::string scene = "levels/yard.scene.json";
    f.scenes[scene] =
        parse(R"({"entities": {"crate": {"components": {"Transform2D": {"x": 3}}}}})");
    history::EntryInput a = world_entry("agent", "component.set", scene);
    a.world.changed = json::Object{
        {"crate",
         json::Object{
             {"Transform2D", json::Object{{"/x", change_value(json::Value(1), json::Value(2))}}}}}};
    const std::string id_a = f.record(std::move(a));
    history::EntryInput b = world_entry("editor", "component.set", scene);
    b.world.changed = json::Object{
        {"crate",
         json::Object{
             {"Transform2D", json::Object{{"/x", change_value(json::Value(2), json::Value(3))}}}}}};
    const std::string id_b = f.record(std::move(b));

    auto plan = f.plan({id_a}, true);
    REQUIRE(plan.ok());
    CHECK(plan.value().conflicts.empty());
    CHECK(plan.value().entries == std::vector<std::string>{id_b, id_a});
    REQUIRE(plan.value().scenes.contains(scene));
    CHECK(plan.value().scenes.at(scene) ==
          parse(R"({"entities": {"crate": {"components": {"Transform2D": {"x": 1}}}}})"));
}

TEST_CASE("test_history_revert added and removed entities revert, and conflict when the world "
          "moved on") {
    const std::string scene = "levels/yard.scene.json";
    const json::Value form = parse(R"({"components": {"Transform2D": {"position": [1, 2]}}})");
    {
        RevertFixture f("add");
        f.scenes[scene] = parse(
            R"({"entities": {"crate": {"components": {"Transform2D": {"position": [1, 2]}}}}})");
        history::EntryInput input = world_entry("agent", "entity.create", scene);
        input.world.added = json::Object{{"crate", form}};
        const std::string id = f.record(std::move(input));
        auto plan = f.plan({id});
        REQUIRE(plan.ok());
        CHECK(plan.value().conflicts.empty());
        REQUIRE(plan.value().scenes.contains(scene));
        CHECK(plan.value().scenes.at(scene).find("entities")->find("crate") == nullptr);
    }
    {
        RevertFixture f("remove");
        f.scenes[scene] = parse(R"({"entities": {}})");
        history::EntryInput input = world_entry("agent", "entity.destroy", scene);
        input.world.removed = json::Object{{"crate", form}};
        const std::string id = f.record(std::move(input));
        auto plan = f.plan({id});
        REQUIRE(plan.ok());
        CHECK(plan.value().conflicts.empty());
        REQUIRE(plan.value().scenes.contains(scene));
        CHECK(plan.value().scenes.at(scene) == parse(R"({
            "entities": {
                "crate": {"components": {"Transform2D": {"position": [1, 2]}}}
            }
        })"));
    }
    {
        RevertFixture f("add_conflict");
        f.scenes[scene] = parse(
            R"({"entities": {"crate": {"components": {"Transform2D": {"position": [9, 9]}}}}})");
        history::EntryInput input = world_entry("agent", "entity.create", scene);
        input.world.added = json::Object{{"crate", form}};
        const std::string id = f.record(std::move(input));
        auto plan = f.plan({id});
        REQUIRE(plan.ok());
        REQUIRE(plan.value().conflicts.size() == 1);
        CHECK(plan.value().conflicts.front().kind == "added");
        CHECK(plan.value().conflicts.front().entry == id);
        CHECK(plan.value().conflicts.front().id == "crate");
        CHECK(plan.value().scenes.empty());

        f.scenes[scene] = parse(R"({"entities": {}})");
        auto gone = f.plan({id});
        REQUIRE(gone.ok());
        REQUIRE(gone.value().conflicts.size() == 1);
        CHECK(gone.value().conflicts.front().kind == "added");
    }
    {
        RevertFixture f("remove_conflict");
        f.scenes[scene] = parse(
            R"({"entities": {"crate": {"components": {"Transform2D": {"position": [3, 4]}}}}})");
        history::EntryInput input = world_entry("agent", "entity.destroy", scene);
        input.world.removed = json::Object{{"crate", form}};
        const std::string id = f.record(std::move(input));
        auto plan = f.plan({id});
        REQUIRE(plan.ok());
        REQUIRE(plan.value().conflicts.size() == 1);
        CHECK(plan.value().conflicts.front().kind == "removed");
        CHECK(plan.value().conflicts.front().entry == id);
        CHECK(plan.value().conflicts.front().id == "crate");
        CHECK(plan.value().scenes.empty());
    }
}

TEST_CASE("test_history_revert whole components revert") {
    const std::string scene = "levels/yard.scene.json";
    const json::Value sprite = parse(R"({"texture": "crate.png"})");
    {
        RevertFixture f("component_add");
        f.scenes[scene] = parse(R"({
            "entities": {
                "crate": {"components": {
                    "Transform2D": {"position": [1, 2]},
                    "Sprite2D": {"texture": "crate.png"}
                }}
            }
        })");
        history::EntryInput input = world_entry("agent", "component.set", scene);
        input.world.changed = json::Object{
            {"crate",
             json::Object{{"Sprite2D", json::Object{{"", change_value(std::nullopt, sprite)}}}}}};
        const std::string id = f.record(std::move(input));
        auto plan = f.plan({id});
        REQUIRE(plan.ok());
        CHECK(plan.value().conflicts.empty());
        REQUIRE(plan.value().scenes.contains(scene));
        CHECK(plan.value().scenes.at(scene) == parse(R"({
            "entities": {
                "crate": {"components": {"Transform2D": {"position": [1, 2]}}}
            }
        })"));
    }
    {
        RevertFixture f("component_remove");
        f.scenes[scene] = parse(
            R"({"entities": {"crate": {"components": {"Transform2D": {"position": [1, 2]}}}}})");
        history::EntryInput input = world_entry("agent", "component.remove", scene);
        input.world.changed = json::Object{
            {"crate",
             json::Object{{"Sprite2D", json::Object{{"", change_value(sprite, std::nullopt)}}}}}};
        const std::string id = f.record(std::move(input));
        auto plan = f.plan({id});
        REQUIRE(plan.ok());
        CHECK(plan.value().conflicts.empty());
        REQUIRE(plan.value().scenes.contains(scene));
        CHECK(plan.value().scenes.at(scene) == parse(R"({
            "entities": {
                "crate": {"components": {
                    "Transform2D": {"position": [1, 2]},
                    "Sprite2D": {"texture": "crate.png"}
                }}
            }
        })"));
    }
}

TEST_CASE("test_history_revert entity IDs with slashes and tildes revert") {
    RevertFixture f("escaped_ids");
    const std::string scene = "levels/yard.scene.json";
    f.scenes[scene] = parse(R"({
        "entities": {
            "gun/barrel": {"components": {"Transform2D": {"position": [8, 0]}}},
            "a~b": {"components": {"Transform2D": {"position": [9, 0]}}}
        }
    })");
    history::EntryInput barrel = world_entry("agent", "component.set", scene);
    barrel.world.changed = json::Object{
        {"gun/barrel",
         json::Object{
             {"Transform2D",
              json::Object{{"/position", change_value(json::Value(json::Array{1, 0}),
                                                      json::Value(json::Array{8, 0}))}}}}}};
    const std::string id_barrel = f.record(std::move(barrel));
    history::EntryInput tilde = world_entry("agent", "component.set", scene);
    tilde.world.changed = json::Object{
        {"a~b", json::Object{
                    {"Transform2D",
                     json::Object{{"/position", change_value(json::Value(json::Array{2, 0}),
                                                             json::Value(json::Array{9, 0}))}}}}}};
    const std::string id_tilde = f.record(std::move(tilde));

    auto plan = f.plan({id_barrel, id_tilde});
    REQUIRE(plan.ok());
    CHECK(plan.value().conflicts.empty());
    REQUIRE(plan.value().scenes.contains(scene));
    CHECK(plan.value().scenes.at(scene) == parse(R"({
        "entities": {
            "gun/barrel": {"components": {"Transform2D": {"position": [1, 0]}}},
            "a~b": {"components": {"Transform2D": {"position": [2, 0]}}}
        }
    })"));
}

TEST_CASE("test_history_revert values stored as objects revert whole") {
    RevertFixture f("objects");
    const std::string scene = "levels/yard.scene.json";
    const std::string before(5000, 'a');
    const std::string after(5000, 'b');
    f.scenes[scene] = parse(json::write(json::Value(json::Object{
        {"entities",
         json::Object{
             {"crate",
              json::Object{{"components",
                            json::Object{{"TileMapLayer", json::Object{{"rows", after}}}}}}}}}})));
    history::EntryInput input = world_entry("agent", "component.set", scene);
    input.world.changed = json::Object{
        {"crate", json::Object{{"TileMapLayer",
                                json::Object{{"/rows", change_value(json::Value(before),
                                                                    json::Value(after))}}}}}};
    const std::string id = f.record(std::move(input));

    auto lines = f.recorder->store().read_log(f.writer);
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 1);
    const json::Value* reference = lines.value()
                                       .front()
                                       .find("world")
                                       ->find("changed")
                                       ->find("crate")
                                       ->find("TileMapLayer")
                                       ->find("/rows")
                                       ->find("before");
    REQUIRE(reference != nullptr);
    REQUIRE(reference->is_object());
    const json::Value* hash = reference->find("$object");
    REQUIRE(hash != nullptr);
    CHECK(hash->as_string() ==
          slash::sha256_hex(json::write(json::Value(before), json::Style::Compact)));

    auto loaded = history::load_objects(f.recorder->store(), *reference);
    REQUIRE(loaded.ok());
    CHECK(loaded.value() == json::Value(before));

    auto missing_load = history::load_objects(
        f.recorder->store(),
        parse(
            R"({"$object": "0000000000000000000000000000000000000000000000000000000000000000"})"));
    CHECK_FALSE(missing_load.ok());

    auto plan = f.plan({id});
    REQUIRE(plan.ok());
    CHECK(plan.value().conflicts.empty());
    REQUIRE(plan.value().scenes.contains(scene));
    const json::Value* reverted = plan.value()
                                      .scenes.at(scene)
                                      .find("entities")
                                      ->find("crate")
                                      ->find("components")
                                      ->find("TileMapLayer")
                                      ->find("rows");
    REQUIRE(reverted != nullptr);
    CHECK(*reverted == json::Value(before));

    history::EntryInput broken = world_entry("agent", "component.set", scene);
    broken.world.changed = json::Object{
        {"crate",
         json::Object{
             {"TileMapLayer",
              json::Object{
                  {"/rows",
                   change_value(
                       json::Value(1),
                       parse(
                           R"({"$object": "0000000000000000000000000000000000000000000000000000000000000000"})"))}}}}}};
    const std::string broken_id = f.record(std::move(broken));
    auto missing = f.plan({broken_id});
    REQUIRE(missing.ok());
    REQUIRE(missing.value().conflicts.size() == 1);
    CHECK(missing.value().conflicts.front().kind == "missing");
    CHECK(missing.value().conflicts.front().entry == broken_id);
    CHECK(missing.value().conflicts.front().scene == scene);
    CHECK(missing.value().conflicts.front().id == "crate");
    CHECK(missing.value().conflicts.front().component == "TileMapLayer");
    CHECK(missing.value().conflicts.front().pointer == "/rows");
}

TEST_CASE("test_history_revert files revert, merge, and conflict") {
    {
        RevertFixture f("file_before");
        f.files["notes.txt"] = std::string("two\n");
        const std::string id =
            f.record(file_entry("notes.txt", std::string("one\n"), std::string("two\n")));
        auto plan = f.plan({id});
        REQUIRE(plan.ok());
        CHECK(plan.value().conflicts.empty());
        REQUIRE(plan.value().files.size() == 1);
        CHECK(plan.value().files.front().path == "notes.txt");
        CHECK(plan.value().files.front().before == std::optional<std::string>("two\n"));
        CHECK(plan.value().files.front().after == std::optional<std::string>("one\n"));
    }
    {
        RevertFixture f("file_removed");
        f.files["new.txt"] = std::string("new\n");
        const std::string id = f.record(file_entry("new.txt", std::nullopt, std::string("new\n")));
        auto plan = f.plan({id});
        REQUIRE(plan.ok());
        CHECK(plan.value().conflicts.empty());
        REQUIRE(plan.value().files.size() == 1);
        CHECK(plan.value().files.front().before == std::optional<std::string>("new\n"));
        CHECK_FALSE(plan.value().files.front().after.has_value());
    }
    {
        RevertFixture f("file_merge");
        f.files["notes.txt"] = std::string("a\nB\nc\nD\n");
        const std::string id = f.record(
            file_entry("notes.txt", std::string("a\nb\nc\nd\n"), std::string("a\nB\nc\nd\n")));
        auto plan = f.plan({id});
        REQUIRE(plan.ok());
        CHECK(plan.value().conflicts.empty());
        REQUIRE(plan.value().files.size() == 1);
        CHECK(plan.value().files.front().before == std::optional<std::string>("a\nB\nc\nD\n"));
        CHECK(plan.value().files.front().after == std::optional<std::string>("a\nb\nc\nD\n"));
    }
    {
        RevertFixture f("file_conflict");
        f.files["notes.txt"] = std::string("a\nX\nc\n");
        const std::string id =
            f.record(file_entry("notes.txt", std::string("a\nb\nc\n"), std::string("a\nB\nc\n")));
        history::EntryInput later =
            file_entry("notes.txt", std::string("a\nX\nc\n"), std::string("a\nY\nc\n"));
        later.client = "editor";
        const std::string later_id = f.record(std::move(later));
        auto plan = f.plan({id});
        REQUIRE(plan.ok());
        REQUIRE(plan.value().conflicts.size() == 1);
        const history::RevertConflict& conflict = plan.value().conflicts.front();
        CHECK(conflict.kind == "file");
        CHECK(conflict.entry == id);
        CHECK(conflict.path == "notes.txt");
        CHECK(conflict.at == "lines 2-2");
        REQUIRE(conflict.later.size() == 1);
        CHECK(conflict.later.front().id == later_id);
        CHECK(conflict.later.front().client == "editor");
        CHECK(plan.value().files.empty());
    }
    {
        RevertFixture f("file_deleted");
        const std::string id =
            f.record(file_entry("gone.txt", std::string("old\n"), std::string("new\n")));
        auto plan = f.plan({id});
        REQUIRE(plan.ok());
        REQUIRE(plan.value().conflicts.size() == 1);
        CHECK(plan.value().conflicts.front().kind == "file");
        CHECK(plan.value().conflicts.front().path == "gone.txt");
        CHECK(plan.value().conflicts.front().at.empty());
        CHECK(plan.value().files.empty());
    }
    {
        RevertFixture f("file_binary");
        const std::string before("a\0b", 3);
        const std::string after("a\0c", 3);
        const std::string now_bytes("a\0d", 3);
        f.files["blob.bin"] = now_bytes;
        const std::string id = f.record(file_entry("blob.bin", before, after));
        auto plan = f.plan({id});
        REQUIRE(plan.ok());
        REQUIRE(plan.value().conflicts.size() == 1);
        CHECK(plan.value().conflicts.front().kind == "file");
        CHECK(plan.value().conflicts.front().path == "blob.bin");
        CHECK(plan.value().conflicts.front().at.empty());
        CHECK(plan.value().files.empty());
    }
}

TEST_CASE("test_history_revert two entries on one file give one file record") {
    RevertFixture f("one_file_record");
    f.files["notes.txt"] = std::string("v2\n");
    const std::string e1 =
        f.record(file_entry("notes.txt", std::string("v0\n"), std::string("v1\n")));
    const std::string e2 =
        f.record(file_entry("notes.txt", std::string("v1\n"), std::string("v2\n")));

    auto plan = f.plan({e1, e2});
    REQUIRE(plan.ok());
    CHECK(plan.value().conflicts.empty());
    CHECK(plan.value().entries == std::vector<std::string>{e2, e1});
    REQUIRE(plan.value().files.size() == 1);
    CHECK(plan.value().files.front().path == "notes.txt");
    CHECK(plan.value().files.front().before == std::optional<std::string>("v2\n"));
    CHECK(plan.value().files.front().after == std::optional<std::string>("v0\n"));
}

TEST_CASE("test_history_revert reverting a revert puts the change back") {
    RevertFixture f("revert_of_revert");
    const std::string scene = "levels/yard.scene.json";
    f.scenes[scene] =
        parse(R"({"entities": {"crate": {"components": {"Transform2D": {"x": 2}}}}})");
    history::EntryInput a = world_entry("agent", "component.set", scene);
    a.world.changed = json::Object{
        {"crate",
         json::Object{
             {"Transform2D", json::Object{{"/x", change_value(json::Value(1), json::Value(2))}}}}}};
    const std::string id_a = f.record(std::move(a));

    auto first = f.plan({id_a});
    REQUIRE(first.ok());
    REQUIRE(first.value().conflicts.empty());
    REQUIRE(first.value().scenes.contains(scene));
    const json::Value after = first.value().scenes.at(scene);
    CHECK(after == parse(R"({"entities": {"crate": {"components": {"Transform2D": {"x": 1}}}}})"));

    history::WorldChange diff = history::diff_worlds(f.scenes.at(scene), after, json::Value());
    diff.scene = scene;
    history::EntryInput revert_input;
    revert_input.client = "agent";
    revert_input.command = "history.revert";
    revert_input.world = std::move(diff);
    revert_input.files = first.value().files;
    revert_input.extra = json::Object{{"reverts", json::Array{id_a}}};
    const std::string id_revert = f.record(std::move(revert_input));

    // Move the in-memory state to what the first revert would do.
    f.scenes[scene] = after;
    for (const history::FileEdit& edit : first.value().files) {
        if (edit.after.has_value()) {
            f.files[edit.path] = edit.after;
        } else {
            f.files.erase(edit.path);
        }
    }

    auto second = f.plan({id_revert});
    REQUIRE(second.ok());
    CHECK(second.value().conflicts.empty());
    CHECK(second.value().entries == std::vector<std::string>{id_revert});
    REQUIRE(second.value().scenes.contains(scene));
    CHECK(second.value().scenes.at(scene) ==
          parse(R"({"entities": {"crate": {"components": {"Transform2D": {"x": 2}}}}})"));
}

TEST_CASE("test_history_revert a change saved with its scene reverts through the world only") {
    RevertFixture f("scene_save");
    const std::string scene = "yard.scene.json";
    const std::string v0 = json::write(parse(R"({"entities": {
            "crate": {"components": {"Transform2D": {"x": 1}}},
            "barrel": {"components": {"Transform2D": {"y": 5}}}
        }})"),
                                       json::Style::Compact);
    const std::string v1 = json::write(parse(R"({"entities": {
            "crate": {"components": {"Transform2D": {"x": 2}}},
            "barrel": {"components": {"Transform2D": {"y": 6}}}
        }})"),
                                       json::Style::Compact);
    f.scenes[scene] = parse(v1);
    f.files[scene] = v1;

    history::EntryInput b = world_entry("editor", "component.set", scene);
    b.world.changed = json::Object{
        {"barrel",
         json::Object{
             {"Transform2D", json::Object{{"/y", change_value(json::Value(5), json::Value(6))}}}}}};
    const std::string id_b = f.record(std::move(b));
    (void)id_b;

    f.recorder->hold("agent");
    history::EntryInput c = world_entry("agent", "component.set", scene);
    c.world.changed = json::Object{
        {"crate",
         json::Object{
             {"Transform2D", json::Object{{"/x", change_value(json::Value(1), json::Value(2))}}}}}};
    const std::string id_c = f.record(std::move(c));
    history::EntryInput save;
    save.client = "agent";
    save.command = "scene.save";
    save.params = json::Object{};
    save.files.push_back(history::FileEdit{scene, v0, v1});
    const std::string id_save = f.record(std::move(save));
    f.recorder->release();

    auto plan = f.plan({id_c, id_save});
    REQUIRE(plan.ok());
    CHECK(plan.value().conflicts.empty());
    REQUIRE(plan.value().scenes.contains(scene));
    CHECK(plan.value().scenes.at(scene) == parse(R"({
        "entities": {
            "crate": {"components": {"Transform2D": {"x": 1}}},
            "barrel": {"components": {"Transform2D": {"y": 6}}}
        }
    })"));
    CHECK(plan.value().files.empty());

    auto file_only = f.plan({id_save});
    REQUIRE(file_only.ok());
    CHECK(file_only.value().scenes.empty());
    REQUIRE(file_only.value().files.size() == 1);
    CHECK(file_only.value().files.front().path == scene);
    CHECK(file_only.value().files.front().before == std::optional<std::string>(v1));
    CHECK(file_only.value().files.front().after == std::optional<std::string>(v0));
    CHECK(file_only.value().scenes_touched == std::vector<std::string>{scene});
}

TEST_CASE("test_history_revert a scene that can't be read is one conflict") {
    RevertFixture f("scene_error");
    const std::string scene = "levels/yard.scene.json";
    history::EntryInput input = world_entry("agent", "component.set", scene);
    input.world.changed = json::Object{
        {"crate",
         json::Object{
             {"Transform2D", json::Object{{"/x", change_value(json::Value(1), json::Value(2))},
                                          {"/y", change_value(json::Value(1), json::Value(2))}}}}},
        {"sign", json::Object{
                     {"Transform2D",
                      json::Object{{"/position", change_value(json::Value(json::Array{0, 0}),
                                                              json::Value(json::Array{1, 0}))}}}}}};
    const std::string id = f.record(std::move(input));
    f.fail_scene = true;

    auto plan = f.plan({id});
    REQUIRE(plan.ok());
    REQUIRE(plan.value().conflicts.size() == 1);
    CHECK(plan.value().conflicts.front().kind == "scene");
    CHECK(plan.value().conflicts.front().entry == id);
    CHECK(plan.value().conflicts.front().scene == scene);
    CHECK(plan.value().scenes.empty());
    CHECK(plan.value().entries == std::vector<std::string>{id});
}

TEST_CASE("test_history_revert a field of an entity destroyed later is a conflict") {
    RevertFixture f("field_destroyed_later");
    const std::string scene = "levels/yard.scene.json";
    f.scenes[scene] = parse(R"({"entities": {}})");
    history::EntryInput a = world_entry("agent", "component.set", scene);
    a.world.changed = json::Object{
        {"crate",
         json::Object{{"Transform2D", json::Object{{"/rotation", change_value(json::Value(0.5),
                                                                              std::nullopt)}}}}}};
    const std::string id_a = f.record(std::move(a));
    history::EntryInput b = world_entry("editor", "entity.destroy", scene);
    b.world.removed = json::Object{{"crate", parse(R"({"components": {"Transform2D": {}}})")}};
    const std::string id_b = f.record(std::move(b));
    REQUIRE(f.recorder->label_client("tore down the crate", "editor").ok());

    auto plan = f.plan({id_a});
    REQUIRE(plan.ok());
    CHECK(plan.value().entries == std::vector<std::string>{id_a});
    REQUIRE(plan.value().conflicts.size() == 1);
    const history::RevertConflict& conflict = plan.value().conflicts.front();
    CHECK(conflict.kind == "field");
    CHECK(conflict.entry == id_a);
    CHECK(conflict.scene == scene);
    CHECK(conflict.id == "crate");
    CHECK(conflict.component == "Transform2D");
    CHECK(conflict.pointer == "/rotation");
    CHECK_FALSE(conflict.expected.has_value());
    CHECK_FALSE(conflict.now.has_value());
    REQUIRE(conflict.later.size() == 1);
    CHECK(conflict.later.front().id == id_b);
    CHECK(conflict.later.front().client == "editor");
    CHECK(conflict.later.front().label == "tore down the crate");
    CHECK(plan.value().scenes.empty());

    auto included = f.plan({id_a}, true);
    REQUIRE(included.ok());
    CHECK(included.value().conflicts.empty());
    CHECK(included.value().entries == std::vector<std::string>{id_b, id_a});
    REQUIRE(included.value().scenes.contains(scene));
    CHECK(included.value().scenes.at(scene) ==
          parse(R"({"entities": {"crate": {"components": {"Transform2D": {"rotation": 0.5}}}}})"));
}

TEST_CASE("test_history_revert a component of an entity destroyed later is a conflict") {
    RevertFixture f("component_destroyed_later");
    const std::string scene = "levels/yard.scene.json";
    const json::Value sprite = parse(R"({"texture": "crate.png"})");
    f.scenes[scene] = parse(R"({"entities": {}})");
    history::EntryInput a = world_entry("agent", "component.remove", scene);
    a.world.changed = json::Object{
        {"crate",
         json::Object{{"Sprite2D", json::Object{{"", change_value(sprite, std::nullopt)}}}}}};
    const std::string id_a = f.record(std::move(a));
    history::EntryInput b = world_entry("editor", "entity.destroy", scene);
    b.world.removed =
        json::Object{{"crate", parse(R"({"components": {"Transform2D": {"position": [1, 2]}}})")}};
    const std::string id_b = f.record(std::move(b));
    REQUIRE(f.recorder->label_client("tore down the crate", "editor").ok());

    auto plan = f.plan({id_a});
    REQUIRE(plan.ok());
    CHECK(plan.value().entries == std::vector<std::string>{id_a});
    REQUIRE(plan.value().conflicts.size() == 1);
    const history::RevertConflict& conflict = plan.value().conflicts.front();
    CHECK(conflict.kind == "field");
    CHECK(conflict.entry == id_a);
    CHECK(conflict.scene == scene);
    CHECK(conflict.id == "crate");
    CHECK(conflict.component == "Sprite2D");
    CHECK(conflict.pointer.empty());
    CHECK_FALSE(conflict.expected.has_value());
    CHECK_FALSE(conflict.now.has_value());
    REQUIRE(conflict.later.size() == 1);
    CHECK(conflict.later.front().id == id_b);
    CHECK(conflict.later.front().client == "editor");
    CHECK(conflict.later.front().label == "tore down the crate");
    CHECK(plan.value().scenes.empty());

    auto included = f.plan({id_a}, true);
    REQUIRE(included.ok());
    CHECK(included.value().conflicts.empty());
    CHECK(included.value().entries == std::vector<std::string>{id_b, id_a});
    REQUIRE(included.value().scenes.contains(scene));
    CHECK(included.value().scenes.at(scene) == parse(R"({
        "entities": {
            "crate": {"components": {
                "Transform2D": {"position": [1, 2]},
                "Sprite2D": {"texture": "crate.png"}
            }}
        }
    })"));
}

TEST_CASE("test_history_revert scenes_touched lists every target's world scene, sorted and "
          "unique") {
    RevertFixture f("scenes_touched");
    const auto add_field = [&](const std::string& scene, const char* field, int before, int after) {
        history::EntryInput input = world_entry("agent", "component.set", scene);
        input.world.changed = json::Object{
            {"crate", json::Object{{"Transform2D",
                                    json::Object{{field, change_value(json::Value(before),
                                                                      json::Value(after))}}}}}};
        return f.record(std::move(input));
    };
    f.scenes[""] = parse(R"({"entities": {"crate": {"components": {"Transform2D": {"x": 2}}}}})");
    const std::string id_unsaved = add_field("", "/x", 1, 2);
    f.scenes["levels/z.scene.json"] =
        parse(R"({"entities": {"crate": {"components": {"Transform2D": {"x": 2, "y": 2}}}}})");
    const std::string id_z_x = add_field("levels/z.scene.json", "/x", 1, 2);
    const std::string id_z_y = add_field("levels/z.scene.json", "/y", 1, 2);
    const std::string id_missing = add_field("levels/a.scene.json", "/x", 1, 2);
    f.files["notes.txt"] = std::string("v1");
    const std::string id_file =
        f.record(file_entry("notes.txt", std::string("v0"), std::string("v1")));

    auto plan = f.plan({id_unsaved, id_z_x, id_z_y, id_missing, id_file});
    REQUIRE(plan.ok());
    CHECK(plan.value().scenes_touched ==
          std::vector<std::string>{"", "levels/a.scene.json", "levels/z.scene.json"});
}

TEST_CASE("test_history_revert each scene and file is read at most once across include_later "
          "rounds") {
    RevertFixture f("read_once");
    const std::string scene = "levels/yard.scene.json";
    f.scenes[scene] =
        parse(R"({"entities": {"crate": {"components": {"Transform2D": {"x": 3}}}}})");
    f.files["notes.txt"] = std::string("v1");
    history::EntryInput a = world_entry("agent", "component.set", scene);
    a.world.changed = json::Object{
        {"crate",
         json::Object{
             {"Transform2D", json::Object{{"/x", change_value(json::Value(1), json::Value(2))}}}}}};
    a.files.push_back(history::FileEdit{"notes.txt", std::string("v0"), std::string("v1")});
    const std::string id_a = f.record(std::move(a));
    history::EntryInput b = world_entry("editor", "component.set", scene);
    b.world.changed = json::Object{
        {"crate",
         json::Object{
             {"Transform2D", json::Object{{"/x", change_value(json::Value(2), json::Value(3))}}}}}};
    const std::string id_b = f.record(std::move(b));

    int scene_calls = 0;
    int file_calls = 0;
    history::RevertSource source;
    source.scene = [&](const std::string& name) -> slash::Result<json::Value> {
        ++scene_calls;
        const auto it = f.scenes.find(name);
        if (it == f.scenes.end()) {
            return slash::make_error(slash::ErrorCode::NotFound, "no scene " + name);
        }
        return it->second;
    };
    source.file = [&](const std::string& path) -> slash::Result<std::optional<std::string>> {
        ++file_calls;
        const auto it = f.files.find(path);
        if (it == f.files.end()) {
            return std::optional<std::string>{};
        }
        return it->second;
    };
    const auto changes = f.changes();
    auto plan = history::plan_revert(f.recorder->store(), changes, {id_a}, true, source);
    REQUIRE(plan.ok());
    CHECK(plan.value().conflicts.empty());
    CHECK(plan.value().entries == std::vector<std::string>{id_b, id_a});
    CHECK(scene_calls == 1);
    CHECK(file_calls == 1);
}

TEST_CASE("test_history_revert one writer's entries keep n order when its clock goes back") {
    RevertFixture f("order_clock_back");
    const std::string scene = "levels/yard.scene.json";
    history::EntryInput first = world_entry("agent", "component.set", scene);
    first.world.changed = json::Object{
        {"crate",
         json::Object{
             {"Transform2D", json::Object{{"/x", change_value(json::Value(1), json::Value(2))}}}}}};
    const std::string id1 = f.record(std::move(first));
    *f.now -= 200000;
    history::EntryInput second = world_entry("agent", "component.set", scene);
    second.world.changed = json::Object{
        {"crate",
         json::Object{
             {"Transform2D", json::Object{{"/y", change_value(json::Value(1), json::Value(2))}}}}}};
    const std::string id2 = f.record(std::move(second));

    auto lines = f.recorder->store().read_log(f.writer);
    REQUIRE(lines.ok());
    REQUIRE(lines.value().size() == 2);
    const json::Value* n1 = lines.value()[0].find("n");
    const json::Value* n2 = lines.value()[1].find("n");
    REQUIRE(n1 != nullptr);
    REQUIRE(n2 != nullptr);
    REQUIRE(n1->as_int() < n2->as_int());
    const std::string time1 = json::string_at(lines.value()[0], "time");
    const std::string time2 = json::string_at(lines.value()[1], "time");
    REQUIRE(time2 < time1);

    const auto changes = f.changes();
    const auto ordered = history::ordered_entries(changes);
    REQUIRE(ordered.size() == 2);
    CHECK(ordered[0]->id == id1);
    CHECK(ordered[1]->id == id2);
}

TEST_CASE("test_history_revert an outside edit of a scene whose world is reverted too is a "
          "conflict") {
    RevertFixture f("outside_scene");
    const std::string scene = "yard.scene.json";
    const std::string v0 = R"({"entities": {"crate": {"components": {"Transform2D": {"x": 1}}}}})";
    const std::string v1 =
        R"({"entities": {"crate": {"components": {"Transform2D": {"x": 1, "y": 9}}}}})";
    f.scenes[scene] =
        parse(R"({"entities": {"crate": {"components": {"Transform2D": {"x": 2, "y": 9}}}}})");
    f.files[scene] = v1;
    history::EntryInput outside;
    outside.client = "outside";
    outside.command = "outside";
    outside.params = json::Object{};
    outside.files.push_back(history::FileEdit{scene, v0, v1});
    const std::string id_outside = f.record(std::move(outside));
    history::EntryInput set = world_entry("agent", "component.set", scene);
    set.world.changed = json::Object{
        {"crate",
         json::Object{
             {"Transform2D", json::Object{{"/x", change_value(json::Value(1), json::Value(2))}}}}}};
    const std::string id_set = f.record(std::move(set));

    auto plan = f.plan({id_outside, id_set});
    REQUIRE(plan.ok());
    REQUIRE(plan.value().conflicts.size() == 1);
    const history::RevertConflict& conflict = plan.value().conflicts.front();
    CHECK(conflict.kind == "scene");
    CHECK(conflict.entry == id_outside);
    CHECK(conflict.scene == scene);
    CHECK(conflict.path == scene);
    CHECK(conflict.later.empty());
    CHECK(plan.value().files.empty());
    CHECK(plan.value().scenes_touched == std::vector<std::string>{scene});

    auto alone = f.plan({id_outside});
    REQUIRE(alone.ok());
    CHECK(alone.value().conflicts.empty());
    CHECK(alone.value().scenes.empty());
    REQUIRE(alone.value().files.size() == 1);
    CHECK(alone.value().files.front().path == scene);
    CHECK(alone.value().files.front().after == std::optional<std::string>(v0));
    CHECK(alone.value().scenes_touched == std::vector<std::string>{scene});
}

TEST_CASE("test_history_revert a file that can't be read is a conflict with no later entries") {
    RevertFixture f("file_error");
    const std::string id_a =
        f.record(file_entry("notes.txt", std::string("v0\n"), std::string("v1\n")));
    const std::string id_b =
        f.record(file_entry("notes.txt", std::string("v1\n"), std::string("v2\n")));
    (void)id_b;

    int file_calls = 0;
    history::RevertSource source;
    source.scene = [](const std::string& name) -> slash::Result<json::Value> {
        return slash::make_error(slash::ErrorCode::NotFound, "no scene " + name);
    };
    source.file = [&](const std::string&) -> slash::Result<std::optional<std::string>> {
        ++file_calls;
        return slash::make_error(slash::ErrorCode::PermissionDenied, "notes.txt is locked");
    };
    const auto changes = f.changes();
    auto plan = history::plan_revert(f.recorder->store(), changes, {id_a}, true, source);
    REQUIRE(plan.ok());
    CHECK(plan.value().entries == std::vector<std::string>{id_a});
    REQUIRE(plan.value().conflicts.size() == 1);
    CHECK(plan.value().conflicts.front().kind == "file");
    CHECK(plan.value().conflicts.front().entry == id_a);
    CHECK(plan.value().conflicts.front().path == "notes.txt");
    CHECK(plan.value().conflicts.front().later.empty());
    CHECK(plan.value().files.empty());
    CHECK(file_calls == 1);
}

TEST_CASE("test_history_revert a field of a component removed later is a conflict") {
    RevertFixture f("component_removed_later");
    const std::string scene = "levels/yard.scene.json";
    f.scenes[scene] =
        parse(R"({"entities": {"crate": {"components": {"Transform2D": {"x": 1}}}}})");
    history::EntryInput a = world_entry("agent", "component.set", scene);
    a.world.changed = json::Object{
        {"crate",
         json::Object{{"Sprite2D",
                       json::Object{{"/frame", change_value(json::Value(0), json::Value(3))}}}}}};
    const std::string id_a = f.record(std::move(a));
    history::EntryInput b = world_entry("editor", "component.remove", scene);
    b.world.changed = json::Object{
        {"crate",
         json::Object{{"Sprite2D",
                       json::Object{{"", change_value(parse(R"({"texture": "c.png", "frame": 3})"),
                                                      std::nullopt)}}}}}};
    const std::string id_b = f.record(std::move(b));

    auto plan = f.plan({id_a});
    REQUIRE(plan.ok());
    REQUIRE(plan.value().conflicts.size() == 1);
    CHECK(plan.value().conflicts.front().kind == "field");
    CHECK(plan.value().conflicts.front().component == "Sprite2D");
    CHECK(plan.value().conflicts.front().pointer == "/frame");
    REQUIRE(plan.value().conflicts.front().later.size() == 1);
    CHECK(plan.value().conflicts.front().later.front().id == id_b);
    CHECK(plan.value().scenes.empty());

    auto included = f.plan({id_a}, true);
    REQUIRE(included.ok());
    CHECK(included.value().conflicts.empty());
    CHECK(included.value().entries == std::vector<std::string>{id_b, id_a});
    REQUIRE(included.value().scenes.contains(scene));
    CHECK(included.value().scenes.at(scene) == parse(R"({"entities": {"crate": {"components": {
        "Transform2D": {"x": 1},
        "Sprite2D": {"texture": "c.png", "frame": 0}
    }}}})"));
}

TEST_CASE("test_history_revert a field whose parent became a value is a conflict") {
    RevertFixture f("parent_scalar");
    const std::string scene = "levels/yard.scene.json";
    f.scenes[scene] =
        parse(R"({"entities": {"crate": {"components": {"Transform2D": {"offset": 5}}}}})");
    history::EntryInput a = world_entry("agent", "component.set", scene);
    a.world.changed = json::Object{
        {"crate",
         json::Object{{"Transform2D",
                       json::Object{{"/offset/x", change_value(json::Value(1), std::nullopt)}}}}}};
    const std::string id_a = f.record(std::move(a));
    history::EntryInput b = world_entry("editor", "component.set", scene);
    b.world.changed = json::Object{
        {"crate",
         json::Object{{"Transform2D", json::Object{{"/offset", change_value(parse(R"({"y": 2})"),
                                                                            json::Value(5))}}}}}};
    const std::string id_b = f.record(std::move(b));

    auto plan = f.plan({id_a});
    REQUIRE(plan.ok());
    REQUIRE(plan.value().conflicts.size() == 1);
    CHECK(plan.value().conflicts.front().kind == "field");
    CHECK(plan.value().conflicts.front().pointer == "/offset/x");
    REQUIRE(plan.value().conflicts.front().later.size() == 1);
    CHECK(plan.value().conflicts.front().later.front().id == id_b);
    CHECK(plan.value().scenes.empty());
}

TEST_CASE("test_history_revert an entity's own keys revert") {
    RevertFixture f("entity_keys");
    const std::string scene = "levels/yard.scene.json";
    f.scenes[scene] = parse(R"({"entities": {"crate": {"extends": "b.prefab.json"}}})");
    history::EntryInput a = world_entry("agent", "entity.extend", scene);
    a.world.changed = json::Object{
        {"crate",
         json::Object{
             {"$entity", json::Object{{"/extends", change_value(json::Value("a.prefab.json"),
                                                                json::Value("b.prefab.json"))}}}}}};
    const std::string id_a = f.record(std::move(a));

    auto plan = f.plan({id_a});
    REQUIRE(plan.ok());
    CHECK(plan.value().conflicts.empty());
    REQUIRE(plan.value().scenes.contains(scene));
    CHECK(plan.value().scenes.at(scene) ==
          parse(R"({"entities": {"crate": {"extends": "a.prefab.json"}}})"));
}

TEST_CASE("test_history_revert writers whose clocks disagree merge by the head with the earliest "
          "time") {
    const auto make = [](std::string session, std::string id, std::int64_t n, std::string time) {
        history::Entry entry;
        entry.id = std::move(id);
        entry.writer = history::Writer{"m", std::move(session)};
        entry.line = json::Object{{"n", n}, {"time", std::move(time)}};
        return entry;
    };
    history::Change a;
    a.writer = history::Writer{"m", "a"};
    a.entries = {make("a", "a1", 1, "2026-12-16T00:00:10.000Z"),
                 make("a", "a2", 2, "2026-12-16T00:00:05.000Z")};
    history::Change b;
    b.writer = history::Writer{"m", "b"};
    b.entries = {make("b", "b1", 1, "2026-12-16T00:00:07.000Z")};
    const std::vector<history::Change> changes{a, b};
    const auto ordered = history::ordered_entries(changes);
    REQUIRE(ordered.size() == 3);
    CHECK(ordered[0]->id == "b1");
    CHECK(ordered[1]->id == "a1");
    CHECK(ordered[2]->id == "a2");
}

TEST_CASE("test_history_revert scenes_touched takes in the scenes of entries include_later adds") {
    RevertFixture f("touched_later");
    f.files["notes.txt"] = std::string("v2\n");
    f.scenes["b.scene.json"] =
        parse(R"({"entities": {"crate": {"components": {"Transform2D": {"x": 2}}}}})");
    const std::string id_target =
        f.record(file_entry("notes.txt", std::string("v0\n"), std::string("v1\n")));
    history::EntryInput later = world_entry("editor", "component.set", "b.scene.json");
    later.world.changed = json::Object{
        {"crate",
         json::Object{
             {"Transform2D", json::Object{{"/x", change_value(json::Value(1), json::Value(2))}}}}}};
    later.files.push_back(history::FileEdit{"notes.txt", std::string("v1\n"), std::string("v2\n")});
    const std::string id_l = f.record(std::move(later));

    auto alone = f.plan({id_target});
    REQUIRE(alone.ok());
    CHECK(alone.value().scenes_touched.empty());
    REQUIRE_FALSE(alone.value().conflicts.empty());

    auto included = f.plan({id_target}, true);
    REQUIRE(included.ok());
    CHECK(included.value().conflicts.empty());
    CHECK(included.value().entries == std::vector<std::string>{id_l, id_target});
    CHECK(included.value().scenes_touched == std::vector<std::string>{"b.scene.json"});
}

TEST_CASE("test_history_revert set_at refuses a bad array index without changing anything") {
    json::Value root = parse(R"({"items": [1, 2], "nested": {"items": [3]}})");
    const json::Value before = root;
    CHECK_FALSE(history::detail::set_at(root, "/items/2", json::Value(3)));
    CHECK(root == before);
    CHECK_FALSE(history::detail::set_at(root, "/items/x", json::Value(3)));
    CHECK(root == before);
    CHECK_FALSE(history::detail::set_at(root, "/nested/items/1", json::Value(3)));
    CHECK(root == before);
    CHECK(history::detail::set_at(root, "/items/1", json::Value(3)));
    CHECK(root == parse(R"({"items": [1, 3], "nested": {"items": [3]}})"));
    CHECK(history::detail::set_at(root, "/nested/items/0", json::Value(4)));
    CHECK(root == parse(R"({"items": [1, 3], "nested": {"items": [4]}})"));
}

TEST_CASE("test_history_revert a missing conflict has no later entries and adds no blockers") {
    RevertFixture f("missing_no_later");
    const std::string scene = "levels/yard.scene.json";
    f.scenes[scene] =
        parse(R"({"entities": {"crate": {"components": {"TileMapLayer": {"rows": "after"}}}}})");
    history::EntryInput broken = world_entry("agent", "component.set", scene);
    broken.world.changed = json::Object{
        {"crate",
         json::Object{
             {"TileMapLayer",
              json::Object{
                  {"/rows",
                   change_value(
                       json::Value(1),
                       parse(
                           R"({"$object": "0000000000000000000000000000000000000000000000000000000000000000"})"))}}}}}};
    const std::string broken_id = f.record(std::move(broken));
    history::EntryInput later = world_entry("editor", "component.set", scene);
    later.world.changed = json::Object{
        {"crate", json::Object{{"TileMapLayer",
                                json::Object{{"/rows", change_value(json::Value("after"),
                                                                    json::Value("later"))}}}}}};
    const std::string later_id = f.record(std::move(later));
    (void)later_id;

    auto plan = f.plan({broken_id}, true);
    REQUIRE(plan.ok());
    CHECK(plan.value().entries == std::vector<std::string>{broken_id});
    REQUIRE(plan.value().conflicts.size() == 1);
    CHECK(plan.value().conflicts.front().kind == "missing");
    CHECK(plan.value().conflicts.front().entry == broken_id);
    CHECK(plan.value().conflicts.front().later.empty());
    CHECK(plan.value().scenes.empty());
}

TEST_CASE("test_history_revert an entry with no edits is listed and changes nothing") {
    RevertFixture f("no_edits");
    history::EntryInput input;
    input.client = "agent";
    input.command = "work.plan";
    input.params = json::Object{};
    const std::string id = f.record(std::move(input));

    auto plan = f.plan({id});
    REQUIRE(plan.ok());
    CHECK(plan.value().entries == std::vector<std::string>{id});
    CHECK(plan.value().conflicts.empty());
    CHECK(plan.value().scenes.empty());
    CHECK(plan.value().files.empty());
    CHECK(plan.value().scenes_touched.empty());
}
