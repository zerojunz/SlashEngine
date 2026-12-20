#include "../engine/scene3d/src/prop_kinds.hpp"

#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"
#include "slash/procedural/paint.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/material.hpp"
#include "slash/scene3d/mesh_maps.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/prop.hpp"
#include "slash/scene3d/recipe.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace json = slash::json;
namespace scene3d = slash::scene3d;

const scene3d::PropKind& kind_named(std::string_view name) {
    for (const scene3d::PropKind& kind : scene3d::builtin_prop_kinds()) {
        if (kind.name == name) {
            return kind;
        }
    }
    FAIL("no built-in prop kind " << name);
    return scene3d::builtin_prop_kinds().front();
}

json::Value parse(std::string_view text) {
    auto doc = json::parse(text);
    REQUIRE_MESSAGE(doc.ok(), (doc.ok() ? "" : doc.error().message));
    return std::move(doc).value();
}

std::string errors_text(const std::vector<json::ValidationError>& errors) {
    std::string out;
    for (const json::ValidationError& error : errors) {
        out += error.path + ": " + error.message + "\n";
    }
    return out;
}

scene3d::Model load(const json::Value& recipe) {
    const auto none = [](std::string_view) -> slash::Result<std::string> {
        return slash::make_error(slash::ErrorCode::NotFound, "no files");
    };
    auto model = scene3d::load_model(json::write(recipe), "props/prop.model.json", none);
    REQUIRE_MESSAGE(model.ok(), (model.ok() ? "" : model.error().message));
    return std::move(model).value();
}

bool contains(const std::vector<std::string>& words, std::string_view word) {
    return std::ranges::find(words, word) != words.end();
}

}

TEST_CASE("the built-in kinds are the sixteen of the design, in their groups") {
    const std::vector<std::pair<std::string, std::string>> expected{
        {"crate", "containers"}, {"barrel", "containers"},      {"chest", "containers"},
        {"sack", "containers"},  {"pot", "containers"},         {"table", "furniture"},
        {"chair", "furniture"},  {"stool", "furniture"},        {"shelf", "furniture"},
        {"bed", "furniture"},    {"lamp_post", "fixtures"},     {"lantern", "fixtures"},
        {"sign", "fixtures"},    {"fence_segment", "fixtures"}, {"rock", "nature"},
        {"stump", "nature"}};
    const auto kinds = scene3d::builtin_prop_kinds();
    REQUIRE(kinds.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CHECK(kinds[i].name == expected[i].first);
        CHECK(kinds[i].group == expected[i].second);
    }
}

TEST_CASE("every kind validates, builds within its triangle budget and collides") {
    for (const scene3d::PropKind& kind : scene3d::builtin_prop_kinds()) {
        CAPTURE(kind.name);
        const auto errors = scene3d::validate_model_recipe(kind.recipe);
        CHECK_MESSAGE(errors.empty(), errors_text(errors));
        auto built = scene3d::build_model_recipe(kind.recipe);
        REQUIRE_MESSAGE(built.ok(), (built.ok() ? "" : built.error().message));
        const scene3d::ModelSummary summary = scene3d::summarize(built.value());
        const auto budget =
            static_cast<std::size_t>(kind.recipe.find("checks")->find("max_triangles")->as_int());
        CHECK(summary.triangles > 0);
        CHECK(summary.triangles <= budget);
        CHECK(summary.bounds.min.y >= doctest::Approx(-0.001));
        std::vector<std::string> points;
        for (const auto& node : built.value().nodes) {
            points.push_back(node.name);
        }
        CHECK(contains(points, "top"));
        CHECK(contains(points, "ground"));
        const scene3d::Model loaded = load(kind.recipe);
        CHECK_FALSE(loaded.collision.empty());
    }
}

TEST_CASE("every kind is written in canonical form") {
    for (const scene3d::detail::PropKindText& entry : scene3d::detail::prop_kind_texts()) {
        CAPTURE(entry.name);
        CHECK(json::write(parse(entry.text)) + "\n" == entry.text);
    }
}

TEST_CASE("every kind makes valid recipes within budget for several seeds, kinds' words included") {
    for (const scene3d::PropKind& kind : scene3d::builtin_prop_kinds()) {
        CAPTURE(kind.name);
        const json::Value* words = kind.recipe.find("prop")->find("words");
        std::string everything;
        for (const auto& entry : words->as_object()) {
            everything += entry.first + ", ";
        }
        const auto budget =
            static_cast<std::size_t>(kind.recipe.find("checks")->find("max_triangles")->as_int());
        for (const std::string_view brief :
             {std::string_view("tall"), std::string_view("small"), std::string_view(everything)}) {
            for (const std::uint64_t seed : {1ULL, 2ULL, 3ULL}) {
                CAPTURE(brief);
                CAPTURE(seed);
                const scene3d::PropWish wish = scene3d::read_prop_brief(brief, kind);
                auto recipe = scene3d::make_prop_recipe(kind, wish, seed);
                REQUIRE_MESSAGE(recipe.ok(), (recipe.ok() ? "" : recipe.error().message));
                const auto errors = scene3d::validate_model_recipe(recipe.value());
                CHECK_MESSAGE(errors.empty(), errors_text(errors));
                auto built = scene3d::build_model_recipe(recipe.value());
                REQUIRE_MESSAGE(built.ok(), (built.ok() ? "" : built.error().message));
                CHECK(scene3d::summarize(built.value()).triangles <= budget);
            }
        }
    }
}

TEST_CASE("a brief for a crate reads sizes, ages, materials and the kind's own words") {
    const scene3d::PropKind& crate = kind_named("crate");
    const scene3d::PropWish wish =
        scene3d::read_prop_brief("a tall weathered oak crate with iron bands", crate);
    CHECK(wish.understood == std::vector<std::string>{"tall", "weathered", "oak", "iron bands"});
    CHECK(wish.ignored.empty());
    CHECK(wish.leans.at("height") == doctest::Approx(1.0F));
    REQUIRE(wish.age.has_value());
    CHECK(*wish.age == doctest::Approx(0.6F));
    CHECK(wish.condition == "weathered");
    CHECK(wish.add == std::vector<std::string>{"bands"});
    CHECK(wish.slot_materials.size() == 1);
    CHECK(wish.slot_materials.at("body") == "oak");
}

TEST_CASE("count words take the number before them, in words or digits") {
    const scene3d::PropKind& shelf = kind_named("shelf");
    const scene3d::PropWish three = scene3d::read_prop_brief("three shelves", shelf);
    CHECK(three.counts.at("shelves") == doctest::Approx(3.0F));
    CHECK(three.understood == std::vector<std::string>{"three shelves"});
    CHECK(three.ignored.empty());
    const scene3d::PropWish digit = scene3d::read_prop_brief("a 5 shelves bookcase", shelf);
    CHECK(digit.counts.at("shelves") == doctest::Approx(5.0F));
    CHECK(digit.understood == std::vector<std::string>{"5 shelves"});
    CHECK(digit.ignored == std::vector<std::string>{"bookcase"});
    CHECK(scene3d::read_prop_brief("twelve shelves", shelf).counts.at("shelves") ==
          doctest::Approx(6.0F));
    const scene3d::PropWish bare = scene3d::read_prop_brief("shelves", shelf);
    CHECK(bare.counts.empty());
    CHECK(bare.understood == std::vector<std::string>{"shelves"});
}

TEST_CASE("a word that removes a part leaves it out of the recipe") {
    const scene3d::PropKind& chest = kind_named("chest");
    const scene3d::PropWish wish = scene3d::read_prop_brief("a chest with no lid", chest);
    CHECK(wish.understood == std::vector<std::string>{"no lid"});
    CHECK(wish.ignored.empty());
    CHECK(contains(wish.remove, "lid"));
    auto recipe = scene3d::make_prop_recipe(chest, wish, 1);
    REQUIRE(recipe.ok());
    for (const json::Value& part : recipe.value().find("parts")->as_array()) {
        CHECK(part.find("name")->as_string() != "lid");
    }
    CHECK(recipe.value().find("parts")->as_array().size() <
          chest.recipe.find("parts")->as_array().size());
}

TEST_CASE("capitals and punctuation are read as words, and colors set the slot's material") {
    const scene3d::PropKind& crate = kind_named("crate");
    const scene3d::PropWish wish = scene3d::read_prop_brief("Tall, RED crate!", crate);
    CHECK(wish.understood == std::vector<std::string>{"tall", "red"});
    CHECK(wish.ignored.empty());
    CHECK(wish.slot_materials.at("body") == "red");
    CHECK(wish.leans.at("height") == doctest::Approx(1.0F));
    const scene3d::PropWish trim = scene3d::read_prop_brief("brass trim crate", crate);
    CHECK(trim.understood == std::vector<std::string>{"brass trim"});
    CHECK(trim.slot_materials.size() == 1);
    CHECK(trim.slot_materials.at("trim") == "brass");
}

TEST_CASE("the later of two words that set one thing wins and both are understood") {
    const scene3d::PropKind& crate = kind_named("crate");
    const scene3d::PropWish wish = scene3d::read_prop_brief("tall short", crate);
    CHECK(wish.understood == std::vector<std::string>{"tall", "short"});
    CHECK(wish.leans.at("height") == doctest::Approx(0.0F));
    const scene3d::PropWish materials = scene3d::read_prop_brief("oak pine crate", crate);
    CHECK(materials.slot_materials.at("body") == "pine");
    const scene3d::PropWish reversed = scene3d::read_prop_brief("short tall", crate);
    CHECK(reversed.leans.at("height") == doctest::Approx(1.0F));
}

TEST_CASE("age words and weather words are read apart") {
    const scene3d::PropKind& crate = kind_named("crate");
    const scene3d::PropWish both = scene3d::read_prop_brief("weathered rusty", crate);
    REQUIRE(both.age.has_value());
    CHECK(*both.age == doctest::Approx(0.6F));
    CHECK(both.weather == std::vector<std::string>{"rusty"});
    CHECK(both.condition == "rusty");
    const scene3d::PropWish rusty = scene3d::read_prop_brief("rusty", crate);
    CHECK_FALSE(rusty.age.has_value());
    CHECK(rusty.condition == "rusty");
    const scene3d::PropWish ages =
        scene3d::read_prop_brief("new worn old ancient mossy dusty mossy", crate);
    REQUIRE(ages.age.has_value());
    CHECK(*ages.age == doctest::Approx(0.9F));
    CHECK(ages.weather == std::vector<std::string>{"mossy", "dusty"});
    CHECK(ages.condition == "mossy");
    CHECK_FALSE(scene3d::read_prop_brief("crate", crate).condition.has_value());
}

TEST_CASE("an empty brief, and words in no table, still read") {
    const scene3d::PropKind& crate = kind_named("crate");
    const scene3d::PropWish empty = scene3d::read_prop_brief("", crate);
    CHECK(empty.understood.empty());
    CHECK(empty.ignored.empty());
    const scene3d::PropWish silent = scene3d::read_prop_brief("a, the... Crates!?", crate);
    CHECK(silent.understood.empty());
    CHECK(silent.ignored.empty());
    const scene3d::PropWish odd = scene3d::read_prop_brief("purple flamingo", crate);
    CHECK(odd.understood == std::vector<std::string>{"purple"});
    CHECK(odd.ignored == std::vector<std::string>{"flamingo"});
    const scene3d::PropWish repeated = scene3d::read_prop_brief("zorp zorp quux zorp", crate);
    CHECK(repeated.ignored == std::vector<std::string>{"zorp", "quux"});
}

TEST_CASE("a size the kind has no parameter for is ignored, and the kind's name is not") {
    const scene3d::PropKind& rock = kind_named("rock");
    const scene3d::PropWish wish = scene3d::read_prop_brief("a wide rock", rock);
    CHECK(wish.understood.empty());
    CHECK(wish.ignored == std::vector<std::string>{"wide"});
    const scene3d::PropKind& lamp = kind_named("lamp_post");
    const scene3d::PropWish posts = scene3d::read_prop_brief("lamp posts", lamp);
    CHECK(posts.understood.empty());
    CHECK(posts.ignored.empty());
    const scene3d::PropWish fence =
        scene3d::read_prop_brief("long fence segment", kind_named("fence_segment"));
    CHECK(fence.leans.at("length") == doctest::Approx(1.0F));
    const scene3d::PropWish table = scene3d::read_prop_brief("round table", kind_named("table"));
    CHECK(table.understood == std::vector<std::string>{"round"});
    CHECK(table.add == std::vector<std::string>{"round_top"});
}

TEST_CASE("the same kind, brief and seed make equal recipes, and another seed another one") {
    const scene3d::PropKind& crate = kind_named("crate");
    const scene3d::PropWish wish =
        scene3d::read_prop_brief("a tall oak crate with iron bands", crate);
    auto first = scene3d::make_prop_recipe(crate, wish, 1);
    auto again = scene3d::make_prop_recipe(crate, wish, 1);
    auto other = scene3d::make_prop_recipe(crate, wish, 2);
    REQUIRE(first.ok());
    REQUIRE(again.ok());
    REQUIRE(other.ok());
    CHECK(json::write(first.value()) == json::write(again.value()));
    CHECK(json::write(first.value()) != json::write(other.value()));
}

TEST_CASE("a recipe a kind makes keeps the kind and seed and drops the words") {
    const scene3d::PropKind& crate = kind_named("crate");
    const scene3d::PropWish wish = scene3d::read_prop_brief("tall crate with iron bands", crate);
    auto made = scene3d::make_prop_recipe(crate, wish, 7);
    REQUIRE(made.ok());
    const json::Value& recipe = made.value();
    const json::Value* prop = recipe.find("prop");
    REQUIRE(prop != nullptr);
    CHECK(prop->as_object().size() == 2);
    CHECK(prop->find("kind")->as_string() == "crate");
    CHECK(prop->find("seed")->as_int() == 7);
    CHECK(recipe.find("parameters")->find("height")->as_double() == doctest::Approx(1.1));
    const auto& parts = recipe.find("parts")->as_array();
    CHECK(std::ranges::any_of(
        parts, [](const json::Value& part) { return part.find("name")->as_string() == "bands"; }));
    CHECK(scene3d::validate_model_recipe(recipe).empty());
    const json::Value again = parse(json::write(recipe));
    CHECK(json::write(again) == json::write(recipe));
    const double width = recipe.find("parameters")->find("width")->as_double();
    CHECK(width >= 0.5);
    CHECK(width <= 1.2);
    CHECK(width == doctest::Approx(std::round(width * 1000.0) / 1000.0));
}

TEST_CASE("a lean or a count moves no other parameter's draw") {
    const scene3d::PropKind& shelf = kind_named("shelf");
    auto plain = scene3d::make_prop_recipe(shelf, scene3d::PropWish{}, 5);
    auto counted =
        scene3d::make_prop_recipe(shelf, scene3d::read_prop_brief("three shelves", shelf), 5);
    REQUIRE(plain.ok());
    REQUIRE(counted.ok());
    const json::Value& a = *plain.value().find("parameters");
    const json::Value& b = *counted.value().find("parameters");
    CHECK(a.find("width")->as_double() == b.find("width")->as_double());
    CHECK(a.find("height")->as_double() == b.find("height")->as_double());
    CHECK(b.find("shelves")->as_int() == 3);
    CHECK(a.find("shelves")->is_int());
}

TEST_CASE("parse_prop_kind refuses a kind whose words or slots name what the recipe lacks") {
    const json::Value good = kind_named("chest").recipe;
    const auto refused = [&good](const auto& change) {
        json::Value recipe = good;
        change(recipe);
        const auto kind = scene3d::parse_prop_kind("chest", recipe);
        REQUIRE_FALSE(kind.ok());
        return kind.error().message;
    };
    CHECK(refused([](json::Value& recipe) {
              recipe["prop"]["words"]["no lid"]["remove"] = json::Array{"lyd"};
          }).starts_with("/prop/words/no lid/remove/0: the recipe has no top-level part \"lyd\""));
    CHECK(refused([](json::Value& recipe) {
              recipe["prop"]["words"]["no lid"]["remove"] = json::Array{"lid", "lid"};
              recipe["prop"]["words"]["no lid"]["add"] = json::Array{"bands"};
          }).starts_with("/prop/words/no lid/add/0: the recipe has no extra \"bands\""));
    CHECK(refused([](json::Value& recipe) {
              recipe["prop"]["slots"]["gilding"] = "brass";
          }).starts_with("/prop/slots/gilding: the recipe has no material \"gilding\""));
    CHECK(refused([](json::Value& recipe) {
              recipe["prop"]["ranges"]["height"] = json::Array{0.9, 1.0};
          }).starts_with("/prop/ranges/height: the parameter's value 0.55 must be between"));
    CHECK(refused([](json::Value& recipe) {
              recipe["prop"]["words"]["taller"]["lean"]["height"] = 2;
          }).starts_with("/prop/words/taller/lean/height: must be a fraction from 0 to 1"));
    CHECK(refused([](json::Value& recipe) {
              recipe["prop"]["words"]["more"]["count"] = "wall";
          }).starts_with("/prop/words/more/count: the recipe has no parameter with a range"));
    CHECK(refused([](json::Value& recipe) {
              recipe["prop"].as_object().erase("group");
          }).starts_with("/prop/group:"));
    CHECK(refused([](json::Value& recipe) {
              recipe["prop"]["slots"]["body"] = "";
          }).starts_with("/prop/slots/body: must be a material word"));
    CHECK(refused([](json::Value& recipe) {
              recipe["prop"].as_object().erase("slots");
          }).starts_with("/prop/slots:"));
    CHECK(refused([](json::Value& recipe) {
              recipe.as_object().erase("checks");
          }).starts_with("/checks/max_triangles:"));
    CHECK(refused([](json::Value& recipe) {
              recipe["prop"]["words"].as_object().erase("no lid");
              auto& parts = recipe["parts"].as_array();
              parts.pop_back();
          }).starts_with("/parts: a kind needs a top-level part whose name ends in"));
    CHECK(refused([](json::Value& recipe) {
              recipe["prop"]["words"]["Big Lid"]["add"] = json::Array{};
          }).starts_with("/prop/words/Big Lid: write a word as lowercase words"));
    CHECK(refused([](json::Value& recipe) {
              recipe.as_object().erase("prop");
          }).starts_with("/prop:"));
    CHECK(scene3d::parse_prop_kind("chest", good).ok());
}

TEST_CASE("make_prop_recipe names the part a wish removes or adds that the kind lacks") {
    const scene3d::PropKind& crate = kind_named("crate");
    scene3d::PropWish wish;
    wish.remove = {"handle"};
    const auto removed = scene3d::make_prop_recipe(crate, wish, 1);
    REQUIRE_FALSE(removed.ok());
    CHECK(
        removed.error().message.starts_with("/parts: the recipe has no top-level part \"handle\""));
    scene3d::PropWish adds;
    adds.add = {"bandz"};
    const auto added = scene3d::make_prop_recipe(crate, adds, 1);
    REQUIRE_FALSE(added.ok());
    CHECK(
        added.error().message.starts_with("/prop/extras/bandz: the recipe has no extra \"bandz\""));
}

TEST_CASE("a recipe with a prop block loads, and its schema documents the block") {
    const scene3d::PropKind& barrel = kind_named("barrel");
    CHECK(scene3d::build_model_recipe(barrel.recipe).ok());
    const json::Value schema = scene3d::model_recipe_schema();
    const json::Value* prop = schema.find("properties")->find("prop");
    REQUIRE(prop != nullptr);
    CHECK(prop->find("additionalProperties")->as_bool() == false);
    for (const auto& entry : prop->find("properties")->as_object()) {
        CAPTURE(entry.first);
        CHECK(entry.second.find("description") != nullptr);
    }
    json::Value stray = barrel.recipe;
    stray["prop"]["colour"] = "red";
    const auto errors = scene3d::validate_model_recipe(stray);
    REQUIRE_FALSE(errors.empty());
    CHECK(errors.front().path.starts_with("/prop"));
}

namespace {

double margin_for(double drawn_size) {
    return std::max(0.02, 0.05 * drawn_size);
}

void check_collision_fits(const json::Value& recipe) {
    const scene3d::Model model = load(recipe);
    REQUIRE_FALSE(model.collision.empty());
    const scene3d::Bounds drawn = scene3d::bounds(model);
    std::array<double, 3> low{1e9, 1e9, 1e9};
    std::array<double, 3> high{-1e9, -1e9, -1e9};
    for (const scene3d::ModelCollision& shape : model.collision) {
        for (const auto& point : shape.points) {
            const std::array<double, 3> at{static_cast<double>(point.x),
                                           static_cast<double>(point.y),
                                           static_cast<double>(point.z)};
            for (std::size_t axis = 0; axis < 3; ++axis) {
                low[axis] = std::min(low[axis], at[axis]);
                high[axis] = std::max(high[axis], at[axis]);
            }
        }
    }
    const std::array<double, 3> drawn_low{static_cast<double>(drawn.min.x),
                                          static_cast<double>(drawn.min.y),
                                          static_cast<double>(drawn.min.z)};
    const std::array<double, 3> drawn_high{static_cast<double>(drawn.max.x),
                                           static_cast<double>(drawn.max.y),
                                           static_cast<double>(drawn.max.z)};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        CAPTURE(axis);
        const double margin = margin_for(drawn_high[axis] - drawn_low[axis]);
        CHECK(low[axis] <= drawn_low[axis] + margin);
        CHECK(high[axis] >= drawn_high[axis] - margin);
        CHECK(low[axis] >= drawn_low[axis] - margin);
        CHECK(high[axis] <= drawn_high[axis] + margin);
    }
}

std::vector<std::string> words_of_kind(const scene3d::PropKind& kind) {
    std::vector<std::string> words;
    for (const auto& entry : kind.recipe.find("prop")->find("words")->as_object()) {
        words.push_back(entry.first);
    }
    return words;
}

}

TEST_CASE("every kind's collision spans what it draws, whatever words and seed made it") {
    for (const scene3d::PropKind& kind : scene3d::builtin_prop_kinds()) {
        CAPTURE(kind.name);
        check_collision_fits(kind.recipe);
        const std::vector<std::string> words = words_of_kind(kind);
        std::vector<std::string> briefs = words;
        for (std::size_t i = 0; i < words.size(); ++i) {
            for (std::size_t j = i + 1; j < words.size(); ++j) {
                briefs.push_back(words[i] + ", " + words[j]);
            }
        }
        std::string all;
        for (const std::string& word : words) {
            all += word + ", ";
        }
        briefs.push_back(all);
        for (const std::string& brief : briefs) {
            for (const std::uint64_t seed : {1ULL, 2ULL, 3ULL}) {
                CAPTURE(brief);
                CAPTURE(seed);
                auto recipe =
                    scene3d::make_prop_recipe(kind, scene3d::read_prop_brief(brief, kind), seed);
                REQUIRE_MESSAGE(recipe.ok(), (recipe.ok() ? "" : recipe.error().message));
                check_collision_fits(recipe.value());
            }
        }
    }
}

namespace {

std::vector<std::string> ranged_parameters(const scene3d::PropKind& kind) {
    std::vector<std::string> names;
    for (const auto& entry : kind.recipe.find("prop")->find("ranges")->as_object()) {
        names.push_back(entry.first);
    }
    return names;
}

}

TEST_CASE(
    "every kind's collision fits and builds with its parameters at the ends of their ranges") {
    for (const scene3d::PropKind& kind : scene3d::builtin_prop_kinds()) {
        CAPTURE(kind.name);
        const std::vector<std::string> names = ranged_parameters(kind);
        std::vector<std::string> briefs = words_of_kind(kind);
        briefs.emplace_back("");
        for (const std::string& brief : briefs) {
            CAPTURE(brief);
            const scene3d::PropWish base = scene3d::read_prop_brief(brief, kind);
            const auto check = [&](const scene3d::PropWish& wish, std::uint64_t seed) {
                auto recipe = scene3d::make_prop_recipe(kind, wish, seed);
                REQUIRE_MESSAGE(recipe.ok(), (recipe.ok() ? "" : recipe.error().message));
                REQUIRE_MESSAGE(
                    scene3d::build_model_recipe(recipe.value()).ok(),
                    (scene3d::build_model_recipe(recipe.value()).ok()
                         ? ""
                         : scene3d::build_model_recipe(recipe.value()).error().message));
                check_collision_fits(recipe.value());
            };
            if (names.size() <= 6) {
                for (std::uint32_t corner = 0; corner < (1U << names.size()); ++corner) {
                    scene3d::PropWish wish = base;
                    for (std::size_t i = 0; i < names.size(); ++i) {
                        wish.leans[names[i]] = ((corner >> i) & 1U) != 0U ? 1.0F : 0.0F;
                    }
                    CAPTURE(corner);
                    check(wish, 1);
                }
            } else {
                for (const std::string& name : names) {
                    for (const float lean : {0.0F, 1.0F}) {
                        scene3d::PropWish wish = base;
                        wish.leans[name] = lean;
                        CAPTURE(name);
                        CAPTURE(lean);
                        check(wish, 1);
                    }
                }
                for (std::uint64_t seed = 1; seed <= 32; ++seed) {
                    CAPTURE(seed);
                    check(base, seed);
                }
            }
        }
    }
}

TEST_CASE("a word that takes the lid or the handle off leaves collision that fits") {
    const auto collision_top = [](std::string_view name, std::string_view brief) {
        const scene3d::PropKind& kind = kind_named(name);
        auto recipe = scene3d::make_prop_recipe(kind, scene3d::read_prop_brief(brief, kind), 1);
        REQUIRE(recipe.ok());
        double top = -1e9;
        for (const scene3d::ModelCollision& shape : load(recipe.value()).collision) {
            for (const auto& point : shape.points) {
                top = std::max(top, static_cast<double>(point.y));
            }
        }
        return std::pair{top, scene3d::bounds(load(recipe.value())).max.y};
    };
    const auto [closed_top, closed_drawn] = collision_top("chest", "");
    const auto [open_top, open_drawn] = collision_top("chest", "no lid");
    CHECK(closed_top == doctest::Approx(static_cast<double>(closed_drawn)).epsilon(0.05));
    CHECK(open_top < closed_top);
    CHECK(open_top == doctest::Approx(static_cast<double>(open_drawn)).epsilon(0.05));
    auto open = scene3d::make_prop_recipe(
        kind_named("chest"), scene3d::read_prop_brief("no lid", kind_named("chest")), 1);
    REQUIRE(open.ok());
    CHECK(
        std::ranges::any_of(open.value().find("points")->as_array(), [](const json::Value& point) {
            return point.find("name")->as_string() == "top";
        }));
}

TEST_CASE("a combined brief keeps one collision or several that cover the drawing") {
    for (const scene3d::PropKind& kind : scene3d::builtin_prop_kinds()) {
        CAPTURE(kind.name);
        std::string all;
        for (const std::string& word : words_of_kind(kind)) {
            all += word + ", ";
        }
        auto recipe = scene3d::make_prop_recipe(kind, scene3d::read_prop_brief(all, kind), 4);
        REQUIRE(recipe.ok());
        std::size_t collisions = 0;
        for (const json::Value& part : recipe.value().find("parts")->as_array()) {
            collisions += part.find("name")->as_string().ends_with("-convcolonly") ? 1U : 0U;
        }
        CHECK(collisions >= 1);
        CHECK(load(recipe.value()).collision.size() >= 1);
    }
}

TEST_CASE("every kind stands centred on the origin at its defaults") {
    for (const scene3d::PropKind& kind : scene3d::builtin_prop_kinds()) {
        CAPTURE(kind.name);
        const scene3d::Bounds drawn = scene3d::bounds(load(kind.recipe));
        CHECK(std::abs(static_cast<double>(drawn.min.x + drawn.max.x) / 2) <= 0.01);
        CHECK(std::abs(static_cast<double>(drawn.min.z + drawn.max.z) / 2) <= 0.01);
    }
}

TEST_CASE("a whole-number parameter needs whole ends too, and counts stay in their range") {
    const auto drawn = [](const scene3d::PropKind& kind, std::string_view brief, std::uint64_t seed,
                          std::string_view parameter) {
        auto recipe = scene3d::make_prop_recipe(kind, scene3d::read_prop_brief(brief, kind), seed);
        REQUIRE(recipe.ok());
        return *recipe.value().find("parameters")->find(parameter);
    };
    json::Value tall = kind_named("crate").recipe;
    tall["parameters"]["height"] = 1;
    tall["prop"]["ranges"]["height"] = json::Array{0.6, 1.4};
    auto crate = scene3d::parse_prop_kind("crate", tall);
    REQUIRE_MESSAGE(crate.ok(), (crate.ok() ? "" : crate.error().message));
    bool fractional = false;
    for (std::uint64_t seed = 1; seed <= 40; ++seed) {
        const json::Value height = drawn(crate.value(), "", seed, "height");
        CHECK(height.as_double() >= 0.6);
        CHECK(height.as_double() <= 1.4);
        fractional = fractional || std::floor(height.as_double()) != height.as_double();
    }
    CHECK(fractional);
    json::Value shelved = kind_named("shelf").recipe;
    shelved["parameters"]["shelves"] = 3;
    auto shelf = scene3d::parse_prop_kind("shelf", shelved);
    REQUIRE(shelf.ok());
    std::set<std::int64_t> seen;
    for (std::uint64_t seed = 1; seed <= 200; ++seed) {
        const json::Value shelves = drawn(shelf.value(), "", seed, "shelves");
        REQUIRE(shelves.is_int());
        CHECK(shelves.as_int() >= 1);
        CHECK(shelves.as_int() <= 6);
        seen.insert(shelves.as_int());
    }
    CHECK(seen.size() == 6);
    json::Value tight = kind_named("shelf").recipe;
    tight["parameters"]["shelves"] = 2;
    tight["prop"]["ranges"]["shelves"] = json::Array{1, 2.5};
    auto short_shelf = scene3d::parse_prop_kind("shelf", tight);
    REQUIRE(short_shelf.ok());
    for (const char* brief : {"ten shelves", "three shelves", "two shelves"}) {
        CAPTURE(brief);
        const double shelves = drawn(short_shelf.value(), brief, 1, "shelves").as_double();
        CHECK(shelves >= 1);
        CHECK(shelves <= 2.5);
    }
    json::Value lifted = kind_named("shelf").recipe;
    lifted["parameters"]["shelves"] = 2;
    lifted["prop"]["ranges"]["shelves"] = json::Array{1.5, 6};
    auto high_shelf = scene3d::parse_prop_kind("shelf", lifted);
    REQUIRE(high_shelf.ok());
    CHECK(drawn(high_shelf.value(), "1 shelves", 1, "shelves").as_double() >= 1.5);
    CHECK(scene3d::read_prop_brief("ten shelves", short_shelf.value()).counts.at("shelves") <=
          2.5F);
}

TEST_CASE("parse_prop_kind refuses a range with its low above its high") {
    json::Value recipe = kind_named("chest").recipe;
    recipe["prop"]["ranges"]["height"] = json::Array{0.9, 0.3};
    const auto kind = scene3d::parse_prop_kind("chest", recipe);
    REQUIRE_FALSE(kind.ok());
    CHECK(kind.error().message.starts_with("/prop/ranges/height: low"));
}

TEST_CASE("parse_prop_kind checks a kind's extras as the parts a word adds") {
    const auto with_extra = [](std::string_view part) {
        json::Value recipe = kind_named("chest").recipe;
        recipe["prop"]["extras"]["studs"] = parse(part);
        recipe["prop"]["words"]["studded"]["add"] = json::Array{"studs"};
        return scene3d::parse_prop_kind("chest", recipe);
    };
    CHECK(with_extra(R"({"name": "studs", "shape": "box", "size": [0.1, 0.1, 0.1],
                         "material": "body"})")
              .ok());
    const auto missing_parameter = with_extra(
        R"({"name": "studs", "shape": "box", "size": ["=widht", 0.1, 0.1], "material": "body"})");
    REQUIRE_FALSE(missing_parameter.ok());
    CHECK(missing_parameter.error().message.starts_with("/prop/extras/studs/size/0"));
    const auto missing_material = with_extra(
        R"({"name": "studs", "shape": "box", "size": [0.1, 0.1, 0.1], "material": "gold"})");
    REQUIRE_FALSE(missing_material.ok());
    CHECK(missing_material.error().message.starts_with("/prop/extras/studs/material"));
}

TEST_CASE("a kind with no name or no parts is refused with a plain message") {
    const auto nameless = scene3d::parse_prop_kind("", kind_named("chest").recipe);
    REQUIRE_FALSE(nameless.ok());
    CHECK(nameless.error().message == "a kind needs a name");
    scene3d::PropKind bare = kind_named("chest");
    bare.recipe.as_object().erase("parts");
    const auto made = scene3d::make_prop_recipe(bare, scene3d::PropWish{}, 1);
    REQUIRE_FALSE(made.ok());
    CHECK(made.error().message.starts_with("/parts: the kind's recipe has no parts"));
}

namespace {

using Color = slash::Vec4;

double number_at(const json::Value& doc, std::string_view field) {
    const json::Value* value = doc.find(field);
    REQUIRE(value != nullptr);
    return value->as_double();
}

double channel(const json::Value& doc, std::size_t i) {
    const json::Value* albedo = doc.find("albedo_color");
    REQUIRE(albedo != nullptr);
    return albedo->as_array().at(i).as_double();
}

double metallic_of(const json::Value& doc) {
    const json::Value* value = doc.find("metallic");
    return value == nullptr ? 0.0 : value->as_double();
}

Color albedo_of(const json::Value& doc) {
    return {static_cast<float>(channel(doc, 0)), static_cast<float>(channel(doc, 1)),
            static_cast<float>(channel(doc, 2)), 1.0F};
}

}

TEST_CASE("prop_material makes a valid material file, metal for iron and brass") {
    const json::Value iron = scene3d::prop_material("iron", {}, 0);
    CHECK_MESSAGE(scene3d::validate_standard_material(iron).empty(),
                  errors_text(scene3d::validate_standard_material(iron)));
    CHECK(number_at(iron, "format") == 1.0);
    CHECK(metallic_of(iron) >= 0.8);
    CHECK(metallic_of(scene3d::prop_material("brass", {}, 0)) >= 0.8);
    CHECK(metallic_of(scene3d::prop_material("oak", {}, 0)) == 0.0);
    for (const std::string_view word :
         {"wood",   "oak",     "pine", "iron",   "brass",  "stone",        "marble", "cloth",
          "wicker", "painted", "red",  "orange", "yellow", "green",        "blue",   "purple",
          "white",  "black",   "grey", "gray",   "brown",  "no such thing"}) {
        const json::Value material = scene3d::prop_material(word, {}, 7);
        CHECK_MESSAGE(scene3d::validate_standard_material(material).empty(), word);
        CHECK(scene3d::parse_standard_material(material).ok());
    }
}

TEST_CASE("prop_material is the same for a word and seed, and moves a little with another seed") {
    const json::Value a = scene3d::prop_material("oak", {}, 3);
    CHECK(json::write(a) == json::write(scene3d::prop_material("oak", {}, 3)));
    const json::Value b = scene3d::prop_material("oak", {}, 4);
    CHECK(json::write(a) != json::write(b));
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(std::abs(channel(a, i) - channel(b, i)) < 0.1);
    }
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(std::round(channel(a, i) * 1000.0) == doctest::Approx(channel(a, i) * 1000.0));
    }
}

TEST_CASE("a color word is painted in that color, and a word in no table is plain painted") {
    const json::Value red = scene3d::prop_material("red", {}, 0);
    CHECK(channel(red, 0) > 0.5);
    CHECK(channel(red, 1) < 0.3);
    CHECK(channel(red, 2) < 0.3);
    CHECK(metallic_of(red) == 0.0);
    const json::Value blue = scene3d::prop_material("blue", {}, 0);
    CHECK(channel(blue, 2) > channel(blue, 0));
    CHECK(json::write(scene3d::prop_material("grey", {}, 0)) ==
          json::write(scene3d::prop_material("gray", {}, 0)));
    CHECK(json::write(scene3d::prop_material("glass", {}, 2)) ==
          json::write(scene3d::prop_material("painted", {}, 2)));
}

TEST_CASE("a palette color near the material's own replaces it, a far one does not") {
    const json::Value plain = scene3d::prop_material("wood", {}, 5);
    const Color wood = albedo_of(plain);
    const Color near_brown{wood.x * 0.96F, wood.y * 0.96F, wood.z * 0.96F, 1.0F};
    const std::vector<Color> palette{{0.1F, 0.2F, 0.9F, 1.0F}, near_brown};
    const json::Value tinted = scene3d::prop_material("wood", palette, 5);
    CHECK(channel(tinted, 0) == doctest::Approx(near_brown.x).epsilon(0.002));
    CHECK(channel(tinted, 1) == doctest::Approx(near_brown.y).epsilon(0.002));
    CHECK(channel(tinted, 2) == doctest::Approx(near_brown.z).epsilon(0.002));
    CHECK(scene3d::validate_standard_material(tinted).empty());

    const std::vector<Color> far{{0.1F, 0.2F, 0.9F, 1.0F}, {0.9F, 0.9F, 0.1F, 1.0F}};
    CHECK(json::write(scene3d::prop_material("wood", far, 5)) == json::write(plain));
}

TEST_CASE("prop_paint is a valid stack with a weather layer over a base layer per slot") {
    const scene3d::PropKind& crate = kind_named("crate");
    const std::map<std::string, json::Value> slots{{"body", scene3d::prop_material("oak", {}, 1)},
                                                   {"trim", scene3d::prop_material("iron", {}, 1)}};

    CHECK_FALSE(scene3d::prop_paint(scene3d::read_prop_brief("a tall crate", crate),
                                    "props/crate.glb", slots)
                    .has_value());

    const auto weathered = scene3d::prop_paint(
        scene3d::read_prop_brief("a weathered mossy crate", crate), "props/crate.glb", slots);
    REQUIRE(weathered.has_value());
    CHECK_MESSAGE(slash::procedural::validate_paint(*weathered).empty(),
                  errors_text(slash::procedural::validate_paint(*weathered)));
    CHECK(weathered->find("model")->as_string() == "props/crate.glb");
    const json::Array& layers = weathered->find("layers")->as_array();
    REQUIRE(layers.size() == 3);
    CHECK(layers[0].find("name")->as_string() == "body");
    CHECK(layers[0].find("mask") == nullptr);
    CHECK(layers[1].find("name")->as_string() == "trim");
    CHECK(layers[1].find("mask")->find("material")->as_string() == "trim");
    CHECK(number_at(*layers[1].find("fill"), "metallic") == 1.0);
    CHECK(layers[1].find("fill")->find("albedo")->as_array().size() == 3);
    const json::Value& weather = *layers[2].find("weather");
    CHECK(number_at(weather, "age") == doctest::Approx(0.6));
    CHECK(number_at(weather, "moss") == 1.0);
    CHECK(weather.find("rust") == nullptr);
    CHECK(weather.find("dust") == nullptr);
}

TEST_CASE("a weather word alone sets no age, and an age word alone sets no weather") {
    const scene3d::PropKind& crate = kind_named("crate");
    const std::map<std::string, json::Value> slots{{"body", scene3d::prop_material("oak", {}, 1)}};
    const auto rusty = scene3d::prop_paint(scene3d::read_prop_brief("a rusty crate", crate),
                                           "props/crate.glb", slots);
    REQUIRE(rusty.has_value());
    CHECK(slash::procedural::validate_paint(*rusty).empty());
    const json::Value& rust_layer = *rusty->find("layers")->as_array().back().find("weather");
    CHECK(rust_layer.find("age") == nullptr);
    CHECK(number_at(rust_layer, "rust") == 1.0);

    const auto old = scene3d::prop_paint(scene3d::read_prop_brief("an ancient dusty crate", crate),
                                         "props/crate.glb", slots);
    REQUIRE(old.has_value());
    const json::Value& old_layer = *old->find("layers")->as_array().back().find("weather");
    CHECK(number_at(old_layer, "age") == doctest::Approx(0.9));
    CHECK(number_at(old_layer, "dust") == 1.0);

    const auto aged = scene3d::prop_paint(scene3d::read_prop_brief("an old crate", crate),
                                          "props/crate.glb", slots);
    REQUIRE(aged.has_value());
    const json::Value& aged_layer = *aged->find("layers")->as_array().back().find("weather");
    CHECK(number_at(aged_layer, "age") == doctest::Approx(0.7));
    CHECK(aged_layer.find("rust") == nullptr);
    CHECK(aged_layer.find("moss") == nullptr);
    CHECK(aged_layer.find("dust") == nullptr);
}

TEST_CASE("a model's material names are the recipe's slots, which prop_paint's masks name") {
    for (const scene3d::PropKind& kind : scene3d::builtin_prop_kinds()) {
        const auto recipe = scene3d::make_prop_recipe(kind, scene3d::PropWish{}, 1);
        REQUIRE(recipe.ok());
        const scene3d::MeshMapMesh mesh = scene3d::mesh_map_mesh(load(recipe.value()));
        const json::Value& prop = *kind.recipe.find("prop");
        CHECK_MESSAGE(!mesh.material_names.empty(), kind.name);
        for (const std::string& name : mesh.material_names) {
            CHECK_MESSAGE((name == "default" || prop.find("slots")->find(name) != nullptr),
                          kind.name << " names the material " << name << ", which is no slot");
        }
    }
    const scene3d::PropKind& crate = kind_named("crate");
    const auto banded = scene3d::make_prop_recipe(
        crate, scene3d::read_prop_brief("a crate with iron bands", crate), 1);
    REQUIRE(banded.ok());
    const scene3d::MeshMapMesh mesh = scene3d::mesh_map_mesh(load(banded.value()));
    CHECK(contains(mesh.material_names, "body"));
    CHECK(contains(mesh.material_names, "trim"));
}

namespace {

namespace command = slash::command;
namespace world = slash::world;

struct Project {
    std::string root;
    world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;

    explicit Project(std::string name, const std::map<std::string, std::string_view>& files = {})
        : root(std::move(name)) {
        std::filesystem::remove_all(root);
        REQUIRE(slash::platform::create_directories(root).ok());
        for (const auto& [file, text] : files) {
            const std::string path = root + "/" + file;
            REQUIRE(slash::platform::create_directories(
                        std::filesystem::path(path).parent_path().string())
                        .ok());
            REQUIRE(slash::platform::write_file(path, text).ok());
        }
        REQUIRE(slash::platform::write_file(root + "/main.scene.json",
                                            R"({"format": 1, "entities": {}})")
                    .ok());
        world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        command::SessionOptions options;
        options.project_root = root;
        options.capture_logs = false;
        session = std::make_unique<command::Session>(components, commands, std::move(options));
        ok("scene.open", R"({"path": "main.scene.json"})");
    }
    Project(const Project&) = delete;
    Project& operator=(const Project&) = delete;
    Project(Project&&) = delete;
    Project& operator=(Project&&) = delete;
    ~Project() {
        session.reset();
        std::filesystem::remove_all(root);
    }

    json::Value ok(std::string_view name, std::string_view params = "{}") {
        command::Reply reply = session->call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return std::move(reply.value);
    }

    command::Reply call(std::string_view name, std::string_view params) {
        return session->call(name, parse(params));
    }

    std::optional<std::string> text(std::string_view path) {
        auto read = session->read_project_file(path);
        REQUIRE(read.ok());
        return read.value();
    }

    json::Value file(std::string_view path) {
        const std::optional<std::string> read = text(path);
        REQUIRE_MESSAGE(read.has_value(), path);
        return parse(*read);
    }
};

std::vector<std::string> paths_of(json::Value& reply) {
    std::vector<std::string> out;
    for (json::Value& file : reply["files"].as_array()) {
        out.push_back(file["path"].as_string());
    }
    return out;
}

std::map<std::string, std::string> hashes_of(json::Value& reply) {
    std::map<std::string, std::string> out;
    for (json::Value& file : reply["files"].as_array()) {
        out[file["path"].as_string()] = file["hash"].as_string();
    }
    return out;
}

constexpr std::string_view kCrate = R"({"name": "Crate", "kind": "crate", "seed": 1,
    "brief": "a tall weathered oak crate with iron bands", "export": ["recipe"]})";

constexpr std::string_view kBarrow = R"json({"name": "Barrow",
    "parameters": {"length": 1.1},
    "materials": {"tray": {"albedo_color": [0.2, 0.3, 0.6, 1]},
                  "frame": {"albedo_color": [0.4, 0.3, 0.2, 1]}},
    "parts": [
        {"name": "tray", "shape": "box", "size": ["=length", 0.25, 0.7], "position": [0, 0.5, 0],
         "material": "tray"},
        {"name": "handle", "shape": "cylinder", "radius": 0.02, "height": 0.8, "sides": 6,
         "position": [0.35, 0.45, 0.3], "rotation": [0, 0, 1.5708], "material": "frame",
         "array": {"count": 2, "position": [0, 0, -0.6]}},
        {"name": "wheel", "shape": "torus", "outer_radius": 0.2, "inner_radius": 0.14,
         "position": [-0.55, 0.2, 0], "rotation": [0, 0, 1.5708], "sides": 12, "ring_sides": 6,
         "material": "frame"}],
    "points": [{"name": "grip", "position": [0.75, 0.45, 0]}]})json";

}

TEST_CASE("prop.generate makes a crate's recipe and materials, the same bytes twice, and undoes") {
    Project project("prop_generate_crate");
    json::Value made = project.ok("prop.generate", kCrate);
    CHECK(made["recipe"].as_string() == "props/crate.model.json");
    CHECK(made["kind"].as_string() == "crate");
    const std::vector<std::string> paths = paths_of(made);
    REQUIRE(paths.size() == 3);
    CHECK(paths[0] == "props/crate.model.json");
    CHECK(paths[1] == "props/crate_body.standard_material.json");
    CHECK(paths[2] == "props/crate_trim.standard_material.json");
    CHECK(made["triangles"].as_int() > 0);
    CHECK(made["size"].as_array().size() == 3);
    const auto words = [&](const char* list) {
        std::vector<std::string> out;
        for (json::Value& word : made[list].as_array()) {
            out.push_back(word.as_string());
        }
        return out;
    };
    CHECK(contains(words("understood"), "tall"));
    CHECK(contains(words("understood"), "weathered"));
    CHECK(contains(words("understood"), "iron bands"));
    CHECK(words("ignored").empty());

    const std::string recipe_bytes = *project.text("props/crate.model.json");
    json::Value recipe = project.file("props/crate.model.json");
    CHECK(recipe["materials"]["body"].as_string() == "props/crate_body.standard_material.json");
    CHECK(recipe["prop"]["kind"].as_string() == "crate");
    CHECK(recipe["prop"]["seed"].as_int() == 1);
    CHECK(recipe["prop"]["brief"].as_string() == "a tall weathered oak crate with iron bands");
    json::Value body = project.file("props/crate_body.standard_material.json");
    CHECK(body["albedo_color"].as_array().size() == 4);
    auto loaded =
        scene3d::load_model(*project.text("props/crate.model.json"), "props/crate.model.json",
                            [&](std::string_view path) -> slash::Result<std::string> {
                                const auto text = project.text(path);
                                if (!text) {
                                    return slash::make_error(slash::ErrorCode::NotFound, "no file");
                                }
                                return *text;
                            });
    REQUIRE_MESSAGE(loaded.ok(), (loaded.ok() ? "" : loaded.error().message));
    CHECK_FALSE(loaded.value().collision.empty());

    project.ok("undo");
    for (const std::string& path : paths) {
        CHECK_MESSAGE(project.text(path) == std::nullopt, path);
    }
    json::Value again = project.ok("prop.generate", kCrate);
    CHECK(hashes_of(again) == hashes_of(made));
    CHECK(*project.text("props/crate.model.json") == recipe_bytes);
}

TEST_CASE("prop.generate with dry_run writes nothing and lists the files") {
    Project project("prop_generate_dry");
    json::Value dry = project.ok("prop.generate",
                                 R"({"name": "Crate", "kind": "crate", "seed": 1, "dry_run": true,
            "export": ["recipe"]})");
    CHECK(dry["dry_run"].as_bool());
    json::Value listed = dry["result"];
    CHECK(paths_of(listed).size() == 3);
    CHECK(project.text("props/crate.model.json") == std::nullopt);
    CHECK(project.text("props/crate_body.standard_material.json") == std::nullopt);
}

TEST_CASE("prop.generate writes a name as its slug") {
    Project project("prop_generate_slug");
    json::Value made = project.ok(
        "prop.generate", R"({"name": "Old Lantern", "kind": "lantern", "export": ["recipe"]})");
    CHECK(made["recipe"].as_string() == "props/old_lantern.model.json");
    CHECK(project.text("props/old_lantern.model.json").has_value());
    command::Reply none = project.call("prop.generate", R"({"name": "###", "kind": "crate"})");
    CHECK_FALSE(none.ok);
    CHECK(none.data["path"].as_string() == "/name");
    CHECK(none.message.find("a letter or a digit") != std::string::npos);
}

TEST_CASE("prop.generate: another seed overwrites the files and undo puts the first back") {
    Project project("prop_generate_overwrite");
    json::Value first = project.ok(
        "prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1, "export": ["recipe"]})");
    const std::string first_bytes = *project.text("props/crate.model.json");
    const std::string first_body = *project.text("props/crate_body.standard_material.json");
    json::Value second = project.ok(
        "prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 2, "export": ["recipe"]})");
    CHECK(hashes_of(first) != hashes_of(second));
    CHECK(*project.text("props/crate.model.json") != first_bytes);
    project.ok("undo");
    CHECK(*project.text("props/crate.model.json") == first_bytes);
    CHECK(*project.text("props/crate_body.standard_material.json") == first_body);
}

TEST_CASE("prop.generate names the closest kind for a misspelt one") {
    Project project("prop_generate_kind_typo");
    command::Reply reply = project.call("prop.generate", R"({"name": "Crate", "kind": "crat"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/kind");
    CHECK(reply.message.find("\"crate\"") != std::string::npos);
    CHECK(project.text("props/crat.model.json") == std::nullopt);
}

TEST_CASE("prop.generate needs exactly one of kind, parts and recipe") {
    Project project("prop_generate_sources");
    command::Reply reply = project.call("prop.generate", R"({"name": "A", "brief": "a crate"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.message.find("a brief alone needs a kind, parts, or ai.recipe or ai.model") !=
          std::string::npos);
    reply = project.call("prop.generate", R"({"name": "A"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.message.find("give one of kind, parts or recipe") != std::string::npos);
    reply = project.call("prop.generate", R"({"name": "A", "kind": "crate",
        "parts": [{"shape": "box"}]})");
    CHECK_FALSE(reply.ok);
    reply = project.call("prop.generate", R"({"kind": "crate"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/name");
}

TEST_CASE("prop.generate builds a wheelbarrow from parts, with collision, and saves it as a kind") {
    Project project("prop_generate_parts");
    json::Value request = parse(kBarrow);
    request["save_kind"] = "wheelbarrow";
    request["export"] = json::Array{"recipe"};
    command::Reply reply = project.session->call("prop.generate", request);
    REQUIRE_MESSAGE(reply.ok, reply.message);
    const std::vector<std::string> paths = paths_of(reply.value);
    CHECK(std::ranges::find(paths, "props/barrow.model.json") != paths.end());
    CHECK(std::ranges::find(paths, "props/barrow_tray.standard_material.json") != paths.end());
    CHECK(std::ranges::find(paths, "props/barrow_frame.standard_material.json") != paths.end());
    CHECK(std::ranges::find(paths, "props/kinds/wheelbarrow.model.json") != paths.end());
    CHECK_FALSE(reply.value.find("kind") != nullptr);

    json::Value recipe = project.file("props/barrow.model.json");
    json::Value& parts = recipe["parts"];
    REQUIRE(parts.as_array().size() == 4);
    json::Value& collision = parts.as_array().back();
    CHECK(collision["name"].as_string() == "collision-convcolonly");
    CHECK(collision["shape"].as_string() == "box");
    json::Array& size = reply.value["size"].as_array();
    CHECK(collision["size"].as_array()[0].as_double() == doctest::Approx(size[0].as_double()));
    CHECK(collision["size"].as_array()[1].as_double() == doctest::Approx(size[1].as_double()));
    json::Value tray = project.file("props/barrow_tray.standard_material.json");
    CHECK(tray["format"].as_int() == 1);
    CHECK(tray["albedo_color"].as_array()[2].as_double() == doctest::Approx(0.6));
    CHECK(recipe["materials"]["tray"].as_string() == "props/barrow_tray.standard_material.json");
    CHECK(recipe.find("prop") == nullptr);

    json::Value saved = project.file("props/kinds/wheelbarrow.model.json");
    CHECK(saved["prop"]["group"].as_string() == "project");
    CHECK(saved["prop"]["ranges"]["length"].as_array()[0].as_double() ==
          doctest::Approx(1.1 * 0.75));
    CHECK(saved["materials"]["tray"]["albedo_color"].as_array()[2].as_double() ==
          doctest::Approx(0.6));
    CHECK(saved["prop"]["slots"]["tray"].is_null());
    CHECK(saved["prop"]["slots"]["frame"].is_null());
    auto kind = scene3d::parse_prop_kind("wheelbarrow", saved);
    REQUIRE_MESSAGE(kind.ok(), (kind.ok() ? "" : kind.error().message));
    json::Value again = project.ok(
        "prop.generate",
        R"({"name": "Barrow Two", "kind": "wheelbarrow", "seed": 2, "export": ["recipe"]})");
    CHECK(again["kind"].as_string() == "wheelbarrow");
    CHECK(again["recipe"].as_string() == "props/barrow_two.model.json");
    json::Value second = project.file("props/barrow_two.model.json");
    CHECK(second["prop"]["kind"].as_string() == "wheelbarrow");
    const double length = second["parameters"]["length"].as_double();
    CHECK(length >= 1.1 * 0.75 - 0.001);
    CHECK(length <= 1.1 * 1.25 + 0.001);
}

TEST_CASE("prop.generate: a kind saved earlier in the same batch is found") {
    Project project("prop_generate_batch_kind");
    command::Reply reply = project.call("batch", R"({"commands": [
        {"command": "prop.generate", "params": {"name": "Plank", "save_kind": "plank_kind",
            "parts": [{"name": "plank", "shape": "box", "size": [1, 0.1, 0.2],
                       "position": [0, 0.05, 0]}], "export": ["recipe"]}},
        {"command": "prop.generate", "params": {"name": "Plank Two", "kind": "plank_kind",
            "export": ["recipe"]}}]})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(project.text("props/plank_two.model.json").has_value());
}

TEST_CASE(
    "prop.generate: a subtraction that empties the model fails in /parts and writes nothing") {
    Project project("prop_generate_empty");
    command::Reply reply = project.call("prop.generate", R"({"name": "Void", "export": ["recipe"],
        "parts": [{"name": "keep", "shape": "box", "size": [1, 1, 1],
                   "children": [{"shape": "box", "operation": "subtraction",
                                 "size": [2, 2, 2]}]}]})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string().starts_with("/parts"));
    CHECK(project.text("props/void.model.json") == std::nullopt);
}

TEST_CASE("prop.generate: more than 4096 shapes fail at /parts and write nothing") {
    Project project("prop_generate_too_many");
    json::Array parts;
    for (int i = 0; i < 4097; ++i) {
        parts.push_back(parse(R"({"shape": "box", "size": [0.1, 0.1, 0.1]})"));
    }
    json::Value request = json::Object{};
    request["name"] = "Many";
    request["parts"] = std::move(parts);
    command::Reply reply = project.session->call("prop.generate", request);
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/parts");
    CHECK(project.text("props/many.model.json") == std::nullopt);
}

TEST_CASE("prop.generate: a misspelt part field is named at its pointer with the field it means") {
    Project project("prop_generate_misspelt");
    command::Reply reply = project.call(
        "prop.generate", R"({"name": "Bad", "parts": [{"shape": "box", "sizee": [1, 1, 1]}]})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/parts/0/sizee");
    CHECK(reply.message.find("did you mean \"size\"") != std::string::npos);
    CHECK(project.text("props/bad.model.json") == std::nullopt);
    CHECK(project.text("props/bad_x.standard_material.json") == std::nullopt);
}

TEST_CASE("prop.generate: an error in a parameter or a material keeps its own pointer") {
    Project project("prop_generate_pointers");
    command::Reply reply = project.call("prop.generate", R"({"name": "Bad", "parameters": {"w": 1},
        "parts": [{"shape": "box", "size": ["=width", 1, 1]}]})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string().starts_with("/parts/0/size"));
    reply = project.call("prop.generate", R"({"name": "Bad", "materials": {"a": {}},
        "parts": [{"shape": "box", "material": "b"}]})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/parts/0/material");
}

TEST_CASE("prop.generate: recipe makes the other files again, byte for byte") {
    Project project("prop_generate_recipe");
    json::Value made = project.ok("prop.generate", kCrate);
    const std::string recipe_bytes = *project.text("props/crate.model.json");
    const std::string body = *project.text("props/crate_body.standard_material.json");
    REQUIRE(std::filesystem::remove(project.root + "/props/crate_body.standard_material.json"));
    REQUIRE(std::filesystem::remove(project.root + "/props/crate_trim.standard_material.json"));
    json::Value again = project.ok("prop.generate",
                                   R"({"recipe": "props/crate.model.json", "export": ["recipe"]})");
    CHECK(paths_of(again) == paths_of(made));
    CHECK(hashes_of(again) == hashes_of(made));
    CHECK(*project.text("props/crate.model.json") == recipe_bytes);
    CHECK(*project.text("props/crate_body.standard_material.json") == body);
    CHECK(again["kind"].as_string() == "crate");
    CHECK(again["understood"].as_array().size() == made["understood"].as_array().size());
}

TEST_CASE("prop.generate: recipe of parts keeps the materials as written") {
    Project project("prop_generate_recipe_parts");
    json::Value request = parse(kBarrow);
    request["export"] = json::Array{"recipe"};
    json::Value made = project.session->call("prop.generate", request).value;
    const std::string tray = *project.text("props/barrow_tray.standard_material.json");
    json::Value again = project.ok(
        "prop.generate", R"({"recipe": "props/barrow.model.json", "export": ["recipe"]})");
    CHECK(hashes_of(again) == hashes_of(made));
    CHECK(*project.text("props/barrow_tray.standard_material.json") == tray);
}

TEST_CASE("prop.generate: recipe's name and out must match the file") {
    Project project("prop_generate_recipe_names");
    project.ok("prop.generate", kCrate);
    command::Reply reply =
        project.call("prop.generate", R"({"recipe": "props/crate.model.json", "name": "Barrel"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/name");
    reply =
        project.call("prop.generate",
                     R"({"recipe": "props/crate.model.json", "name": "Crate", "out": "other"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/out");
    reply = project.call("prop.generate", R"({"recipe": "props/nothing.model.json"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/recipe");
    reply = project.call("prop.generate", R"({"recipe": "props/crate.json"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/recipe");
    CHECK(project
              .call("prop.generate", R"({"recipe": "props/crate.model.json", "name": "Crate",
                  "out": "props/", "export": ["recipe"]})")
              .ok);
}

TEST_CASE("prop.generate: a brief with parts reads colors and conditions, and sizes are ignored") {
    Project project("prop_generate_parts_brief");
    json::Value request = parse(kBarrow);
    request["brief"] = "a red barrow, tall";
    request["export"] = json::Array{"recipe"};
    json::Value made = project.session->call("prop.generate", request).value;
    json::Value frame = project.file("props/barrow_frame.standard_material.json");
    json::Value red = scene3d::prop_material("red", {}, 0);
    CHECK(frame["albedo_color"].as_array()[0].as_double() ==
          doctest::Approx(red["albedo_color"].as_array()[0].as_double()));
    json::Value tray = project.file("props/barrow_tray.standard_material.json");
    CHECK(tray["albedo_color"].as_array()[2].as_double() == doctest::Approx(0.6));
    json::Value recipe = project.file("props/barrow.model.json");
    CHECK(recipe["prop"]["brief"].as_string() == "a red barrow, tall");
    bool tall_ignored = false;
    for (json::Value& word : made["ignored"].as_array()) {
        tall_ignored = tall_ignored || word.as_string() == "tall";
    }
    CHECK(tall_ignored);
    json::Value again = project.ok(
        "prop.generate", R"({"recipe": "props/barrow.model.json", "export": ["recipe"]})");
    CHECK(hashes_of(again) == hashes_of(made));
}

TEST_CASE(
    "prop.generate: a palette covering the recipe's folder moves the colors, one that doesn't "
    "leaves them") {
    const std::string covering = R"({"format": 1, "entries": {"palette/props": {"name": "Props",
        "colors": {"brown": "#734d2b"}, "links": ["props"]}}})";
    const std::string elsewhere = R"({"format": 1, "entries": {"palette/other": {"name": "Other",
        "colors": {"brown": "#734d2b"}, "links": ["other"]}}})";
    Project plain("prop_generate_palette_none");
    Project near_by("prop_generate_palette_props", {{"storyboard/style.json", covering}});
    Project far_off("prop_generate_palette_other", {{"storyboard/style.json", elsewhere}});
    const std::string_view request =
        R"({"name": "Crate", "kind": "crate", "seed": 1, "export": ["recipe"]})";
    plain.ok("prop.generate", request);
    near_by.ok("prop.generate", request);
    far_off.ok("prop.generate", request);
    const std::string body = "props/crate_body.standard_material.json";
    const auto red = [&](Project& project) {
        return project.file(body)["albedo_color"].as_array()[0].as_double();
    };
    CHECK(red(near_by) == doctest::Approx(115.0 / 255.0).epsilon(0.002));
    CHECK(red(plain) != doctest::Approx(115.0 / 255.0).epsilon(0.002));
    CHECK(*far_off.text(body) == *plain.text(body));
}

TEST_CASE("prop.generate: a triangle budget over the recipe fails it and writes nothing") {
    const std::string budget = R"({"format": 1, "entries": {"budget/props": {"name": "Props",
        "triangles": 10, "links": ["props"]}}})";
    Project project("prop_generate_budget", {{"storyboard/style.json", budget}});
    command::Reply reply = project.call(
        "prop.generate", R"({"name": "Crate", "kind": "crate", "export": ["recipe"]})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/kind");
    CHECK(reply.message.find("over the 10") != std::string::npos);
    CHECK(project.text("props/crate.model.json") == std::nullopt);
    CHECK(project.text("props/crate_body.standard_material.json") == std::nullopt);
    reply = project.call("prop.generate", R"({"name": "Slab", "export": ["recipe"],
        "parts": [{"name": "slab", "shape": "sphere", "radius": 0.5, "radial_segments": 24,
                   "rings": 12}]})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/parts");
    CHECK(project.text("props/slab.model.json") == std::nullopt);
}

TEST_CASE("prop.generate: save_kind writes a kind parse_prop_kind accepts, and a bad name fails") {
    Project project("prop_generate_save_kind");
    json::Value made = project.ok(
        "prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1, "save_kind": "my_crate",
            "brief": "a tall oak crate with iron bands", "export": ["recipe"]})");
    CHECK(paths_of(made).back() == "props/kinds/my_crate.model.json");
    json::Value saved = project.file("props/kinds/my_crate.model.json");
    auto kind = scene3d::parse_prop_kind("my_crate", saved);
    REQUIRE_MESSAGE(kind.ok(), (kind.ok() ? "" : kind.error().message));
    CHECK(saved["prop"]["slots"]["body"].as_string() == "oak");
    CHECK(saved["prop"]["slots"]["trim"].as_string() == "iron");
    CHECK(saved["prop"]["primary"].as_string() == "body");
    CHECK(saved["materials"]["body"].is_object());
    CHECK(saved["checks"]["max_triangles"].as_int() == 700);
    CHECK(saved["prop"]["words"].find("iron bands") != nullptr);
    CHECK(saved["prop"]["extras"].find("bands") != nullptr);
    json::Value other = project.ok("prop.generate",
                                   R"({"name": "Mine", "kind": "my_crate", "export": ["recipe"]})");
    CHECK(other["kind"].as_string() == "my_crate");

    command::Reply bad = project.call(
        "prop.generate", R"({"name": "Other", "kind": "crate", "save_kind": "Bad Name"})");
    REQUIRE_FALSE(bad.ok);
    CHECK(bad.code == command::code::kInvalidParams);
    CHECK(bad.data["path"].as_string() == "/save_kind");
    CHECK_FALSE(project.text("props/other.model.json").has_value());
}

TEST_CASE("prop.generate: save_kind of a recipe saves its material files inline") {
    Project project("prop_generate_save_recipe_kind");
    project.ok("prop.generate", kCrate);
    json::Value made =
        project.ok("prop.generate", R"({"recipe": "props/crate.model.json", "save_kind": "kept",
            "export": ["recipe"]})");
    CHECK(paths_of(made).back() == "props/kinds/kept.model.json");
    json::Value saved = project.file("props/kinds/kept.model.json");
    CHECK(saved["materials"]["body"].is_object());
    CHECK(saved["materials"]["body"].find("format") == nullptr);
    CHECK(saved["materials"]["body"].find("albedo_color") != nullptr);
}

TEST_CASE("prop.generate: a saved kind keeps its explicit materials when no brief names them") {
    Project project("prop_generate_saved_kind_materials");
    json::Value request = parse(kBarrow);
    request["save_kind"] = "wheelbarrow";
    request["export"] = json::Array{"recipe"};
    command::Reply saved = project.session->call("prop.generate", request);
    REQUIRE_MESSAGE(saved.ok, saved.message);
    const std::optional<std::string> tray =
        project.text("props/barrow_tray.standard_material.json");
    const std::optional<std::string> frame =
        project.text("props/barrow_frame.standard_material.json");
    REQUIRE(tray.has_value());
    REQUIRE(frame.has_value());

    project.ok("prop.generate",
               R"({"name": "Barrow Two", "kind": "wheelbarrow", "seed": 2, "export": ["recipe"]})");
    CHECK(project.text("props/barrow_two_tray.standard_material.json") == tray);
    CHECK(project.text("props/barrow_two_frame.standard_material.json") == frame);
}

TEST_CASE("prop.generate: a brief overrides one slot of a saved kind and keeps the other") {
    Project project("prop_generate_saved_kind_brief_override");
    json::Value request = parse(kBarrow);
    request["save_kind"] = "wheelbarrow";
    request["export"] = json::Array{"recipe"};
    command::Reply saved = project.session->call("prop.generate", request);
    REQUIRE_MESSAGE(saved.ok, saved.message);
    const std::optional<std::string> tray =
        project.text("props/barrow_tray.standard_material.json");
    const std::optional<std::string> frame =
        project.text("props/barrow_frame.standard_material.json");
    REQUIRE(tray.has_value());
    REQUIRE(frame.has_value());

    json::Value overridden =
        project.ok("prop.generate", R"({"name": "Iron Barrow", "kind": "wheelbarrow", "seed": 2,
            "brief": "an iron tray", "export": ["recipe"]})");
    CHECK(overridden["understood"] == parse(R"(["iron tray"])"));
    CHECK(project.text("props/iron_barrow_tray.standard_material.json") ==
          json::write(scene3d::prop_material("iron", {}, 2)));
    CHECK(project.text("props/iron_barrow_frame.standard_material.json") == frame);

    json::Value primary =
        project.ok("prop.generate", R"({"name": "Wood Barrow", "kind": "wheelbarrow", "seed": 3,
            "brief": "a wood wheelbarrow", "export": ["recipe"]})");
    CHECK(primary["understood"] == parse(R"(["wood"])"));
    CHECK(project.text("props/wood_barrow_tray.standard_material.json") == tray);
    CHECK(project.text("props/wood_barrow_frame.standard_material.json") ==
          json::write(scene3d::prop_material("wood", {}, 3)));
}

TEST_CASE(
    "prop.generate: parts that only collide say they draw nothing, not that a subtraction did") {
    Project project("prop_generate_collision_only");
    command::Reply reply = project.call("prop.generate", R"({"name": "Ghost", "export": ["recipe"],
        "parts": [{"name": "box-colonly", "shape": "box", "size": [1, 1, 1]}]})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/parts");
    CHECK(reply.message.find("draws nothing") != std::string::npos);
    CHECK(reply.message.find("every part only collides") != std::string::npos);
    CHECK(reply.message.find("subtracts") == std::string::npos);
    CHECK(project.text("props/ghost.model.json") == std::nullopt);
}

TEST_CASE("prop.generate: a recipe keeps the brief and seed it was made with") {
    constexpr std::string_view kPlain =
        R"({"format": 1, "parts": [{"name": "b", "shape": "box", "size": [1, 1, 1]},
            {"name": "c-colonly", "shape": "box", "size": [1, 1, 1]}]})";
    Project project("prop_generate_recipe_keeps", {{"props/plain.model.json", kPlain}});
    project.ok("prop.generate", kCrate);
    for (const char* recipe : {"props/crate.model.json", "props/plain.model.json"}) {
        for (const char* field : {"brief", "seed"}) {
            json::Value request = json::Object{};
            request["recipe"] = std::string(recipe);
            request[field] = std::string(field) == "brief" ? json::Value("a red crate")
                                                           : json::Value(std::int64_t{3});
            command::Reply reply = project.session->call("prop.generate", request);
            REQUIRE_FALSE(reply.ok);
            CHECK_MESSAGE(reply.data["path"].as_string() == std::string("/") + field, recipe, " ",
                          field);
            CHECK(reply.message.find("keeps the brief and seed it was made with") !=
                  std::string::npos);
        }
    }
}

TEST_CASE("prop.generate: a kind saved earlier in the batch is offered for a misspelt one") {
    Project project("prop_generate_batch_typo");
    command::Reply reply = project.call("batch", R"({"commands": [
        {"command": "prop.generate", "params": {"name": "Plank", "save_kind": "plank_kind",
            "parts": [{"name": "plank", "shape": "box", "size": [1, 0.1, 0.2],
                       "position": [0, 0.05, 0]}], "export": ["recipe"]}},
        {"command": "prop.generate", "params": {"name": "Plank Two", "kind": "plank_kynd",
            "export": ["recipe"]}}]})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.message.find("did you mean \"plank_kind\"") != std::string::npos);
}

TEST_CASE("prop.generate: a project kind on disk is offered for a misspelt one") {
    Project project("prop_generate_disk_typo");
    project.ok("prop.generate", R"({"name": "Plank", "save_kind": "plank_kind",
        "parts": [{"name": "plank", "shape": "box", "size": [1, 0.1, 0.2]}],
        "export": ["recipe"]})");
    command::Reply reply =
        project.call("prop.generate", R"({"name": "Two", "kind": "plank_kynd"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/kind");
    CHECK(reply.message.find("did you mean \"plank_kind\"") != std::string::npos);
}

TEST_CASE("prop.generate: the shape limit reached at a later part is pointed at /parts") {
    Project project("prop_generate_shape_limit_deep");
    json::Array parts;
    for (int i = 0; i < 5; ++i) {
        parts.push_back(parse(R"({"shape": "box", "size": [0.1, 0.1, 0.1],
            "array": {"count": 1000, "position": [0.2, 0, 0]}})"));
    }
    json::Value request = json::Object{};
    request["name"] = "Deep";
    request["parts"] = std::move(parts);
    command::Reply reply = project.session->call("prop.generate", request);
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/parts");
    CHECK(reply.message.find("makes more than 4096 shapes") != std::string::npos);
    CHECK(project.text("props/deep.model.json") == std::nullopt);
}

TEST_CASE("prop.generate: a save_kind that parse_prop_kind refuses fails at /save_kind and "
          "stages nothing") {
    Project project("prop_generate_save_kind_refused");
    command::Reply reply = project.call("prop.generate", R"({"name": "Odd", "save_kind": "odd",
        "export": ["recipe"], "parameters": {"w": 0.0001},
        "parts": [{"name": "plank", "shape": "box", "size": ["=w + 1", 0.1, 0.2]}]})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/save_kind");
    CHECK(reply.message.find("must be between low and high") != std::string::npos);
    CHECK(project.text("props/odd.model.json") == std::nullopt);
    CHECK(project.text("props/kinds/odd.model.json") == std::nullopt);
}

TEST_CASE("prop.generate: a project kind wins over a built-in one of the same name") {
    Project project("prop_generate_project_kind");
    project.ok("prop.generate", R"({"name": "Mine", "save_kind": "crate", "export": ["recipe"],
        "parts": [{"name": "plank", "shape": "box", "size": [1, 0.1, 0.2],
                   "position": [0, 0.05, 0]}]})");
    json::Value made =
        project.ok("prop.generate", R"({"name": "Made", "kind": "crate", "export": ["recipe"]})");
    CHECK(made["triangles"].as_int() == 12);
}

namespace {

scene3d::Model load_in(Project& project, const std::string& path) {
    const std::string file = path.substr(0, path.find("::"));
    const std::optional<std::string> bytes = project.text(file);
    REQUIRE_MESSAGE(bytes.has_value(), file);
    auto model =
        scene3d::load_model(*bytes, path, [&](std::string_view name) -> slash::Result<std::string> {
            const auto text = project.text(name);
            if (!text) {
                return slash::make_error(slash::ErrorCode::NotFound, "no file");
            }
            return *text;
        });
    REQUIRE_MESSAGE(model.ok(), (model.ok() ? "" : model.error().message));
    return std::move(model).value();
}

double uv_area(const scene3d::Model& model) {
    double area = 0.0;
    for (const scene3d::ModelMesh& mesh : model.meshes) {
        for (const scene3d::ModelSurface& surface : mesh.surfaces) {
            for (std::size_t i = 0; i + 2 < surface.indices.size(); i += 3) {
                const auto& a = surface.vertices[surface.indices[i]].uv;
                const auto& b = surface.vertices[surface.indices[i + 1]].uv;
                const auto& c = surface.vertices[surface.indices[i + 2]].uv;
                area +=
                    std::abs(((b[0] - a[0]) * (c[1] - a[1])) - ((c[0] - a[0]) * (b[1] - a[1]))) /
                    2.0;
            }
        }
    }
    return area;
}

struct Tones {
    std::array<double, 3> mean{};
    double greyish = 0.0;
};

Tones tones_of(Project& project, const std::string& path) {
    const std::optional<std::string> bytes = project.text(path);
    REQUIRE_MESSAGE(bytes.has_value(), path);
    auto image = slash::render::decode_image(*bytes);
    REQUIRE_MESSAGE(image.ok(), path);
    const slash::render::Image& pixels = image.value();
    Tones tones;
    std::size_t grey = 0;
    const std::size_t count = static_cast<std::size_t>(pixels.width) * pixels.height;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint8_t* texel = &pixels.pixels[i * 4];
        for (std::size_t c = 0; c < 3; ++c) {
            tones.mean[c] += texel[c];
        }
        const auto [low, high] = std::minmax({texel[0], texel[1], texel[2]});
        if (high - low < 16) {
            ++grey;
        }
    }
    for (double& channel : tones.mean) {
        channel /= static_cast<double>(count);
    }
    tones.greyish = static_cast<double>(grey) / static_cast<double>(count);
    return tones;
}

std::size_t overlapping_texels(const scene3d::Model& model) {
    constexpr std::size_t kSize = 512;
    std::vector<std::uint8_t> covered(kSize * kSize, 0);
    std::size_t twice = 0;
    for (const scene3d::ModelMesh& mesh : model.meshes) {
        for (const scene3d::ModelSurface& surface : mesh.surfaces) {
            for (std::size_t i = 0; i + 2 < surface.indices.size(); i += 3) {
                std::array<std::array<double, 2>, 3> uv{};
                for (std::size_t k = 0; k < 3; ++k) {
                    const auto& v = surface.vertices[surface.indices[i + k]].uv;
                    uv[k] = {static_cast<double>(v[0]) * kSize, static_cast<double>(v[1]) * kSize};
                }
                const double area = ((uv[1][0] - uv[0][0]) * (uv[2][1] - uv[0][1])) -
                                    ((uv[2][0] - uv[0][0]) * (uv[1][1] - uv[0][1]));
                if (std::abs(area) < 1e-9) {
                    continue;
                }
                const double low_x = std::min({uv[0][0], uv[1][0], uv[2][0]});
                const double high_x = std::max({uv[0][0], uv[1][0], uv[2][0]});
                const double low_y = std::min({uv[0][1], uv[1][1], uv[2][1]});
                const double high_y = std::max({uv[0][1], uv[1][1], uv[2][1]});
                const double from_y = std::max(0.0, std::floor(low_y));
                const double to_y = std::min<double>(kSize - 1, std::floor(high_y));
                const double from_x = std::max(0.0, std::floor(low_x));
                const double to_x = std::min<double>(kSize - 1, std::floor(high_x));
                if (!(from_y <= to_y) || !(from_x <= to_x)) {
                    continue;
                }
                for (auto y = static_cast<std::size_t>(from_y); y <= static_cast<std::size_t>(to_y);
                     ++y) {
                    for (auto x = static_cast<std::size_t>(from_x);
                         x <= static_cast<std::size_t>(to_x); ++x) {
                        const double px = static_cast<double>(x) + 0.5;
                        const double py = static_cast<double>(y) + 0.5;
                        const double w1 = (((px - uv[0][0]) * (uv[2][1] - uv[0][1])) -
                                           ((uv[2][0] - uv[0][0]) * (py - uv[0][1]))) /
                                          area;
                        const double w2 = (((uv[1][0] - uv[0][0]) * (py - uv[0][1])) -
                                           ((px - uv[0][0]) * (uv[1][1] - uv[0][1]))) /
                                          area;
                        const double w0 = 1.0 - w1 - w2;
                        if (w0 > 1e-9 && w1 > 1e-9 && w2 > 1e-9) {
                            std::uint8_t& texel = covered[(y * kSize) + x];
                            if (texel == 1) {
                                ++twice;
                            }
                            texel = 1;
                        }
                    }
                }
            }
        }
    }
    return twice;
}

double height_of(const scene3d::Model& model) {
    const scene3d::Bounds bounds = scene3d::summarize(model).bounds;
    return static_cast<double>(bounds.max.y - bounds.min.y);
}

bool lists(const std::vector<std::string>& paths, std::string_view path) {
    return contains(paths, path);
}

std::vector<std::string> names_in(const json::Value& list, std::string_view field) {
    std::vector<std::string> out;
    for (const json::Value& word : list.find(field)->as_array()) {
        out.push_back(word.as_string());
    }
    return out;
}

}

TEST_CASE("prop.generate: variants are forms of the recipe, and the unpainted files follow") {
    Project project("prop_generate_variants");
    json::Value made = project.ok("prop.generate",
                                  R"({"name": "Crate", "kind": "crate", "seed": 1,
        "brief": "a crate", "variants": ["broken", "small"],
        "export": ["recipe", "glb", "prefab"]})");
    CHECK_FALSE(made["painted"].as_bool());
    const std::vector<std::string> paths = paths_of(made);
    CHECK(lists(paths, "props/crate.model.json"));
    CHECK(lists(paths, "props/crate.glb"));
    CHECK(lists(paths, "props/crate.prefab.json"));
    for (const std::string& path : paths) {
        CHECK_MESSAGE(!path.ends_with(".png"), path);
    }
    CHECK_FALSE(lists(paths, "props/crate.paint.json"));
    CHECK_FALSE(lists(paths, "props/crate.small.glb"));

    const json::Value recipe = project.file("props/crate.model.json");
    CHECK(recipe.find("variants")->find("broken") != nullptr);
    CHECK(recipe.find("variants")->find("small") != nullptr);
    const json::Array& listed = made["variants"].as_array();
    REQUIRE(listed.size() == 2);
    CHECK(listed[0].find("name")->as_string() == "broken");
    CHECK(listed[1].find("name")->as_string() == "small");
    CHECK(contains(names_in(listed[1], "understood"), "small"));
    const scene3d::Model base = load_in(project, "props/crate.model.json");
    const scene3d::Model small = load_in(project, "props/crate.model.json::small");
    CHECK(height_of(small) < height_of(base));
    (void)load_in(project, "props/crate.model.json::broken");

    const scene3d::Model glb = load_in(project, "props/crate.glb");
    CHECK(height_of(glb) == doctest::Approx(height_of(base)).epsilon(0.01));
    const json::Value prefab = project.file("props/crate.prefab.json");
    CHECK(prefab.find("components")->find("Model3D")->find("mesh")->as_string() ==
          "props/crate.model.json");
    CHECK(prefab.find("components")->find("Transform3D") != nullptr);
}

TEST_CASE("prop.generate: the prefab opens and its collision makes a static body") {
    Project project("prop_generate_prefab");
    json::Value made =
        project.ok("prop.generate", R"({"name": "Lantern", "kind": "lantern", "seed": 2,
        "export": ["recipe", "glb", "prefab"]})");
    CHECK_FALSE(made["painted"].as_bool());
    const json::Value prefab = project.file("props/lantern.prefab.json");
    CHECK(prefab.find("components")->find("Model3D")->find("mesh")->as_string() ==
          "props/lantern.model.json");
    project.ok("entity.create", R"({"id": "lamp", "extends": "props/lantern.prefab.json"})");
    project.ok("step", R"({"ticks": 2})");
    json::Value hit = project.ok("physics.raycast", R"({"from": [0, 5, 0], "to": [0, -5, 0]})");
    REQUIRE(hit.find("hit") != nullptr);
    CHECK(hit["hit"]["id"].as_string() == "lamp");
}

TEST_CASE("prop.generate: export lists what to write, and always includes the recipe") {
    Project project("prop_generate_export");
    command::Reply reply = project.call("prop.generate", R"({"name": "Crate", "kind": "crate",
        "export": ["glb", "prefab"]})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data["path"].as_string() == "/export");
    CHECK(reply.message.find("always includes recipe") != std::string::npos);
    CHECK(project.text("props/crate.model.json") == std::nullopt);

    json::Value only = project.ok("prop.generate", R"({"name": "Crate", "kind": "crate",
        "export": ["recipe", "glb"]})");
    const std::vector<std::string> paths = paths_of(only);
    CHECK(lists(paths, "props/crate.glb"));
    CHECK_FALSE(lists(paths, "props/crate.prefab.json"));
}

TEST_CASE("prop.generate: a variant's add word is ignored, and two that slug alike fail") {
    Project project("prop_generate_variant_words");
    json::Value made = project.ok("prop.generate", R"({"name": "Crate", "kind": "crate",
        "brief": "a crate", "variants": ["iron bands", "tall weathered", "wide"],
        "export": ["recipe"]})");
    const json::Array& listed = made["variants"].as_array();
    REQUIRE(listed.size() == 3);
    CHECK(contains(names_in(listed[0], "ignored"), "iron bands"));
    CHECK_FALSE(contains(names_in(listed[0], "understood"), "iron bands"));
    CHECK(contains(names_in(listed[1], "understood"), "tall"));
    CHECK(contains(names_in(listed[1], "ignored"), "weathered"));
    CHECK(contains(names_in(listed[2], "understood"), "wide"));
    const json::Value recipe = project.file("props/crate.model.json");
    CHECK(recipe.find("variants")->find("iron_bands")->find("parts") == nullptr);

    command::Reply twice = project.call("prop.generate", R"({"name": "Crate2", "kind": "crate",
        "variants": ["Small", "small"], "export": ["recipe"]})");
    REQUIRE_FALSE(twice.ok);
    CHECK(twice.data["path"].as_string() == "/variants/1");
    CHECK(project.text("props/crate2.model.json") == std::nullopt);
}

TEST_CASE("prop.generate: a weathered crate is painted, with a baked .glb for each variant") {
    Project project("prop_generate_painted");
    json::Value made = project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "brief": "a weathered oak crate with iron bands", "variants": ["broken"],
        "export": ["recipe", "glb", "prefab"]})");
    CHECK(made["painted"].as_bool());
    const std::vector<std::string> paths = paths_of(made);
    for (const char* path :
         {"props/crate.model.json", "props/crate.paint.json", "props/crate_albedo.png",
          "props/crate.standard_material.json", "props/crate.glb", "props/crate.broken.glb",
          "props/crate.broken_albedo.png", "props/crate.broken.standard_material.json",
          "props/crate.prefab.json"}) {
        CHECK_MESSAGE(lists(paths, path), path);
        CHECK_MESSAGE(project.text(path).has_value(), path);
    }
    CHECK(project.file("props/crate.prefab.json")["components"]["Model3D"]["mesh"].as_string() ==
          "props/crate.glb");
    const scene3d::Model glb = load_in(project, "props/crate.glb");
    REQUIRE_FALSE(glb.materials.empty());
    CHECK(glb.materials.front().albedo_image >= 0);
    CHECK_FALSE(glb.images.empty());
    CHECK(uv_area(glb) <= doctest::Approx(1.0).epsilon(0.01));
    CHECK(overlapping_texels(glb) == 0);
    CHECK(uv_area(load_in(project, "props/crate.model.json")) > 1.5);
    CHECK(overlapping_texels(load_in(project, "props/crate.model.json")) > 0);
    CHECK(glb.materials.front().name == "crate");
    const scene3d::Model broken = load_in(project, "props/crate.broken.glb");
    CHECK_FALSE(broken.images.empty());
    CHECK(broken.materials.front().name == "crate.broken");
    CHECK(overlapping_texels(broken) == 0);
    json::Value stack = project.file("props/crate.paint.json");
    CHECK(stack["model"].as_string() == "props/crate.model.json");
    CHECK(stack["layers"].as_array().back()["name"].as_string() == "weather");

    project.ok("undo");
    for (const std::string& path : paths) {
        CHECK_MESSAGE(project.text(path) == std::nullopt, path);
    }
}

TEST_CASE("prop.generate: recipe bakes again byte for byte and keeps an edited paint file") {
    Project project("prop_generate_repaint");
    json::Value made = project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "brief": "a rusty oak crate", "variants": ["iron"], "export": ["recipe", "glb"]})");
    REQUIRE(made["painted"].as_bool());
    const std::string glb = *project.text("props/crate.glb");
    const std::string iron = *project.text("props/crate.iron.glb");
    for (const char* gone : {"props/crate.glb", "props/crate_albedo.png", "props/crate.iron.glb",
                             "props/crate.iron_albedo.png"}) {
        REQUIRE(std::filesystem::remove(project.root + "/" + gone));
    }
    json::Value again = project.ok("prop.generate", R"({"recipe": "props/crate.model.json",
        "export": ["recipe", "glb"]})");
    CHECK(hashes_of(again) == hashes_of(made));
    CHECK(*project.text("props/crate.glb") == glb);
    CHECK(*project.text("props/crate.iron.glb") == iron);
    CHECK(again["painted"].as_bool());
    REQUIRE(again["variants"].as_array().size() == 1);
    CHECK(again["variants"].as_array().front()["name"].as_string() == "iron");

    command::Reply refused = project.call("prop.generate", R"({"recipe": "props/crate.model.json",
        "variants": ["wide"]})");
    REQUIRE_FALSE(refused.ok);
    CHECK(refused.data["path"].as_string() == "/variants");

    json::Value stack = project.file("props/crate.paint.json");
    REQUIRE(stack["layers"].as_array().back().find("weather")->find("rust") != nullptr);
    stack["layers"].as_array().back()["weather"]["rust"] = 0;
    const std::string edited = json::write(stack);
    REQUIRE(slash::platform::write_file(project.root + "/props/crate.paint.json", edited).ok());
    project.ok("prop.generate", R"({"recipe": "props/crate.model.json",
        "export": ["recipe", "glb"]})");
    CHECK(*project.text("props/crate.paint.json") == edited);
    CHECK(*project.text("props/crate.glb") != glb);
}

TEST_CASE("prop.generate: a dry run of a painted prop builds every file and writes none") {
    Project project("prop_generate_painted_dry");
    json::Value dry = project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "brief": "a dusty crate", "export": ["recipe", "glb", "prefab"], "dry_run": true})");
    json::Value listed = dry["result"];
    const std::vector<std::string> paths = paths_of(listed);
    CHECK(lists(paths, "props/crate_albedo.png"));
    CHECK(lists(paths, "props/crate.glb"));
    for (const std::string& path : paths) {
        CHECK_MESSAGE(project.text(path) == std::nullopt, path);
    }
}

TEST_CASE("prop.generate: slots that merge into one material still bake") {
    Project project("prop_generate_merged_slots");
    json::Value made = project.ok("prop.generate", R"({"name": "Table", "kind": "table", "seed": 1,
        "brief": "a weathered table", "export": ["recipe", "glb"]})");
    CHECK(made["painted"].as_bool());
    const scene3d::Model model = load_in(project, "props/table.model.json");
    std::vector<std::string> names;
    for (const scene3d::ModelMaterial& material : model.materials) {
        names.push_back(material.name);
    }
    CHECK(names.size() == 1);
    json::Value stack = project.file("props/table.paint.json");
    std::size_t base_layers = 0;
    for (const json::Value& layer : stack["layers"].as_array()) {
        if (layer.find("weather") == nullptr) {
            ++base_layers;
        }
    }
    CHECK(base_layers == names.size());
    for (const json::Value& layer : stack["layers"].as_array()) {
        const json::Value* mask = layer.find("mask");
        if (mask != nullptr && mask->find("material") != nullptr) {
            CHECK_MESSAGE(contains(names, mask->find("material")->as_string()),
                          mask->find("material")->as_string());
        }
    }
    CHECK(project.text("props/table.glb").has_value());
}

TEST_CASE("prop.generate: every kind's words make variants that build") {
    for (const scene3d::PropKind& kind : scene3d::builtin_prop_kinds()) {
        CAPTURE(kind.name);
        Project project("prop_generate_kind_variants");
        json::Array variants;
        for (const std::string& word : words_of_kind(kind)) {
            if (variants.size() < 8) {
                variants.emplace_back(word);
            }
        }
        for (const char* word : {"small", "large", "tall"}) {
            if (variants.size() < 8) {
                variants.emplace_back(std::string(word));
            }
        }
        json::Value request = json::Object{};
        request["name"] = kind.name;
        request["kind"] = kind.name;
        request["variants"] = std::move(variants);
        request["export"] = json::Array{"recipe"};
        command::Reply reply = project.session->call("prop.generate", request);
        CHECK_MESSAGE(reply.ok, reply.message);
        if (!reply.ok) {
            continue;
        }
        const std::string recipe = "props/" + kind.name + ".model.json";
        for (const json::Value& entry : reply.value["variants"].as_array()) {
            const scene3d::Model form =
                load_in(project, recipe + "::" + entry.find("name")->as_string());
            CHECK(scene3d::summarize(form).triangles > 0);
        }
    }
}

TEST_CASE("prop.generate: a variant's material word is a form that changes the base's material") {
    Project project("prop_generate_variant_material");
    project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "brief": "an oak crate", "variants": ["red"], "export": ["recipe"]})");
    const json::Value recipe = project.file("props/crate.model.json");
    CHECK(recipe.find("materials")->find("body")->is_string());
    const json::Value* form = recipe.find("variants")->find("red")->find("materials")->find("body");
    REQUIRE(form != nullptr);
    CHECK(form->find("albedo_color") != nullptr);
    CHECK(form->find("roughness") != nullptr);
    CHECK(form->find("metallic") != nullptr);
    CHECK(form->find("format") == nullptr);
    const scene3d::Model red = load_in(project, "props/crate.model.json::red");
    const scene3d::Model base = load_in(project, "props/crate.model.json");
    const auto albedo = [](const scene3d::Model& model, std::string_view name) {
        for (const scene3d::ModelMaterial& material : model.materials) {
            if (material.name == name) {
                return material.standard.albedo_color;
            }
        }
        FAIL("no material " << name);
        return slash::Vec4{};
    };
    CHECK(albedo(red, "body").x > albedo(red, "body").y * 2);
    CHECK(albedo(red, "body").x > albedo(base, "body").x);
}

TEST_CASE("prop.generate: recipe rebuilds a painted prop whose variant merges a slot") {
    Project project("prop_generate_repaint_merged");
    json::Value made = project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "brief": "a weathered oak crate with iron bands", "variants": ["iron"],
        "export": ["recipe", "glb", "prefab"]})");
    REQUIRE(made["painted"].as_bool());
    CHECK(load_in(project, "props/crate.model.json").materials.size() == 2);
    CHECK(load_in(project, "props/crate.model.json::iron").materials.size() == 1);
    std::map<std::string, std::string> files;
    for (const std::string& path : paths_of(made)) {
        files[path] = *project.text(path);
    }
    json::Value again = project.ok("prop.generate", R"({"recipe": "props/crate.model.json",
        "export": ["recipe", "glb", "prefab"]})");
    CHECK(hashes_of(again) == hashes_of(made));
    for (const auto& [path, bytes] : files) {
        CHECK_MESSAGE(project.text(path) == bytes, path);
    }
}

TEST_CASE("prop.generate: a painted variant is painted from its own materials") {
    Project project("prop_generate_variant_paint");
    project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "brief": "a weathered oak crate with iron bands", "variants": ["iron"],
        "export": ["recipe", "glb", "prefab"]})");
    const Tones base = tones_of(project, "props/crate_albedo.png");
    const Tones iron = tones_of(project, "props/crate.iron_albedo.png");
    CHECK(base.greyish > 0.1);
    CHECK(base.greyish < 0.6);
    CHECK(iron.greyish > 0.6);
    CHECK(iron.greyish > base.greyish + 0.2);
    const double apart = std::hypot(iron.mean[0] - base.mean[0], iron.mean[1] - base.mean[1],
                                    iron.mean[2] - base.mean[2]);
    CAPTURE(apart);
    CHECK(apart > 3.0);
    CHECK(project.text("props/crate.iron.paint.json") == std::nullopt);
    CHECK(project.file("props/crate.paint.json")["layers"].as_array().back()["name"].as_string() ==
          "weather");
}

TEST_CASE("prop.generate: a variant that merges slots leaves the base's bands their colour") {
    Project project("prop_generate_variant_bands");
    project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "brief": "a weathered oak crate with iron bands", "variants": ["iron"],
        "export": ["recipe", "glb"]})");
    const Tones with_variant = tones_of(project, "props/crate_albedo.png");
    Project alone("prop_generate_variant_bands_alone");
    alone.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "brief": "a weathered oak crate with iron bands", "export": ["recipe", "glb"]})");
    const Tones without = tones_of(alone, "props/crate_albedo.png");
    CHECK(with_variant.greyish == doctest::Approx(without.greyish));
    CHECK(with_variant.mean[0] == doctest::Approx(without.mean[0]));
    CHECK(project.text("props/crate.paint.json") == alone.text("props/crate.paint.json"));
}

TEST_CASE("prop.generate: recipe reports a bad tuned paint file at /recipe, naming it") {
    Project project("prop_generate_bad_paint");
    project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "brief": "a rusty oak crate", "export": ["recipe", "glb"]})");
    json::Value stack = project.file("props/crate.paint.json");
    json::Value layer;
    layer["name"] = "ghost";
    layer["fill"]["albedo"] = json::Array{1, 0, 0};
    layer["mask"]["material"] = "ghost";
    stack["layers"].as_array().insert(stack["layers"].as_array().begin() + 1, std::move(layer));
    REQUIRE(
        slash::platform::write_file(project.root + "/props/crate.paint.json", json::write(stack))
            .ok());
    command::Reply failed =
        project.call("prop.generate", R"({"recipe": "props/crate.model.json"})");
    REQUIRE_FALSE(failed.ok);
    CHECK(failed.data["path"].as_string() == "/recipe");
    CHECK(failed.message.find("props/crate.paint.json") != std::string::npos);
    CHECK(failed.message.find("ghost") != std::string::npos);
}

TEST_CASE("prop.generate: a broken form in a recipe is reported at /recipe") {
    Project project("prop_generate_bad_form");
    project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "variants": ["small"], "export": ["recipe"]})");
    json::Value recipe = project.file("props/crate.model.json");
    recipe["variants"]["small"]["parameters"]["widht"] = 1;
    REQUIRE(
        slash::platform::write_file(project.root + "/props/crate.model.json", json::write(recipe))
            .ok());
    command::Reply failed = project.call(
        "prop.generate", R"({"recipe": "props/crate.model.json", "export": ["recipe"]})");
    REQUIRE_FALSE(failed.ok);
    CHECK(failed.data["path"].as_string() == "/recipe");
    CHECK(failed.message.find("did you mean \"width\"") != std::string::npos);
}

TEST_CASE("prop.generate: a painted prop's prefab makes a static body from the .glb's collision") {
    Project project("prop_generate_painted_prefab");
    project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "brief": "a dusty crate", "export": ["recipe", "glb", "prefab"]})");
    const scene3d::Model glb = load_in(project, "props/crate.glb");
    CHECK_FALSE(glb.collision.empty());
    project.ok("entity.create", R"({"id": "box", "extends": "props/crate.prefab.json"})");
    project.ok("step", R"({"ticks": 2})");
    json::Value hit = project.ok("physics.raycast", R"({"from": [0, 5, 0], "to": [0, -5, 0]})");
    REQUIRE(hit.find("hit") != nullptr);
    CHECK(hit["hit"]["id"].as_string() == "box");
}

TEST_CASE("prop.generate: saved kinds from counted kinds have whole ranges and keep count words") {
    Project project("prop_generate_saved_counted_kinds");
    project.ok("prop.generate",
               R"({"name": "Shelf", "kind": "shelf", "brief": "three shelves", "seed": 1,
                   "save_kind": "my_shelf", "export": ["recipe"]})");
    json::Value shelf = project.file("props/kinds/my_shelf.model.json");
    REQUIRE_MESSAGE(scene3d::parse_prop_kind("my_shelf", shelf).ok(),
                    "my_shelf should parse as a kind");
    json::Value& shelves = shelf["prop"]["ranges"]["shelves"];
    REQUIRE(shelves.is_array());
    REQUIRE(shelves.as_array().size() == 2);
    REQUIRE(shelves.as_array()[0].is_int());
    REQUIRE(shelves.as_array()[1].is_int());
    CHECK(shelves.as_array()[0].as_int() == 2);
    CHECK(shelves.as_array()[1].as_int() == 4);
    REQUIRE(shelf["prop"].find("words") != nullptr);
    CHECK(shelf["prop"]["words"].find("shelves") != nullptr);
    for (const int seed : {1, 2, 3}) {
        const command::Reply built =
            project.call("prop.generate", R"({"name": "Shelf Out", "kind": "my_shelf", "seed": )" +
                                              std::to_string(seed) + R"(, "export": ["recipe"]})");
        CHECK_MESSAGE(built.ok, built.message);
    }
    command::Reply counted_shelf =
        project.call("prop.generate", R"({"name": "Shelf Five", "kind": "my_shelf", "seed": 1,
            "brief": "five shelves", "export": ["recipe"]})");
    REQUIRE_MESSAGE(counted_shelf.ok, counted_shelf.message);
    CHECK(counted_shelf.value["understood"].as_array().size() == 1);
    CHECK(counted_shelf.value["understood"].as_array()[0].as_string() == "five shelves");

    project.ok("prop.generate", R"({"name": "One Shelf", "kind": "shelf", "brief": "1 shelves",
        "seed": 1, "save_kind": "one_shelf", "export": ["recipe"]})");
    json::Value one_shelf = project.file("props/kinds/one_shelf.model.json");
    CHECK(one_shelf["prop"]["ranges"]["shelves"].as_array()[0].as_int() == 1);
    CHECK(one_shelf["prop"]["ranges"]["shelves"].as_array()[1].as_int() == 1);

    project.ok("prop.generate",
               R"({"name": "Fence", "kind": "fence_segment", "brief": "13 pickets", "seed": 1,
                   "save_kind": "my_fence", "export": ["recipe"]})");
    json::Value fence = project.file("props/kinds/my_fence.model.json");
    json::Value& pickets = fence["prop"]["ranges"]["pickets"];
    REQUIRE(pickets.is_array());
    REQUIRE(pickets.as_array().size() == 2);
    REQUIRE(pickets.as_array()[0].is_int());
    REQUIRE(pickets.as_array()[1].is_int());
    CHECK(pickets.as_array()[0].as_int() == 10);
    CHECK(pickets.as_array()[1].as_int() == 16);
    REQUIRE(fence["prop"].find("words") != nullptr);
    CHECK(fence["prop"]["words"].find("pickets") != nullptr);
    for (const int seed : {1, 2, 3}) {
        const command::Reply built =
            project.call("prop.generate", R"({"name": "Fence Out", "kind": "my_fence", "seed": )" +
                                              std::to_string(seed) + R"(, "export": ["recipe"]})");
        CHECK_MESSAGE(built.ok, built.message);
    }
    command::Reply counted_fence =
        project.call("prop.generate", R"({"name": "Fence Twelve", "kind": "my_fence", "seed": 1,
            "brief": "twelve pickets", "export": ["recipe"]})");
    REQUIRE_MESSAGE(counted_fence.ok, counted_fence.message);
    CHECK(counted_fence.value["understood"].as_array()[0].as_string() == "twelve pickets");

    project.ok("prop.generate",
               R"({"name": "Wide Fence", "kind": "fence_segment", "brief": "15 pickets", "seed": 1,
                   "save_kind": "wide_fence", "export": ["recipe"]})");
    json::Value wide_fence = project.file("props/kinds/wide_fence.model.json");
    CHECK(wide_fence["prop"]["ranges"]["pickets"].as_array()[0].as_int() == 11);
    CHECK(wide_fence["prop"]["ranges"]["pickets"].as_array()[1].as_int() == 16);
    json::Value& width = shelf["prop"]["ranges"]["width"];
    CHECK_FALSE(width.as_array()[0].is_int());
    CHECK_FALSE(width.as_array()[1].is_int());
}

TEST_CASE("prop.generate: recipe mode keeps existing material files and remakes missing ones") {
    Project project("prop_generate_recipe_keeps_materials");
    project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "export": ["recipe", "glb"]})");
    const std::string original_trim = *project.text("props/crate_trim.standard_material.json");
    const std::string original_glb = *project.text("props/crate.glb");

    json::Value body = project.file("props/crate_body.standard_material.json");
    body["albedo_color"] = json::Array{0.1, 0.8, 0.2, 1.0};
    body["roughness"] = 0.15;
    const std::string edited_body = json::write(body);
    REQUIRE(slash::platform::write_file(project.root + "/props/crate_body.standard_material.json",
                                        edited_body)
                .ok());

    project.ok("prop.generate",
               R"({"recipe": "props/crate.model.json", "export": ["recipe", "glb"]})");
    CHECK(*project.text("props/crate_body.standard_material.json") == edited_body);
    CHECK(*project.text("props/crate.glb") != original_glb);

    REQUIRE(std::filesystem::remove(project.root + "/props/crate_trim.standard_material.json"));
    project.ok("prop.generate",
               R"({"recipe": "props/crate.model.json", "export": ["recipe", "glb"]})");
    CHECK(*project.text("props/crate_body.standard_material.json") == edited_body);
    CHECK(*project.text("props/crate_trim.standard_material.json") == original_trim);
}

TEST_CASE("prop.generate: variants are held to the base triangle budget") {
    Project project("prop_generate_variant_budget");
    json::Value base =
        project.ok("prop.generate", R"({"name": "Base", "kind": "shelf", "brief": "1 shelves",
            "seed": 1, "export": ["recipe"]})");
    const std::int64_t base_tris = base["triangles"].as_int();
    const std::string budget = R"({"format": 1, "entries": {"budget/props": {"name": "Props",
        "triangles": )" + std::to_string(base_tris) +
                               R"(, "links": ["props"]}}})";
    std::filesystem::create_directories(project.root + "/storyboard");
    REQUIRE(slash::platform::write_file(project.root + "/storyboard/style.json", budget).ok());
    command::Reply failed = project.call(
        "prop.generate", R"({"name": "Shelf", "kind": "shelf", "brief": "1 shelves", "seed": 1,
            "variants": ["six shelves"], "export": ["recipe"]})");
    REQUIRE_FALSE(failed.ok);
    CHECK(failed.data["path"].as_string() == "/variants/0");
    CHECK(failed.message.find("six shelves") != std::string::npos);
    CHECK(failed.message.find("budget/props") != std::string::npos);
    CHECK(project.text("props/shelf.model.json") == std::nullopt);
}

TEST_CASE("prop.generate: recipe mode fails at /recipe for a missing or broken prop.kind") {
    Project project("prop_generate_recipe_bad_kind");
    project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "export": ["recipe"]})");
    json::Value recipe = project.file("props/crate.model.json");
    recipe["prop"]["kind"] = "no_such_kind";
    REQUIRE(
        slash::platform::write_file(project.root + "/props/crate.model.json", json::write(recipe))
            .ok());
    command::Reply missing = project.call(
        "prop.generate", R"({"recipe": "props/crate.model.json", "export": ["recipe"]})");
    REQUIRE_FALSE(missing.ok);
    CHECK(missing.data["path"].as_string() == "/recipe");
    CHECK(missing.message.find("no_such_kind") != std::string::npos);

    recipe["prop"]["kind"] = "crate";
    REQUIRE(
        slash::platform::write_file(project.root + "/props/crate.model.json", json::write(recipe))
            .ok());
    std::filesystem::create_directories(project.root + "/props/kinds");
    REQUIRE(slash::platform::write_file(project.root + "/props/kinds/crate.model.json", "{not json")
                .ok());
    command::Reply bad_json = project.call(
        "prop.generate", R"({"recipe": "props/crate.model.json", "export": ["recipe"]})");
    REQUIRE_FALSE(bad_json.ok);
    CHECK(bad_json.data["path"].as_string() == "/recipe");
    CHECK(bad_json.message.find("props/kinds/crate.model.json: ") != std::string::npos);

    REQUIRE(slash::platform::write_file(project.root + "/props/kinds/crate.model.json",
                                        R"({"format": 1, "parts": []})")
                .ok());
    command::Reply bad_kind = project.call(
        "prop.generate", R"({"recipe": "props/crate.model.json", "export": ["recipe"]})");
    REQUIRE_FALSE(bad_kind.ok);
    CHECK(bad_kind.data["path"].as_string() == "/recipe");
    CHECK(bad_kind.message.find("props/kinds/crate.model.json: ") != std::string::npos);
}

namespace {

slash::render::Image decoded_png(Project& project, std::string_view path) {
    const std::optional<std::string> bytes = project.text(path);
    REQUIRE_MESSAGE(bytes.has_value(), path);
    auto decoded = slash::render::decode_image(*bytes);
    REQUIRE_MESSAGE(decoded.ok(), path << ": " << decoded.error().message);
    return std::move(decoded).value();
}

std::uint8_t alpha_at(const slash::render::Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t idx = ((static_cast<std::size_t>(y) * image.width) + x) * 4;
    return image.pixels[idx + 3];
}

bool corners_clear(const slash::render::Image& image) {
    if (image.width == 0 || image.height == 0) {
        return false;
    }
    return alpha_at(image, 0, 0) == 0 && alpha_at(image, image.width - 1, 0) == 0 &&
           alpha_at(image, 0, image.height - 1) == 0 &&
           alpha_at(image, image.width - 1, image.height - 1) == 0;
}

std::size_t opaque_pixel_count(const slash::render::Image& image, std::uint8_t threshold = 128) {
    std::size_t count = 0;
    for (std::size_t i = 3; i < image.pixels.size(); i += 4) {
        if (image.pixels[i] >= threshold) {
            ++count;
        }
    }
    return count;
}

std::size_t opaque_color_count(const slash::render::Image& image) {
    std::set<std::array<std::uint8_t, 3>> colors;
    for (std::size_t i = 0; i + 3 < image.pixels.size(); i += 4) {
        if (image.pixels[i + 3] > 0) {
            colors.insert({image.pixels[i], image.pixels[i + 1], image.pixels[i + 2]});
        }
    }
    return colors.size();
}

double polygon_area_of(const json::Array& polygon) {
    double sum = 0.0;
    const std::size_t n = polygon.size();
    for (std::size_t i = 0; i < n; ++i) {
        const json::Array& a = polygon[i].as_array();
        const json::Array& b = polygon[(i + 1) % n].as_array();
        sum += (a[0].as_double() * b[1].as_double()) - (b[0].as_double() * a[1].as_double());
    }
    return 0.5 * std::abs(sum);
}

}

TEST_CASE("prop.generate: four 2D views of a crate differ and have clear corners") {
    Project project("prop_generate_four_views");
    json::Value made = project.ok("prop.generate",
                                  R"({"name": "Crate", "kind": "crate", "seed": 1,
        "export": ["recipe", "sprites"],
        "two_d": {"views": ["side", "top", "three_quarter", "isometric"],
                  "pixels_per_meter": 48}})");
    const std::vector<std::string> paths = paths_of(made);
    const std::array<const char*, 4> view_paths{"props/crate.side.png", "props/crate.top.png",
                                                "props/crate.three_quarter.png",
                                                "props/crate.isometric.png"};
    std::vector<std::string> raw;
    for (const char* path : view_paths) {
        CHECK_MESSAGE(lists(paths, path), path);
        const std::optional<std::string> bytes = project.text(path);
        REQUIRE_MESSAGE(bytes.has_value(), path);
        raw.push_back(*bytes);
        const slash::render::Image image = decoded_png(project, path);
        CHECK_MESSAGE(corners_clear(image), path);
        CHECK_MESSAGE(opaque_pixel_count(image) > 100, path);
    }
    for (std::size_t i = 0; i < raw.size(); ++i) {
        for (std::size_t j = i + 1; j < raw.size(); ++j) {
            CHECK_MESSAGE(raw[i] != raw[j], view_paths[i] << " vs " << view_paths[j]);
        }
    }
}

TEST_CASE("prop.generate: pixel_art limits opaque colors and sets nearest filter") {
    Project project("prop_generate_pixel_art");
    project.ok("prop.generate",
               R"({"name": "Crate", "kind": "crate", "seed": 1,
        "export": ["recipe", "sprites", "prefab_2d"],
        "two_d": {"views": ["side"], "pixels_per_meter": 64,
                  "pixel_art": {"colors": 8, "outline": true}}})");
    const slash::render::Image image = decoded_png(project, "props/crate.side.png");
    CHECK(corners_clear(image));
    const std::size_t colors = opaque_color_count(image);
    CAPTURE(colors);
    CHECK(colors > 0);
    CHECK(colors <= 8);
    json::Value prefab = project.file("props/crate_2d.prefab.json");
    CHECK(prefab["components"]["Sprite2D"]["filter"].as_string() == "nearest");

    Project no_outline("prop_generate_pixel_art_no_outline");
    no_outline.ok("prop.generate",
                  R"({"name": "Crate", "kind": "crate", "seed": 1,
        "export": ["recipe", "sprites"],
        "two_d": {"views": ["side"], "pixels_per_meter": 64,
                  "pixel_art": {"colors": 8, "outline": false}}})");
    const slash::render::Image plain = decoded_png(no_outline, "props/crate.side.png");
    CHECK(opaque_color_count(plain) <= 8);
    CHECK(*no_outline.text("props/crate.side.png") != *project.text("props/crate.side.png"));
}

TEST_CASE("prop.generate: flat shading produces valid output distinct from lit") {
    Project lit("prop_generate_shading_lit");
    lit.ok("prop.generate",
           R"({"name": "Crate", "kind": "crate", "seed": 1,
        "export": ["recipe", "sprites"],
        "two_d": {"views": ["three_quarter"], "pixels_per_meter": 64, "shading": "lit"}})");
    Project flat("prop_generate_shading_flat");
    flat.ok("prop.generate",
            R"({"name": "Crate", "kind": "crate", "seed": 1,
        "export": ["recipe", "sprites"],
        "two_d": {"views": ["three_quarter"], "pixels_per_meter": 64, "shading": "flat"}})");
    const slash::render::Image flat_image = decoded_png(flat, "props/crate.three_quarter.png");
    CHECK(corners_clear(flat_image));
    CHECK(opaque_color_count(flat_image) <= 16);
    CHECK(*flat.text("props/crate.three_quarter.png") !=
          *lit.text("props/crate.three_quarter.png"));
}

TEST_CASE("prop.generate: 2D prefab opens, raycast hits it, and collider matches sprite") {
    Project project("prop_generate_prefab_2d");
    project.ok("prop.generate",
               R"({"name": "Crate", "kind": "crate", "seed": 1,
        "export": ["recipe", "sprites", "prefab_2d"],
        "two_d": {"views": ["side"], "pixels_per_meter": 64}})");
    json::Value prefab = project.file("props/crate_2d.prefab.json");
    json::Value& components = prefab["components"];
    REQUIRE(components.find("Transform2D") != nullptr);
    REQUIRE(components.find("Sprite2D") != nullptr);
    REQUIRE(components.find("StaticBody2D") != nullptr);
    REQUIRE(components.find("PolygonCollider2D") != nullptr);
    CHECK(components["Sprite2D"]["texture"].as_string() == "props/crate.side.png");

    const slash::render::Image image = decoded_png(project, "props/crate.side.png");
    const double width = static_cast<double>(image.width);
    const double height = static_cast<double>(image.height);
    const json::Array& offset = components["Sprite2D"]["offset"].as_array();
    const double x0 = offset[0].as_double() - (width * 0.5);
    const double x1 = offset[0].as_double() + (width * 0.5);
    const double y0 = offset[1].as_double() - (height * 0.5);
    const double y1 = offset[1].as_double() + (height * 0.5);

    const json::Array& polygon = components["PolygonCollider2D"]["polygon"].as_array();
    REQUIRE(polygon.size() >= 3);
    double min_x = polygon[0].as_array()[0].as_double();
    double max_x = min_x;
    double min_y = polygon[0].as_array()[1].as_double();
    double max_y = min_y;
    for (const json::Value& pt : polygon) {
        const double px = pt.as_array()[0].as_double();
        const double py = pt.as_array()[1].as_double();
        CHECK(px >= x0 - 1e-3);
        CHECK(px <= x1 + 1e-3);
        CHECK(py >= y0 - 1e-3);
        CHECK(py <= y1 + 1e-3);
        min_x = std::min(min_x, px);
        max_x = std::max(max_x, px);
        min_y = std::min(min_y, py);
        max_y = std::max(max_y, py);
    }
    CHECK(std::abs(max_y) <= 2.0);
    CHECK(min_y < -20.0);
    CHECK(std::abs(min_x + max_x) <= 2.0);
    CHECK(offset[1].as_double() < 0.0);
    const double area = polygon_area_of(polygon);
    const double opaque = static_cast<double>(opaque_pixel_count(image, 128));
    CAPTURE(area);
    CAPTURE(opaque);
    REQUIRE(opaque > 0.0);
    CHECK(std::abs(area - opaque) / opaque <= 0.05);

    project.ok("entity.create", R"({"id": "crate_2d", "extends": "props/crate_2d.prefab.json"})");
    project.ok("step", R"({"ticks": 2})");
    const double center_x = 0.5 * (x0 + x1);
    json::Value ray;
    ray["from"] = json::Array{center_x, y0 - 20.0};
    ray["to"] = json::Array{center_x, y1 + 20.0};
    command::Reply hit = project.session->call("physics.raycast", ray);
    REQUIRE_MESSAGE(hit.ok, hit.message);
    REQUIRE(hit.value.find("hit") != nullptr);
    REQUIRE_FALSE(hit.value["hit"].is_null());
    CHECK(hit.value["hit"]["id"].as_string() == "crate_2d");
}

TEST_CASE("prop.generate: side and top views of a lantern have different aspect ratios") {
    Project project("prop_generate_lantern_aspects");
    project.ok("prop.generate",
               R"({"name": "Lantern", "kind": "lantern", "seed": 2,
        "export": ["recipe", "sprites"],
        "two_d": {"views": ["side", "top"], "pixels_per_meter": 64}})");
    const slash::render::Image side = decoded_png(project, "props/lantern.side.png");
    const slash::render::Image top = decoded_png(project, "props/lantern.top.png");
    CHECK(corners_clear(side));
    CHECK(corners_clear(top));
    const double side_aspect = static_cast<double>(side.width) / static_cast<double>(side.height);
    const double top_aspect = static_cast<double>(top.width) / static_cast<double>(top.height);
    CAPTURE(side_aspect);
    CAPTURE(top_aspect);
    CHECK(std::abs(side_aspect - top_aspect) > 0.15);
}

TEST_CASE("prop.generate: 2D export validation, all-five default, determinism, and undo") {
    Project project("prop_generate_2d_default");
    command::Reply missing_sprites =
        project.call("prop.generate",
                     R"({"name": "Crate", "kind": "crate", "export": ["recipe", "prefab_2d"]})");
    REQUIRE_FALSE(missing_sprites.ok);
    CHECK(missing_sprites.data["path"].as_string() == "/export");
    CHECK(project.text("props/crate.model.json") == std::nullopt);

    command::Reply dup_views = project.call(
        "prop.generate", R"({"name": "Crate", "kind": "crate", "export": ["recipe", "sprites"],
            "two_d": {"views": ["side", "side"]}})");
    REQUIRE_FALSE(dup_views.ok);
    CHECK(dup_views.data["path"].as_string() == "/two_d/views/1");
    CHECK(project.text("props/crate.model.json") == std::nullopt);

    Project dry("prop_generate_2d_dry_run");
    json::Value dry_result = dry.ok(
        "prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1, "dry_run": true})");
    CHECK(dry_result["dry_run"].as_bool());
    const std::vector<std::string> dry_paths = paths_of(dry_result["result"]);
    CHECK(lists(dry_paths, "props/crate.side.png"));
    CHECK(lists(dry_paths, "props/crate_2d.prefab.json"));
    CHECK(dry.text("props/crate.side.png") == std::nullopt);
    CHECK(dry.text("props/crate_2d.prefab.json") == std::nullopt);

    json::Value made =
        project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1})");
    const std::vector<std::string> paths = paths_of(made);
    for (const char* path : {"props/crate.model.json", "props/crate.glb", "props/crate.prefab.json",
                             "props/crate.side.png", "props/crate_2d.prefab.json"}) {
        CHECK_MESSAGE(lists(paths, path), path);
        CHECK_MESSAGE(project.text(path).has_value(), path);
    }

    Project second("prop_generate_2d_default_second");
    second.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1})");
    CHECK(*second.text("props/crate.side.png") == *project.text("props/crate.side.png"));
    CHECK(*second.text("props/crate_2d.prefab.json") ==
          *project.text("props/crate_2d.prefab.json"));

    project.ok("undo");
    for (const std::string& path : paths) {
        CHECK_MESSAGE(project.text(path) == std::nullopt, path);
    }
}

TEST_CASE("prop.generate: painted prop draws its 2D view from the painted glb") {
    Project project("prop_generate_painted_2d");
    json::Value made = project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
            "brief": "a rusty crate", "export": ["recipe", "glb", "sprites", "prefab_2d"],
            "two_d": {"views": ["side"], "pixels_per_meter": 48}})");
    CHECK(made["painted"].as_bool());
    const slash::render::Image image = decoded_png(project, "props/crate.side.png");
    CHECK(corners_clear(image));
    CHECK(opaque_pixel_count(image) > 100);
    CHECK(project.text("props/crate_2d.prefab.json").has_value());

    Project unpainted("prop_generate_unpainted_2d");
    unpainted.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
            "brief": "a rusty crate", "export": ["recipe", "sprites"],
            "two_d": {"views": ["side"], "pixels_per_meter": 48}})");
    CHECK(*project.text("props/crate.side.png") != *unpainted.text("props/crate.side.png"));
}

TEST_CASE("prop.sheet: crate with variants writes default deterministic sheet") {
    Project first("prop_sheet_variants_first");
    first.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
            "brief": "an oak crate with iron bands",
            "variants": ["broken", "small"],
            "export": ["recipe"]})");
    json::Value reply = first.ok("prop.sheet", R"({"recipe": "props/crate.model.json"})");
    CHECK(reply["sheet"].as_string() == "props/crate.sheet.png");
    CHECK(reply["width"].as_int() == 2048);
    CHECK(reply["height"].as_int() == 1536);

    const json::Array& rows = reply["rows"].as_array();
    REQUIRE(rows.size() == 5);
    CHECK(rows[0].as_string() == "title");
    CHECK(rows[1].as_string() == "turnaround");
    CHECK(rows[2].as_string() == "variants");
    CHECK(rows[3].as_string() == "two_d");
    CHECK(rows[4].as_string() == "palette");

    REQUIRE(reply["palette"].is_array());
    CHECK_FALSE(reply["palette"].as_array().empty());
    for (const json::Value& entry : reply["palette"].as_array()) {
        const json::Value* hex = entry.find("hex");
        const json::Value* in_palette = entry.find("in_palette");
        REQUIRE(hex != nullptr);
        CHECK(hex->is_string());
        CHECK(hex->as_string().starts_with('#'));
        CHECK(hex->as_string().size() == 7);
        REQUIRE(in_palette != nullptr);
        CHECK(in_palette->is_bool());
        CHECK(in_palette->as_bool());
    }

    const std::vector<std::string> files = paths_of(reply);
    REQUIRE(files.size() == 1);
    CHECK(files[0] == "props/crate.sheet.png");
    REQUIRE(first.text("props/crate.sheet.png").has_value());

    const slash::render::Image sheet = decoded_png(first, "props/crate.sheet.png");
    CHECK(sheet.width == 2048);
    CHECK(sheet.height == 1536);

    Project second("prop_sheet_variants_second");
    second.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
            "brief": "an oak crate with iron bands",
            "variants": ["broken", "small"],
            "export": ["recipe"]})");
    second.ok("prop.sheet", R"({"recipe": "props/crate.model.json"})");
    CHECK(*second.text("props/crate.sheet.png") == *first.text("props/crate.sheet.png"));
}

TEST_CASE("prop.sheet: recipe without variants leaves variants row out") {
    Project project("prop_sheet_no_variants");
    project.ok("prop.generate", R"({"name": "Lantern", "kind": "lantern", "seed": 2,
            "export": ["recipe"]})");
    json::Value reply =
        project.ok("prop.sheet", R"({"recipe": "props/lantern.model.json", "size": [640, 480]})");
    CHECK(reply["sheet"].as_string() == "props/lantern.sheet.png");
    CHECK(reply["width"].as_int() == 640);
    CHECK(reply["height"].as_int() == 480);

    const json::Array& rows = reply["rows"].as_array();
    REQUIRE(rows.size() == 4);
    CHECK(rows[0].as_string() == "title");
    CHECK(rows[1].as_string() == "turnaround");
    CHECK(rows[2].as_string() == "two_d");
    CHECK(rows[3].as_string() == "palette");
    for (const json::Value& row : rows) {
        CHECK(row.as_string() != "variants");
    }

    const slash::render::Image sheet = decoded_png(project, "props/lantern.sheet.png");
    CHECK(sheet.width == 640);
    CHECK(sheet.height == 480);
    std::size_t non_bg = 0;
    const std::uint8_t bg_r = sheet.pixels[0];
    const std::uint8_t bg_g = sheet.pixels[1];
    const std::uint8_t bg_b = sheet.pixels[2];
    for (std::size_t i = 0; i + 3 < sheet.pixels.size(); i += 4) {
        if (sheet.pixels[i] != bg_r || sheet.pixels[i + 1] != bg_g || sheet.pixels[i + 2] != bg_b) {
            ++non_bg;
        }
    }
    CHECK(non_bg > 500);
}

TEST_CASE("prop.sheet: custom size, views subset, dry run, undo, and custom name/out") {
    Project project("prop_sheet_options");
    project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
            "export": ["recipe"]})");

    json::Value dry = project.ok("prop.sheet", R"({"recipe": "props/crate.model.json",
            "name": "Heavy Crate", "out": "sheets",
            "views": ["title", "two_d"], "size": [1024, 768], "dry_run": true})");
    CHECK(dry["dry_run"].as_bool());
    const std::vector<std::string> dry_files = paths_of(dry["result"]);
    REQUIRE(dry_files.size() == 1);
    CHECK(dry_files[0] == "sheets/heavy_crate.sheet.png");
    CHECK(project.text("sheets/heavy_crate.sheet.png") == std::nullopt);

    json::Value made = project.ok("prop.sheet", R"({"recipe": "props/crate.model.json",
            "name": "Heavy Crate", "out": "sheets",
            "views": ["title", "two_d"], "size": [1024, 768]})");
    CHECK(made["sheet"].as_string() == "sheets/heavy_crate.sheet.png");
    CHECK(made["width"].as_int() == 1024);
    CHECK(made["height"].as_int() == 768);
    const json::Array& rows = made["rows"].as_array();
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].as_string() == "title");
    CHECK(rows[1].as_string() == "two_d");
    REQUIRE(project.text("sheets/heavy_crate.sheet.png").has_value());
    const slash::render::Image sheet = decoded_png(project, "sheets/heavy_crate.sheet.png");
    CHECK(sheet.width == 1024);
    CHECK(sheet.height == 768);

    project.ok("undo");
    CHECK(project.text("sheets/heavy_crate.sheet.png") == std::nullopt);
}

TEST_CASE("prop.sheet: rejects invalid recipe and duplicate views") {
    Project project("prop_sheet_errors");
    command::Reply missing =
        project.call("prop.sheet", R"({"recipe": "props/missing.model.json"})");
    REQUIRE_FALSE(missing.ok);
    CHECK(missing.data["path"].as_string() == "/recipe");

    command::Reply wrong_ext = project.call("prop.sheet", R"({"recipe": "props/crate.glb"})");
    REQUIRE_FALSE(wrong_ext.ok);
    CHECK(wrong_ext.data["path"].as_string() == "/recipe");

    project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
            "export": ["recipe"]})");
    command::Reply dup = project.call("prop.sheet", R"({"recipe": "props/crate.model.json",
            "views": ["title", "title"], "size": [640, 480]})");
    REQUIRE_FALSE(dup.ok);
    CHECK(dup.data["path"].as_string() == "/views/1");
    CHECK(project.text("props/crate.sheet.png") == std::nullopt);

    command::Reply bad_name = project.call("prop.sheet", R"({"recipe": "props/crate.model.json",
            "name": "!!!", "views": ["title"], "size": [640, 480]})");
    REQUIRE_FALSE(bad_name.ok);
    CHECK(bad_name.data["path"].as_string() == "/name");
    CHECK(project.text("props/character.sheet.png") == std::nullopt);
}

TEST_CASE("prop.sheet: flags material colors outside covering storyboard palette") {
    const std::string covering = R"({"format": 1, "entries": {"palette/props": {"name": "Props",
        "colors": {"blue": "#0000ff"}, "links": ["props"]}}})";
    Project project("prop_sheet_palette_check", {{"storyboard/style.json", covering}});
    project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
            "export": ["recipe"]})");
    json::Value reply = project.ok("prop.sheet", R"({"recipe": "props/crate.model.json",
            "views": ["palette"], "size": [512, 256]})");
    REQUIRE(reply["palette"].is_array());
    REQUIRE_FALSE(reply["palette"].as_array().empty());
    bool found_outside = false;
    for (const json::Value& entry : reply["palette"].as_array()) {
        const json::Value* in_palette = entry.find("in_palette");
        REQUIRE(in_palette != nullptr);
        if (!in_palette->as_bool()) {
            found_outside = true;
        }
    }
    CHECK(found_outside);

    const std::string two_palettes = R"({"format": 1, "entries": {
        "palette/wood": {"name": "Wood", "colors": {"oak": "#603c20"}, "links": ["props"]},
        "palette/metal": {"name": "Metal", "colors": {"iron": "#505056"}, "links": ["props"]}
    }})";
    Project both("prop_sheet_two_palettes", {{"storyboard/style.json", two_palettes}});
    both.ok("prop.generate", R"({"name": "Crate", "kind": "crate",
            "brief": "an oak crate with iron bands", "seed": 1, "export": ["recipe"]})");
    json::Value combined = both.ok("prop.sheet", R"({"recipe": "props/crate.model.json",
            "views": ["palette"], "size": [512, 256]})");
    REQUIRE(combined["palette"].is_array());
    REQUIRE(combined["palette"].as_array().size() >= 2);
    for (const json::Value& entry : combined["palette"].as_array()) {
        const json::Value* in_palette = entry.find("in_palette");
        REQUIRE(in_palette != nullptr);
        CHECK(in_palette->as_bool());
    }
}

TEST_CASE("prop.generate: 2D prefab handles long and dotted prop stems") {
    Project project("prop_generate_long_dotted_2d");
    const std::string long_name(70, 'a');
    json::Value long_params;
    long_params["name"] = long_name;
    long_params["kind"] = "crate";
    long_params["seed"] = 1;
    long_params["export"] = json::Array{"recipe", "sprites", "prefab_2d"};
    project.ok("prop.generate", json::write(long_params));
    CHECK(project.text("props/" + long_name + "_2d.prefab.json").has_value());

    const std::string dotted_recipe = R"({"format": 1,
        "materials": {"wood": {"albedo_color": [0.5, 0.35, 0.2, 1.0]}},
        "parts": [{"name": "box", "shape": "box", "size": [0.8, 0.8, 0.8],
                   "position": [0, 0.4, 0], "material": "wood"}]})";
    Project dotted("prop_generate_dotted_2d", {{"props/crate.v2.model.json", dotted_recipe}});
    dotted.ok("prop.generate", R"({"recipe": "props/crate.v2.model.json",
            "export": ["recipe", "sprites", "prefab_2d"]})");
    CHECK(dotted.text("props/crate.v2_2d.prefab.json").has_value());
}
