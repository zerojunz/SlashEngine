#include "slash/core/json.hpp"
#include "slash/history/diff.hpp"

#include <doctest/doctest.h>

#include <string_view>

namespace json = slash::json;
namespace history = slash::history;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? std::string() : parsed.error().message));
    return std::move(parsed).value();
}

json::Value pointer_value(const history::WorldChange& change, std::string_view entity,
                          std::string_view component, std::string_view pointer) {
    const json::Value* by_entity = change.changed.find(entity);
    REQUIRE(by_entity != nullptr);
    const json::Value* by_component = by_entity->find(component);
    REQUIRE(by_component != nullptr);
    const json::Value* value = by_component->find(pointer);
    REQUIRE(value != nullptr);
    return *value;
}

} // namespace

TEST_CASE("test_history_diff a moved entity gives one pointer with both values") {
    const json::Value before = parse(
        R"({"entities": {"crate": {"components": {"Transform2D": {"position": [64, 180]}}}}})");
    const json::Value after = parse(
        R"({"entities": {"crate": {"components": {"Transform2D": {"position": [96, 180]}}}}})");
    const json::Value touched =
        parse(R"({"changed": {"crate": {"Transform2D": {"position": [96, 180]}}}})");

    const history::WorldChange change = history::diff_worlds(before, after, touched);
    CHECK_FALSE(change.empty());
    CHECK(change.changed.size() == 1);
    CHECK(change.added.size() == 0);
    CHECK(change.removed.size() == 0);

    const json::Value expected = parse(R"({"before": [64, 180], "after": [96, 180]})");
    CHECK(pointer_value(change, "crate", "Transform2D", "/position") == expected);
    CHECK(change.changed.find("crate")->size() == 1);
    CHECK(change.changed.find("crate")->find("Transform2D")->size() == 1);
    CHECK(change.scene.empty());
}

TEST_CASE("test_history_diff a field set back to its default has only a before") {
    const json::Value before = parse(
        R"({"entities": {"crate": {"components": {"Transform2D": {"position": [64, 180], "rotation": 0.5}}}}})");
    const json::Value after = parse(
        R"({"entities": {"crate": {"components": {"Transform2D": {"position": [64, 180]}}}}})");
    const json::Value touched =
        parse(R"({"changed": {"crate": {"Transform2D": {"rotation": 0.5}}}})");

    const history::WorldChange change = history::diff_worlds(before, after, touched);
    const json::Value value = pointer_value(change, "crate", "Transform2D", "/rotation");
    CHECK(value == parse(R"({"before": 0.5})"));
    CHECK(value.find("after") == nullptr);
    CHECK(change.changed.find("crate")->find("Transform2D")->size() == 1);
}

TEST_CASE("test_history_diff nested objects diff key by key") {
    const json::Value before = parse(
        R"({"entities": {"label": {"components": {"Widget": {"theme_override_colors": {"font_color": "white", "font_shadow_color": "black"}}}}}})");
    const json::Value after = parse(
        R"({"entities": {"label": {"components": {"Widget": {"theme_override_colors": {"font_color": "red", "font_shadow_color": "black"}}}}}})");
    const json::Value touched = parse(
        R"({"changed": {"label": {"Widget": {"theme_override_colors": {"font_color": "red"}}}}})");

    const history::WorldChange change = history::diff_worlds(before, after, touched);
    const json::Value value =
        pointer_value(change, "label", "Widget", "/theme_override_colors/font_color");
    CHECK(value == parse(R"({"before": "white", "after": "red"})"));
    CHECK(change.changed.find("label")->find("Widget")->size() == 1);
}

TEST_CASE("test_history_diff arrays are one value") {
    const json::Value before = parse(
        R"({"entities": {"ground": {"components": {"TileMapLayer": {"rows": ["ab", "cd"]}}}}})");
    const json::Value after = parse(
        R"({"entities": {"ground": {"components": {"TileMapLayer": {"rows": ["ab", "ef"]}}}}})");
    const json::Value touched = parse(R"({"changed": {"ground": {"TileMapLayer": {}}}})");

    const history::WorldChange change = history::diff_worlds(before, after, touched);
    const json::Value value = pointer_value(change, "ground", "TileMapLayer", "/rows");
    CHECK(value == parse(R"({"before": ["ab", "cd"], "after": ["ab", "ef"]})"));
    CHECK(change.changed.find("ground")->find("TileMapLayer")->size() == 1);
}

TEST_CASE("test_history_diff added and removed components and entities") {
    const json::Value before = parse(R"({
        "entities": {
            "crate": {"components": {"Transform2D": {"position": [64, 180]}}},
            "enemy": {"components": {"Transform2D": {"position": [10, 20]}}, "extends": "prefabs/enemy.prefab.json"}
        }
    })");
    const json::Value after = parse(R"({
        "entities": {
            "crate": {"components": {
                "Transform2D": {"position": [64, 180]},
                "Sprite2D": {"texture": "textures/crate.png"}
            }},
            "bullet": {"components": {"Transform2D": {"position": [100, 30]}}, "extends": "prefabs/bullet.prefab.json"}
        }
    })");
    const json::Value touched = parse(R"({
        "added": ["bullet"],
        "removed": ["enemy"],
        "changed": {"crate": {"Sprite2D": {"texture": "textures/crate.png"}}}
    })");

    const history::WorldChange change = history::diff_worlds(before, after, touched);
    CHECK_FALSE(change.empty());

    const json::Value sprite = pointer_value(change, "crate", "Sprite2D", "");
    CHECK(sprite == parse(R"({"after": {"texture": "textures/crate.png"}})"));
    CHECK(sprite.find("before") == nullptr);

    const json::Value* bullet = change.added.find("bullet");
    REQUIRE(bullet != nullptr);
    CHECK(
        *bullet ==
        parse(
            R"({"components": {"Transform2D": {"position": [100, 30]}}, "extends": "prefabs/bullet.prefab.json"})"));
    CHECK(change.changed.find("bullet") == nullptr);
    CHECK(change.removed.find("bullet") == nullptr);

    const json::Value* enemy = change.removed.find("enemy");
    REQUIRE(enemy != nullptr);
    CHECK(
        *enemy ==
        parse(
            R"({"components": {"Transform2D": {"position": [10, 20]}}, "extends": "prefabs/enemy.prefab.json"})"));
    CHECK(change.changed.find("enemy") == nullptr);
    CHECK(change.added.find("enemy") == nullptr);
}

TEST_CASE("test_history_diff a removed component has only a before, at the empty pointer") {
    const json::Value before = parse(R"({
        "entities": {
            "crate": {"components": {
                "Transform2D": {"position": [64, 180]},
                "Sprite2D": {"texture": "textures/crate.png", "flip_h": true}
            }}
        }
    })");
    const json::Value after = parse(R"({
        "entities": {"crate": {"components": {"Transform2D": {"position": [64, 180]}}}}
    })");
    const json::Value touched = parse(R"({"changed": {"crate": {"Sprite2D": null}}})");

    const history::WorldChange change = history::diff_worlds(before, after, touched);
    const json::Value* crate = change.changed.find("crate");
    REQUIRE(crate != nullptr);
    CHECK(crate->as_object().size() == 1);
    const json::Value* sprite = crate->find("Sprite2D");
    REQUIRE(sprite != nullptr);
    CHECK(*sprite ==
          parse(R"({"": {"before": {"texture": "textures/crate.png", "flip_h": true}}})"));
    CHECK(change.added.find("crate") == nullptr);
    CHECK(change.removed.find("crate") == nullptr);
}

TEST_CASE("test_history_diff keys with slashes are escaped") {
    const json::Value before = parse(
        R"({"entities": {"crate": {"components": {"Sprite2D": {"material_params": {"a/b~c": 1}}}}}})");
    const json::Value after = parse(
        R"({"entities": {"crate": {"components": {"Sprite2D": {"material_params": {"a/b~c": 2}}}}}})");
    const json::Value touched = parse(R"({"changed": {"crate": {"Sprite2D": {}}}})");

    const history::WorldChange change = history::diff_worlds(before, after, touched);
    const json::Value value =
        pointer_value(change, "crate", "Sprite2D", "/material_params/a~1b~0c");
    CHECK(value == parse(R"({"before": 1, "after": 2})"));
    CHECK(change.changed.find("crate")->find("Sprite2D")->size() == 1);
}

TEST_CASE("test_history_diff only touched entities are compared") {
    const json::Value before = parse(R"({
        "entities": {
            "crate": {"components": {"Transform2D": {"position": [64, 180]}}},
            "other": {"components": {"Transform2D": {"position": [0, 0]}}}
        }
    })");
    const json::Value after = parse(R"({
        "entities": {
            "crate": {"components": {"Transform2D": {"position": [96, 180]}}},
            "other": {"components": {"Transform2D": {"position": [5, 5]}}}
        }
    })");
    const json::Value touched =
        parse(R"({"changed": {"crate": {"Transform2D": {"position": [96, 180]}}}})");

    const history::WorldChange change = history::diff_worlds(before, after, touched);
    CHECK(change.changed.find("crate") != nullptr);
    CHECK(change.changed.find("other") == nullptr);
    CHECK(change.changed.size() == 1);
}

TEST_CASE("test_history_diff null touched compares every entity and entity keys use $entity") {
    const json::Value before = parse(R"({
        "entities": {
            "crate": {"components": {"Transform2D": {"position": [64, 180]}}, "extends": "prefabs/a.prefab.json"},
            "gone": {"components": {"Transform2D": {"position": [1, 2]}}}
        }
    })");
    const json::Value after = parse(R"({
        "entities": {
            "crate": {"components": {"Transform2D": {"position": [64, 181]}}, "extends": "prefabs/b.prefab.json"},
            "new": {"components": {"Transform2D": {"position": [3, 4]}}}
        }
    })");

    const history::WorldChange change = history::diff_worlds(before, after, json::Value(nullptr));
    CHECK(change.changed.find("crate") != nullptr);
    CHECK(change.changed.find("gone") == nullptr);
    CHECK(change.changed.find("new") == nullptr);
    CHECK(change.removed.find("gone") != nullptr);
    CHECK(change.added.find("new") != nullptr);

    const json::Value extends = pointer_value(change, "crate", "$entity", "/extends");
    CHECK(extends ==
          parse(R"({"before": "prefabs/a.prefab.json", "after": "prefabs/b.prefab.json"})"));

    const json::Value json = change.to_json();
    CHECK(json.find("scene") == nullptr);
    CHECK(json.find("changed") != nullptr);
    CHECK(json.find("added") != nullptr);
    CHECK(json.find("removed") != nullptr);

    const history::WorldChange same = history::diff_worlds(before, before, json::Value(nullptr));
    CHECK(same.empty());
    CHECK(same.to_json() == parse(R"({})"));

    const json::Value empty_scene = parse(R"({})");
    CHECK(history::diff_worlds(empty_scene, empty_scene, json::Value(nullptr)).empty());
    CHECK(history::diff_worlds(empty_scene, after, json::Value(nullptr)).added.size() == 2);
}
