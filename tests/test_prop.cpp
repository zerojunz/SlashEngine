#include "../engine/scene3d/src/prop_kinds.hpp"

#include "slash/core/json.hpp"
#include "slash/procedural/paint.hpp"
#include "slash/scene3d/material.hpp"
#include "slash/scene3d/mesh_maps.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/prop.hpp"
#include "slash/scene3d/recipe.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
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

// Checks that the collision of the model a recipe loads as holds what it draws, and reaches no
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

TEST_CASE("every kind's collision holds what it draws, whatever words and seed made it") {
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
