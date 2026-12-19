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
              // "no lid" names the collision part too, so it goes with it.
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

namespace {

// How far a collision may fall short of what is drawn on an axis: 2 cm, which is the bevels and
// the small overhangs (a crate's bands stand 1.5 cm out), or 5% of the drawn size on that axis,
// whichever is larger.
double margin_for(double drawn_size) {
    return std::max(0.02, 0.05 * drawn_size);
}

// Checks that the collision of the model a recipe loads as spans what it draws, and reaches no
// further than that by more than the margin.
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
        // And it is not solid where nothing is drawn: no more than the same margin beyond it.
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

} // namespace

TEST_CASE("every kind's collision spans what it draws, whatever words and seed made it") {
    for (const scene3d::PropKind& kind : scene3d::builtin_prop_kinds()) {
        CAPTURE(kind.name);
        check_collision_fits(kind.recipe);
        const std::vector<std::string> words = words_of_kind(kind);
        std::vector<std::string> briefs = words;
        // Two words together, and all of them.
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

// The names of a kind's ranged parameters.
std::vector<std::string> ranged_parameters(const scene3d::PropKind& kind) {
    std::vector<std::string> names;
    for (const auto& entry : kind.recipe.find("prop")->find("ranges")->as_object()) {
        names.push_back(entry.first);
    }
    return names;
}

} // namespace

TEST_CASE(
    "every kind's collision fits and builds with its parameters at the ends of their ranges") {
    // Each brief is the bare kind or one word alone. A kind with at most 6 ranged parameters is
    // built at every corner of its ranges (a lean of 0 or 1 for each); a kind with more, with each
    // parameter at each end and the rest at their defaults, and 32 seeded draws.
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
    // Open, the chest's collision is no taller than what is left of it.
    const auto [closed_top, closed_drawn] = collision_top("chest", "");
    const auto [open_top, open_drawn] = collision_top("chest", "no lid");
    CHECK(closed_top == doctest::Approx(static_cast<double>(closed_drawn)).epsilon(0.05));
    CHECK(open_top < closed_top);
    CHECK(open_top == doctest::Approx(static_cast<double>(open_drawn)).epsilon(0.05));
    // The point "top" stays where the closed shape's top is.
    auto open = scene3d::make_prop_recipe(
        kind_named("chest"), scene3d::read_prop_brief("no lid", kind_named("chest")), 1);
    REQUIRE(open.ok());
    CHECK(
        std::ranges::any_of(open.value().find("points")->as_array(), [](const json::Value& point) {
            return point.find("name")->as_string() == "top";
        }));
}

TEST_CASE("a combined brief keeps one collision or several that cover the drawing") {
    // A kind with every one of its words still has at least one collision part, and the model
    // loads with collision (how well it fits is the test above's).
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
        // Every kind is centred; one that is meant to sit off-centre would be named here.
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
    // "height": 1 over [0.6, 1.4] is a real number in its range, not 0 or 1.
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
    // "shelves": 3 over [1, 6] is whole, in its range, and all of the range comes up.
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
    // A count held at a fractional end stays inside it: 3 would be above 2.5.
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
    // The reader holds the count in its range too.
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

// A material's metallic, which is left out when it is 0.
double metallic_of(const json::Value& doc) {
    const json::Value* value = doc.find("metallic");
    return value == nullptr ? 0.0 : value->as_double();
}

Color albedo_of(const json::Value& doc) {
    return {static_cast<float>(channel(doc, 0)), static_cast<float>(channel(doc, 1)),
            static_cast<float>(channel(doc, 2)), 1.0F};
}

} // namespace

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
    // A thousandth is the finest it writes.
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
    // A base layer for each slot, in the map's order, the first covering everything.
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
        // The builder keeps one material for slots of equal values (a table's legs and top), under
        // the first one's name, so a model may name fewer slots than its kind has, never others.
        CHECK_MESSAGE(!mesh.material_names.empty(), kind.name);
        for (const std::string& name : mesh.material_names) {
            CHECK_MESSAGE((name == "default" || prop.find("slots")->find(name) != nullptr),
                          kind.name << " names the material " << name << ", which is no slot");
        }
    }
    // A word that adds a part of the other slot brings that slot's name too.
    const scene3d::PropKind& crate = kind_named("crate");
    const auto banded = scene3d::make_prop_recipe(
        crate, scene3d::read_prop_brief("a crate with iron bands", crate), 1);
    REQUIRE(banded.ok());
    const scene3d::MeshMapMesh mesh = scene3d::mesh_map_mesh(load(banded.value()));
    CHECK(contains(mesh.material_names, "body"));
    CHECK(contains(mesh.material_names, "trim"));
}

// ---- prop.generate ----

namespace {

namespace command = slash::command;
namespace world = slash::world;

// A project folder with a session over it, as the commands see one.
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

    // A file's text, or nothing when there is none.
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

// The paths a reply lists, in order.
std::vector<std::string> paths_of(json::Value& reply) {
    std::vector<std::string> out;
    for (json::Value& file : reply["files"].as_array()) {
        out.push_back(file["path"].as_string());
    }
    return out;
}

// Each listed file's hash.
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

} // namespace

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
    // The recipe names its material files and the brief it was read from.
    json::Value recipe = project.file("props/crate.model.json");
    CHECK(recipe["materials"]["body"].as_string() == "props/crate_body.standard_material.json");
    CHECK(recipe["prop"]["kind"].as_string() == "crate");
    CHECK(recipe["prop"]["seed"].as_int() == 1);
    CHECK(recipe["prop"]["brief"].as_string() == "a tall weathered oak crate with iron bands");
    // The oak the brief asks for, in the primary slot.
    json::Value body = project.file("props/crate_body.standard_material.json");
    CHECK(body["albedo_color"].as_array().size() == 4);
    // It loads as a model, its materials read from the files.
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

    // One undo removes every file; the same call again makes the same bytes.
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

    // A collision box fits the built parts, and the model collides.
    json::Value recipe = project.file("props/barrow.model.json");
    json::Value& parts = recipe["parts"];
    REQUIRE(parts.as_array().size() == 4);
    json::Value& collision = parts.as_array().back();
    CHECK(collision["name"].as_string() == "collision-convcolonly");
    CHECK(collision["shape"].as_string() == "box");
    json::Array& size = reply.value["size"].as_array();
    CHECK(collision["size"].as_array()[0].as_double() == doctest::Approx(size[0].as_double()));
    CHECK(collision["size"].as_array()[1].as_double() == doctest::Approx(size[1].as_double()));
    // The material files are the given materials, read as files.
    json::Value tray = project.file("props/barrow_tray.standard_material.json");
    CHECK(tray["format"].as_int() == 1);
    CHECK(tray["albedo_color"].as_array()[2].as_double() == doctest::Approx(0.6));
    CHECK(recipe["materials"]["tray"].as_string() == "props/barrow_tray.standard_material.json");
    CHECK(recipe.find("prop") == nullptr);

    // The saved kind parses, and a later call finds it.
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
    // The material files are gone; the recipe stays and makes them again.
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
    // The matching name and folder are fine.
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
    // The first slot by name (frame) is the primary one: red, painted in it.
    json::Value frame = project.file("props/barrow_frame.standard_material.json");
    json::Value red = scene3d::prop_material("red", {}, 0);
    CHECK(frame["albedo_color"].as_array()[0].as_double() ==
          doctest::Approx(red["albedo_color"].as_array()[0].as_double()));
    // The other slot is as given.
    json::Value tray = project.file("props/barrow_tray.standard_material.json");
    CHECK(tray["albedo_color"].as_array()[2].as_double() == doctest::Approx(0.6));
    json::Value recipe = project.file("props/barrow.model.json");
    CHECK(recipe["prop"]["brief"].as_string() == "a red barrow, tall");
    bool tall_ignored = false;
    for (json::Value& word : made["ignored"].as_array()) {
        tall_ignored = tall_ignored || word.as_string() == "tall";
    }
    CHECK(tall_ignored);
    // Read back, the files are the same.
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
    // A word the brief used comes along.
    CHECK(saved["prop"]["words"].find("iron bands") != nullptr);
    CHECK(saved["prop"]["extras"].find("bands") != nullptr);
    // The saved kind makes crates in the narrowed ranges.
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

    // Override a named non-primary slot; the other keeps its saved material.
    json::Value overridden =
        project.ok("prop.generate", R"({"name": "Iron Barrow", "kind": "wheelbarrow", "seed": 2,
            "brief": "an iron tray", "export": ["recipe"]})");
    CHECK(overridden["understood"] == parse(R"(["iron tray"])"));
    CHECK(project.text("props/iron_barrow_tray.standard_material.json") ==
          json::write(scene3d::prop_material("iron", {}, 2)));
    CHECK(project.text("props/iron_barrow_frame.standard_material.json") == frame);

    // Override the primary slot ("frame", first by name); the other keeps its saved material.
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
    // Five parts of a thousand copies: the recipe's own error is at the part that crosses 4096
    // (/parts/4), and the command points it at /parts as it does the one for 4097 parts.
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
    // The kind's range rounds to 0.001 either way of 0.0001, so it is [0, 0] and misses the value.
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

// ---- prop.generate: variants, painted .glb files and the prefab ----

namespace {

// A model file of the project, or a recipe's form ("props/crate.model.json::small"), built as the
// project's files say.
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

// The total area the model's triangles take in texture space: more than 1 where charts overlap,
// as the box faces of a recipe do (each is a whole 0..1 square).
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

// How an albedo texture looks: its mean colour and the share of texels with nearly equal red,
// green and blue (iron, where wood is brown).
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

// How many texels of a 512 by 512 atlas are covered by two triangles of the model: charts that
// overlap. Texel centres on a shared edge count for neither.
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

} // namespace

TEST_CASE("prop.generate: variants are forms of the recipe, and the unpainted files follow") {
    Project project("prop_generate_variants");
    json::Value made = project.ok("prop.generate",
                                  R"({"name": "Crate", "kind": "crate", "seed": 1,
        "brief": "a crate", "variants": ["broken", "small"]})");
    CHECK_FALSE(made["painted"].as_bool());
    const std::vector<std::string> paths = paths_of(made);
    CHECK(lists(paths, "props/crate.model.json"));
    CHECK(lists(paths, "props/crate.glb"));
    CHECK(lists(paths, "props/crate.prefab.json"));
    // Unpainted: no texture, no paint stack, no .glb of a variant.
    for (const std::string& path : paths) {
        CHECK_MESSAGE(!path.ends_with(".png"), path);
    }
    CHECK_FALSE(lists(paths, "props/crate.paint.json"));
    CHECK_FALSE(lists(paths, "props/crate.small.glb"));

    // Each variant is a form of the recipe, listed in the order given.
    const json::Value recipe = project.file("props/crate.model.json");
    CHECK(recipe.find("variants")->find("broken") != nullptr);
    CHECK(recipe.find("variants")->find("small") != nullptr);
    const json::Array& listed = made["variants"].as_array();
    REQUIRE(listed.size() == 2);
    CHECK(listed[0].find("name")->as_string() == "broken");
    CHECK(listed[1].find("name")->as_string() == "small");
    CHECK(contains(names_in(listed[1], "understood"), "small"));
    // "small" leans the size down, so its form builds smaller than the base.
    const scene3d::Model base = load_in(project, "props/crate.model.json");
    const scene3d::Model small = load_in(project, "props/crate.model.json::small");
    CHECK(height_of(small) < height_of(base));
    // "broken" leans nothing, so it is the base drawn again with another seed: a form that builds.
    (void)load_in(project, "props/crate.model.json::broken");

    // The .glb holds the recipe's model, and the prefab names the recipe (no paint).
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
        project.ok("prop.generate", R"({"name": "Lantern", "kind": "lantern", "seed": 2})");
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
    // An add word and a condition word are ignored: a form can't add parts, and a variant shares
    // the base's paint.
    CHECK(contains(names_in(listed[0], "ignored"), "iron bands"));
    CHECK_FALSE(contains(names_in(listed[0], "understood"), "iron bands"));
    CHECK(contains(names_in(listed[1], "understood"), "tall"));
    CHECK(contains(names_in(listed[1], "ignored"), "weathered"));
    CHECK(contains(names_in(listed[2], "understood"), "wide"));
    // The base recipe keeps its parts; the variant adds none.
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
        "brief": "a weathered oak crate with iron bands", "variants": ["broken"]})");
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
    // The prefab draws the painted .glb.
    CHECK(project.file("props/crate.prefab.json")["components"]["Model3D"]["mesh"].as_string() ==
          "props/crate.glb");
    // The .glb holds its textures and unwrapped texture coordinates that overlap nowhere; the
    // recipe's own overlap.
    const scene3d::Model glb = load_in(project, "props/crate.glb");
    REQUIRE_FALSE(glb.materials.empty());
    CHECK(glb.materials.front().albedo_image >= 0);
    CHECK_FALSE(glb.images.empty());
    CHECK(uv_area(glb) <= doctest::Approx(1.0).epsilon(0.01));
    CHECK(overlapping_texels(glb) == 0);
    CHECK(uv_area(load_in(project, "props/crate.model.json")) > 1.5);
    CHECK(overlapping_texels(load_in(project, "props/crate.model.json")) > 0);
    // The baked material is named after the file, not the folder it is in.
    CHECK(glb.materials.front().name == "crate");
    // The variant's .glb is its own model, painted too.
    const scene3d::Model broken = load_in(project, "props/crate.broken.glb");
    CHECK_FALSE(broken.images.empty());
    CHECK(broken.materials.front().name == "crate.broken");
    CHECK(overlapping_texels(broken) == 0);
    // The stack names the recipe it was made for, and layers the slots' paint under the weather.
    json::Value stack = project.file("props/crate.paint.json");
    CHECK(stack["model"].as_string() == "props/crate.model.json");
    CHECK(stack["layers"].as_array().back()["name"].as_string() == "weather");

    // One undo removes the lot.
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
    // The files are gone; the recipe stays and makes them again, the same bytes.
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

    // Variants are the recipe's own to edit.
    command::Reply refused = project.call("prop.generate", R"({"recipe": "props/crate.model.json",
        "variants": ["wide"]})");
    REQUIRE_FALSE(refused.ok);
    CHECK(refused.data["path"].as_string() == "/variants");

    // An agent tunes the paint file; the bake uses it as it is and leaves it alone.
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
        "brief": "a dusty crate", "dry_run": true})");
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
    // The legs and the top are both wood, so the recipe has one surface of them; the stack that
    // was baked masks no material the model lacks.
    CHECK(names.size() == 1);
    json::Value stack = project.file("props/table.paint.json");
    // One base layer for the one material that survives, then the weather.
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
    // The base's material is a path; the form's is written over it with what the new material
    // leaves at its default, so the base's roughness doesn't show through.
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
        "brief": "a weathered oak crate with iron bands", "variants": ["iron"]})");
    REQUIRE(made["painted"].as_bool());
    // The iron form makes the body the trim's material, so the variant has one material.
    CHECK(load_in(project, "props/crate.model.json").materials.size() == 2);
    CHECK(load_in(project, "props/crate.model.json::iron").materials.size() == 1);
    std::map<std::string, std::string> files;
    for (const std::string& path : paths_of(made)) {
        files[path] = *project.text(path);
    }
    json::Value again = project.ok("prop.generate", R"({"recipe": "props/crate.model.json"})");
    CHECK(hashes_of(again) == hashes_of(made));
    for (const auto& [path, bytes] : files) {
        CHECK_MESSAGE(project.text(path) == bytes, path);
    }
}

TEST_CASE("prop.generate: a painted variant is painted from its own materials") {
    Project project("prop_generate_variant_paint");
    project.ok("prop.generate", R"({"name": "Crate", "kind": "crate", "seed": 1,
        "brief": "a weathered oak crate with iron bands", "variants": ["iron"]})");
    // The base keeps its wood and its iron bands; the variant is iron all over, and its stack is
    // not a file: only the base's is.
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
    // The variant shares the base's condition: the stack's weather is the base's.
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
        "brief": "a dusty crate"})");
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

    // Ranges intersect with the source kind's own range (fence_segment pickets max is 16).
    project.ok("prop.generate",
               R"({"name": "Wide Fence", "kind": "fence_segment", "brief": "15 pickets", "seed": 1,
                   "save_kind": "wide_fence", "export": ["recipe"]})");
    json::Value wide_fence = project.file("props/kinds/wide_fence.model.json");
    CHECK(wide_fence["prop"]["ranges"]["pickets"].as_array()[0].as_int() == 11);
    CHECK(wide_fence["prop"]["ranges"]["pickets"].as_array()[1].as_int() == 16);
    // Fractional parameters keep fractional ends.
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
