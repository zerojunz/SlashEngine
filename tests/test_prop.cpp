#include "../engine/scene3d/src/prop_kinds.hpp"

#include "slash/core/json.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/prop.hpp"
#include "slash/scene3d/recipe.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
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

// A recipe's model as load_model builds it: the collision hints applied.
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

} // namespace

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
        // It stands on the ground and has the two places every kind has.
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
    // "iron" is part of the kind's phrase, not a material: the oak is the body's.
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
    // Past the range, it is the range's end; with no number, the word sets nothing.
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
    // A material word applies to the slot named right after it.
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
    // A rock has a radius and a height but no width or depth.
    const scene3d::PropWish wish = scene3d::read_prop_brief("a wide rock", rock);
    CHECK(wish.understood.empty());
    CHECK(wish.ignored == std::vector<std::string>{"wide"});
    const scene3d::PropKind& lamp = kind_named("lamp_post");
    const scene3d::PropWish posts = scene3d::read_prop_brief("lamp posts", lamp);
    CHECK(posts.understood.empty());
    CHECK(posts.ignored.empty());
    // A fence has a length rather than a depth, so "long" is along it.
    const scene3d::PropWish fence =
        scene3d::read_prop_brief("long fence segment", kind_named("fence_segment"));
    CHECK(fence.leans.at("length") == doctest::Approx(1.0F));
    // The kind's own phrase wins over the shared "round" (a table has no radius).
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
    // A lean sits at the top of its range, and the bands are in.
    CHECK(recipe.find("parameters")->find("height")->as_double() == doctest::Approx(1.1));
    const auto& parts = recipe.find("parts")->as_array();
    CHECK(std::ranges::any_of(
        parts, [](const json::Value& part) { return part.find("name")->as_string() == "bands"; }));
    // The written recipe builds and is canonical for scene format.
    CHECK(scene3d::validate_model_recipe(recipe).empty());
    const json::Value again = parse(json::write(recipe));
    CHECK(json::write(again) == json::write(recipe));
    // The other parameters are drawn in their ranges, to a thousandth.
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
        auto kind = scene3d::parse_prop_kind("chest", recipe);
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
              recipe["prop"].as_object().erase("slots");
          }).starts_with("/prop/slots:"));
    CHECK(refused([](json::Value& recipe) {
              recipe.as_object().erase("checks");
          }).starts_with("/checks/max_triangles:"));
    CHECK(refused([](json::Value& recipe) {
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
    auto removed = scene3d::make_prop_recipe(crate, wish, 1);
    REQUIRE_FALSE(removed.ok());
    CHECK(
        removed.error().message.starts_with("/parts: the recipe has no top-level part \"handle\""));
    scene3d::PropWish adds;
    adds.add = {"bandz"};
    auto added = scene3d::make_prop_recipe(crate, adds, 1);
    REQUIRE_FALSE(added.ok());
    CHECK(
        added.error().message.starts_with("/prop/extras/bandz: the recipe has no extra \"bandz\""));
}

TEST_CASE("a recipe with a prop block loads, and its schema documents the block") {
    // Building ignores the block, so a kind's recipe is a model as it is.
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
    // A stray field of the block is an error, at its path.
    json::Value stray = barrel.recipe;
    stray["prop"]["colour"] = "red";
    const auto errors = scene3d::validate_model_recipe(stray);
    REQUIRE_FALSE(errors.empty());
    CHECK(errors.front().path.starts_with("/prop"));
}
