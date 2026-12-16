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
}
