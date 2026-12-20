#include "slash/core/json.hpp"
#include "slash/scene3d/cleanup.hpp"
#include "slash/scene3d/mesh_maps.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/recipe.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace json = slash::json;
namespace scene3d = slash::scene3d;

json::Value parse(std::string_view text) {
    auto doc = json::parse(text);
    REQUIRE_MESSAGE(doc.ok(), (doc.ok() ? "" : doc.error().message));
    return std::move(doc).value();
}

scene3d::Model build(std::string_view text) {
    auto model = scene3d::build_model_recipe(parse(text));
    REQUIRE_MESSAGE(model.ok(), (model.ok() ? "" : model.error().message));
    return std::move(model).value();
}

std::vector<json::ValidationError> errors_of(std::string_view text) {
    return scene3d::validate_model_recipe(parse(text));
}

std::string first_error(std::string_view text) {
    const auto errors = errors_of(text);
    REQUIRE_FALSE(errors.empty());
    return errors.front().path + ": " + errors.front().message;
}

std::size_t triangles(const scene3d::Model& model) {
    std::size_t total = 0;
    for (const auto& mesh : model.meshes) {
        for (const auto& surface : mesh.surfaces) {
            total += surface.indices.size() / 3;
        }
    }
    return total;
}

bool near(float a, float b) {
    return std::abs(a - b) < 1e-4F;
}

constexpr std::string_view kTable = R"({
  "format": 1,
  "parameters": {"width": 1.2, "depth": 0.8, "height": 0.75, "top": 0.05, "leg": "=top * 1.2"},
  "materials": {"wood": {"albedo_color": [0.6, 0.4, 0.2, 1]}, "steel": {"metallic": 1}},
  "parts": [
    {"name": "top", "shape": "box", "material": "wood",
     "size": ["=width", "=top", "=depth"], "position": [0, "=height - top / 2", 0]},
    {"name": "leg", "shape": "cylinder", "material": "steel", "radius": "=leg / 2",
     "height": "=height - top", "position": ["=-width / 2 + leg", "=(height - top) / 2", 0],
     "array": {"count": 2, "position": ["=width - leg * 2", 0, 0]}}
  ]
})";

}

TEST_CASE("a model recipe builds a node and a mesh per part, sized by its parameters") {
    const scene3d::Model model = build(kTable);
    REQUIRE(model.meshes.size() == 3);
    REQUIRE(model.nodes.size() == 3);
    CHECK(model.nodes[0].name == "top");
    CHECK(model.nodes[1].name == "leg");
    CHECK(model.nodes[2].name == "leg2");
    CHECK(model.parts.size() == 3);
    REQUIRE(model.materials.size() == 2);
    CHECK(model.materials[0].name == "wood");
    CHECK(model.materials[1].name == "steel");
    CHECK(model.meshes[0].surfaces.at(0).material == 0);
    CHECK(model.meshes[1].surfaces.at(0).material == 1);
    const scene3d::Bounds box = scene3d::bounds(model);
    CHECK(near(box.min.y, 0.0F));
    CHECK(near(box.max.y, 0.75F));
    CHECK(near(box.min.x, -0.6F));
    CHECK(near(box.max.x, 0.6F));
    CHECK(near(model.nodes[2].position.x, 0.6F - 0.06F));
    const scene3d::Model again = build(kTable);
    for (std::size_t m = 0; m < model.meshes.size(); ++m) {
        const auto& a = model.meshes[m].surfaces.at(0);
        const auto& b = again.meshes[m].surfaces.at(0);
        CHECK(a.indices == b.indices);
        CHECK(std::ranges::equal(a.vertices, b.vertices, [](const auto& x, const auto& y) {
            return x.position == y.position && x.normal == y.normal;
        }));
    }
}

TEST_CASE("a recipe's children combine with their parent in order, as CSG shapes") {
    const scene3d::Model solid = build(R"({"format": 1, "parts": [
        {"name": "block", "shape": "box", "size": [2, 1, 2]}]})");
    const scene3d::Model holed = build(R"({"format": 1, "parts": [
        {"name": "block", "shape": "box", "size": [2, 1, 2], "children": [
          {"shape": "cylinder", "operation": "subtraction", "radius": 0.5, "height": 2,
           "sides": 16}]}]})");
    CHECK(triangles(holed) > triangles(solid));
    const scene3d::Bounds box = scene3d::bounds(holed);
    CHECK(near(box.max.x, 1.0F));
    CHECK(near(box.max.y, 0.5F));
    const scene3d::Model cut = build(R"({"format": 1, "parts": [
        {"shape": "box", "size": [2, 2, 2], "children": [
          {"shape": "sphere", "operation": "intersection", "radius": 1.2,
           "radial_segments": 24, "rings": 12}]}]})");
    CHECK(cut.nodes.at(0).name == "box");
    CHECK(scene3d::bounds(cut).max.y <= 1.0F + 1e-4F);
}

TEST_CASE("recipes push, spin and sweep polygons, and round boxes' and cylinders' edges") {
    const scene3d::Model vase = build(R"({"format": 1, "parts": [
        {"name": "vase", "shape": "polygon", "mode": "spin", "spin_sides": 16,
         "polygon": [[0, 0], [0.3, 0], [0.4, 0.5], [0.2, 1], [0, 1]]}]})");
    const scene3d::Bounds vase_box = scene3d::bounds(vase);
    CHECK(near(vase_box.max.y, 1.0F));
    CHECK(vase_box.max.x > 0.35F);
    const scene3d::Model plank = build(R"({"format": 1, "parts": [
        {"shape": "polygon", "depth": 3, "polygon": [[0, 0], [0, 0.2], [1, 0.2], [1, 0]]}]})");
    CHECK(near(scene3d::bounds(plank).min.z, -3.0F));
    const scene3d::Model rail = build(R"({"format": 1, "parts": [
        {"shape": "polygon", "mode": "path",
         "polygon": [[-0.1, -0.1], [-0.1, 0.1], [0.1, 0.1], [0.1, -0.1]],
         "path": {"points": [{"position": [0, 0, 0]}, {"position": [0, 0, -4]}]}}]})");
    CHECK(triangles(rail) > 0);
    CHECK(near(scene3d::bounds(rail).min.z, -4.0F));

    const scene3d::Model rounded = build(R"({"format": 1, "parts": [
        {"shape": "box", "size": [2, 1, 1], "bevel": 0.2, "bevel_segments": 3}]})");
    const scene3d::Bounds rounded_box = scene3d::bounds(rounded);
    CHECK(near(rounded_box.max.x, 1.0F));
    CHECK(near(rounded_box.min.y, -0.5F));
    const scene3d::Model chamfered = build(R"({"format": 1, "parts": [
        {"shape": "box", "size": [2, 1, 1], "bevel": 0.2, "bevel_segments": 1}]})");
    CHECK(triangles(chamfered) < triangles(rounded));
    CHECK(triangles(chamfered) > 12);
    const scene3d::Model drum = build(R"({"format": 1, "parts": [
        {"shape": "cylinder", "radius": 1, "height": 1, "sides": 24, "bevel": 0.1}]})");
    const scene3d::Bounds drum_box = scene3d::bounds(drum);
    CHECK(near(drum_box.max.y, 0.5F));
    CHECK(drum_box.max.x > 0.99F);
    const scene3d::Model pill = build(R"({"format": 1, "parts": [
        {"shape": "capsule", "radius": 0.25, "height": 1, "radial_segments": 16, "rings": 4}]})");
    CHECK(near(scene3d::bounds(pill).max.y, 0.5F));
}

TEST_CASE("a recipe reports each mistake at its pointer, with the closest name") {
    CHECK(first_error(R"({"format": 1, "parameters": {"width": 1}, "parts": [
        {"shape": "box", "size": ["=widht", 1, 1]}]})") ==
          "/parts/0/size/0: expression \"=widht\" reads \"widht\", which isn't a parameter (did "
          "you mean \"width\"?)");
    CHECK(first_error(R"({"format": 1, "parameters": {"a": "=b", "b": "=a"}, "parts": [
        {"shape": "box"}]})") == "/parameters/a: depends on itself: a -> b -> a");
    CHECK(first_error(R"({"format": 1, "materials": {"wood": {}}, "parts": [
        {"shape": "box", "material": "wod"}]})") ==
          "/parts/0/material: \"wod\" isn't in materials (did you mean \"wood\"?)");
    CHECK(first_error(R"({"format": 1, "parts": [{"shape": "box", "radius": 1}]})") ==
          "/parts/0/radius: isn't a field of a box: its fields are size, bevel, bevel_segments");
    CHECK(first_error(R"({"format": 1, "parts": [
        {"shape": "box", "size": [1, 0.2, 1], "bevel": 0.2}]})") ==
          "/parts/0/bevel: is more than half the box's smallest side (0.2 meters)");
    CHECK(first_error(R"({"format": 1, "parts": [{"shape": "box", "size": ["=1 +", 1, 1]}]})")
              .starts_with("/parts/0/size/0: expression \"=1 +\": "));
    CHECK(first_error(R"({"format": 1, "parts": [{"shape": "box", "size": ["one", 1, 1]}]})")
              .starts_with("/parts/0/size/0: "));
    CHECK(first_error(R"({"format": 1, "parameters": {"PI": 3}, "parts": [{"shape": "box"}]})")
              .starts_with("/parameters/PI: isn't a parameter name"));
    CHECK(first_error(R"({"format": 1, "parts": [
        {"shape": "box", "children": [{"shape": "box", "size": [2, 2, 2],
                                       "operation": "subtraction"}]}]})")
              .starts_with("/parts/0: makes an empty shape"));
    CHECK(first_error(R"({"format": 1, "parts": [
        {"shape": "polygon", "polygon": [[0, 0], [1, 1]]}]})") ==
          "/parts/0/polygon: has 2 points; a polygon needs at least 3");
    CHECK(errors_of(kTable).empty());
    auto failed = scene3d::build_model_recipe(parse(R"({"format": 1, "parts": []})"));
    REQUIRE_FALSE(failed.ok());
    CHECK(failed.error().message.starts_with("/parts: "));
}

TEST_CASE("a recipe's points are nodes with no mesh, placed in their parts") {
    const scene3d::Model model = build(R"({"format": 1, "parameters": {"width": 0.8},
        "parts": [
          {"name": "body", "shape": "box", "size": ["=width", 1, 0.4], "position": [0, 0.5, 0]},
          {"name": "door", "position": ["=-width / 2", 0.5, 0.2],
           "children": [{"shape": "box", "size": ["=width", 1, 0.02],
                         "position": ["=width / 2", 0, 0.01]}]}],
        "points": [{"name": "handle", "part": "door", "position": ["=width - 0.05", 0, 0.04]},
                   {"name": "top", "position": [0, 1, 0], "rotation": [0, 1, 0]}]})");
    REQUIRE(model.nodes.size() == 4);
    CHECK(model.nodes[2].name == "handle");
    CHECK(model.nodes[2].parent == 1);
    CHECK(model.nodes[2].position.x == doctest::Approx(0.75));
    CHECK(model.nodes[3].name == "top");
    CHECK(model.nodes[3].parent == -1);

    const scene3d::ModelSummary summary = scene3d::summarize(model);
    CHECK(summary.bounds.min.y == doctest::Approx(0.0));
    CHECK(summary.bounds.max.z == doctest::Approx(0.22));
    CHECK(summary.pivot.x == doctest::Approx(0.5));
    CHECK(summary.pivot.y == doctest::Approx(0.0));
    REQUIRE(summary.parts.size() == 2);
    CHECK(summary.parts[1].name == "door");
    CHECK(summary.parts[1].bounds.min.x == doctest::Approx(-0.4));
    CHECK(summary.parts[0].triangles + summary.parts[1].triangles == summary.triangles);
    REQUIRE(summary.points.size() == 2);
    CHECK(summary.points[0].name == "handle");
    CHECK(summary.points[0].part == "door");
    CHECK(summary.points[0].position.x == doctest::Approx(0.35));
    CHECK(summary.points[0].position.y == doctest::Approx(0.5));
    CHECK(summary.points[0].position.z == doctest::Approx(0.24));
    CHECK(summary.points[1].part.empty());
    CHECK(summary.points[1].rotation.y == doctest::Approx(1.0));

    CHECK(first_error(R"({"format": 1, "parts": [{"name": "door", "shape": "box"}],
        "points": [{"name": "handle", "part": "dor"}]})") ==
          "/points/0/part: names no part (did you mean \"door\"?)");
    CHECK(first_error(R"({"format": 1, "parts": [{"name": "door", "shape": "box"}],
        "points": [{"name": "door"}]})")
              .starts_with("/points/0/name: a part or point is already named \"door\""));
    CHECK(first_error(R"({"format": 1, "parts": [{"shape": "box"}],
        "points": [{"name": "a.b"}]})") ==
          "/points/0/name: a node name can't hold . : @ / \" or %");
    CHECK(first_error(R"({"format": 1, "parameters": {"w": 1}, "parts": [{"shape": "box"}],
        "points": [{"name": "p", "position": ["=x", 0, 0]}]})")
              .starts_with("/points/0/position/0: expression \"=x\" reads \"x\""));
}

TEST_CASE("model recipes load as models, LODs and all, and their textures are checked") {
    const scene3d::ModelReader no_files =
        [](std::string_view /*path*/) -> slash::Result<std::string> {
        return slash::make_error(slash::ErrorCode::NotFound, "no such file");
    };
    CHECK(scene3d::is_model_path("props/table.model.json"));
    const std::string sphere = R"({"format": 1, "materials": {"stone":
        {"albedo_texture": "textures/stone.png"}}, "parts": [
        {"shape": "sphere", "material": "stone", "radial_segments": 32, "rings": 16}]})";
    auto model = scene3d::load_model(sphere, "props/ball.model.json", no_files);
    REQUIRE(model.ok());
    CHECK_FALSE(model.value().meshes.at(0).surfaces.at(0).lods.empty());
    REQUIRE(model.value().images.size() == 1);
    CHECK(model.value().images[0].path == "textures/stone.png");
    CHECK(model.value().materials.at(0).albedo_image == 0);
    CHECK(model.value().materials.at(0).standard.albedo_texture.empty());
    const auto errors = scene3d::check_model(sphere, "props/ball.model.json", no_files);
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].path == "/materials/stone/albedo_texture");
    CHECK(scene3d::check_model("{", "a.model.json", no_files).size() == 1);
}

TEST_CASE("a recipe's model parts place other model files' nodes under their own") {
    std::map<std::string, std::string, std::less<>> files;
    files["props/door.model.json"] = R"({"format": 1,
        "materials": {"oak": {"albedo_color": [0.5, 0.3, 0.1, 1]}},
        "parts": [{"name": "board", "shape": "box", "material": "oak", "size": [0.6, 1, 0.04],
                   "position": [0.3, 0, 0]}],
        "points": [{"name": "knob", "part": "board", "position": [0.25, 0, 0.03]}]})";
    files["props/sign.obj"] = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    files["props/cabinet.model.json"] = R"({"format": 1, "parts": [
        {"name": "body", "shape": "box", "size": [1.2, 1, 0.5], "position": [0, 0.5, 0]},
        {"model": "props/door.model.json", "position": [-0.6, 0.5, 0.25],
         "array": {"count": 2, "position": [0.6, 0, 0]}},
        {"model": "props/sign.obj", "position": [0, 1, 0]}],
        "points": [{"name": "top", "part": "door2", "position": [0, 0.5, 0]}]})";
    const scene3d::ModelReader read = [&](std::string_view path) -> slash::Result<std::string> {
        const auto it = files.find(path);
        if (it == files.end()) {
            return slash::make_error(slash::ErrorCode::NotFound, "no such file");
        }
        return it->second;
    };
    auto loaded =
        scene3d::load_model(files["props/cabinet.model.json"], "props/cabinet.model.json", read);
    REQUIRE_MESSAGE(loaded.ok(), (loaded.ok() ? "" : loaded.error().message));
    const scene3d::Model& model = loaded.value();
    std::vector<std::string> names;
    std::vector<int> parents;
    for (const scene3d::ModelNode& node : model.nodes) {
        names.push_back(node.name);
        parents.push_back(node.parent);
    }
    CHECK(names == std::vector<std::string>{"body", "door", "board", "knob", "door2", "board2",
                                            "knob2", "sign", "Mesh", "top"});
    CHECK(parents == std::vector<int>{-1, -1, 1, 2, -1, 4, 5, -1, 7, 4});
    REQUIRE(model.parts.size() == 4);
    CHECK(model.parts[1].node == "board");
    CHECK(model.parts[1].node_index == 2);
    CHECK(model.parts[1].transform.origin.x == doctest::Approx(-0.3));
    CHECK(model.parts[2].node == "board2");
    CHECK(model.parts[2].transform.origin.x == doctest::Approx(0.3));
    CHECK(model.parts[3].node == "Mesh");
    CHECK(model.parts[3].transform.origin.y == doctest::Approx(1.0));
    REQUIRE(model.materials.size() == 1);
    CHECK(model.materials[0].name == "oak");
    CHECK(model.meshes[model.parts[1].mesh].surfaces[0].material == 0);
    CHECK(model.meshes[model.parts[2].mesh].surfaces[0].material == 0);

    const scene3d::ModelSummary summary = scene3d::summarize(model);
    REQUIRE(summary.points.size() == 3);
    CHECK(summary.points[0].name == "knob");
    CHECK(summary.points[0].part == "board");
    CHECK(summary.points[0].position.x == doctest::Approx(-0.05));
    CHECK(summary.points[2].name == "top");
    CHECK(summary.points[2].position.y == doctest::Approx(1.0));
    CHECK(scene3d::check_model(files["props/cabinet.model.json"], "props/cabinet.model.json", read)
              .empty());

    CHECK(first_error(R"({"format": 1, "parts": [{"model": "a.glb", "shape": "box"}]})") ==
          "/parts/0/shape: a model part takes only name, position, rotation, scale and array; "
          "its model has its own shapes and materials");
    CHECK(first_error(R"({"format": 1, "parts": [{"shape": "box",
        "children": [{"model": "a.glb"}]}]})")
              .starts_with("/parts/0/children/0/model: only a top-level part can be a model"));
    files["props/bad.model.json"] = R"({"format": 1, "parts": [{"model": "props/nope.glb"}]})";
    auto errors = scene3d::check_model(files["props/bad.model.json"], "props/bad.model.json", read);
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].path == "/parts/0/model");
    CHECK(errors[0].message == "\"props/nope.glb\" didn't load: no such file");
    files["props/loop.model.json"] =
        R"({"format": 1, "parts": [{"model": "props/loop.model.json"}]})";
    auto loop = scene3d::load_model(files["props/loop.model.json"], "props/loop.model.json", read);
    REQUIRE_FALSE(loop.ok());
    CHECK(loop.error().message ==
          "/parts/0/model: \"props/loop.model.json\" didn't load: it takes in itself through its "
          "model parts");
    auto alone = scene3d::build_model_recipe(parse(files["props/cabinet.model.json"]));
    REQUIRE_FALSE(alone.ok());
    CHECK(alone.error().message.starts_with("/parts/1/model: a model part's file is read"));
    CHECK(errors_of(files["props/cabinet.model.json"]).empty());
}

TEST_CASE("a recipe's variants and quality tiers change its parameters, materials and parts") {
    const std::string crate = R"({"format": 1,
        "parameters": {"size": 1, "slats": 4},
        "materials": {"wood": {"albedo_color": [0.6, 0.4, 0.2, 1], "roughness": 0.8}},
        "parts": [
          {"name": "box", "shape": "box", "material": "wood", "size": ["=size", "=size", "=size"],
           "children": [{"name": "hole", "shape": "sphere", "operation": "subtraction",
                         "radius": 0.2, "position": [0, 0, "=size / 2"]}]},
          {"name": "lid", "shape": "box", "material": "wood", "size": ["=size", 0.05, "=size"],
           "position": [0, "=size / 2", 0]}],
        "variants": {
          "big": {"parameters": {"size": 2}},
          "burnt": {"materials": {"wood": {"albedo_color": [0.1, 0.1, 0.1, 1]}},
                    "parts": {"lid": null, "hole": {"radius": 0.4}}}},
        "quality": {"phone": {"parts": {"hole": null}}}})";
    const json::Value doc = parse(crate);
    CHECK(scene3d::recipe_forms(doc, scene3d::kVariants) ==
          std::vector<std::string>{"big", "burnt"});
    CHECK(scene3d::recipe_forms(doc, scene3d::kQuality) == std::vector<std::string>{"phone"});
    CHECK(errors_of(crate).empty());

    const scene3d::Model plain = build(crate);
    CHECK(plain.nodes.size() == 2);
    CHECK(near(scene3d::bounds(plain).max.x, 0.5F));

    auto big = scene3d::recipe_form(doc, scene3d::kVariants, "big");
    REQUIRE(big.ok());
    CHECK(big.value().find("variants") == nullptr);
    CHECK(big.value().find("quality") != nullptr);
    CHECK(near(scene3d::bounds(build(json::write(big.value()))).max.x, 1.0F));

    auto burnt = scene3d::recipe_form(doc, scene3d::kVariants, "burnt");
    REQUIRE(burnt.ok());
    const scene3d::Model charred = build(json::write(burnt.value()));
    CHECK(charred.nodes.size() == 1);
    REQUIRE(charred.materials.size() == 1);
    CHECK(charred.materials[0].standard.albedo_color.x == doctest::Approx(0.1));
    CHECK(charred.materials[0].standard.roughness == doctest::Approx(0.8));
    CHECK(triangles(charred) != triangles(plain));
    CHECK(burnt.value()["parts"].as_array()[0]["children"].as_array()[0]["radius"].as_double() ==
          doctest::Approx(0.4));

    auto phone = scene3d::recipe_form(doc, scene3d::kQuality, "phone");
    REQUIRE(phone.ok());
    CHECK(phone.value()["parts"].as_array()[0].find("children")->as_array().empty());
    CHECK(triangles(build(json::write(phone.value()))) < triangles(plain));

    const scene3d::ModelReader no_files =
        [](std::string_view /*path*/) -> slash::Result<std::string> {
        return slash::make_error(slash::ErrorCode::NotFound, "no such file");
    };
    CHECK(scene3d::is_model_path("props/crate.model.json::burnt"));
    auto loaded = scene3d::load_model(crate, "props/crate.model.json::burnt", no_files);
    REQUIRE(loaded.ok());
    CHECK(loaded.value().nodes.size() == 1);
    auto missing = scene3d::load_model(crate, "props/crate.model.json::brunt", no_files);
    REQUIRE_FALSE(missing.ok());
    CHECK(missing.error().message ==
          "the recipe has no variant \"brunt\" (did you mean \"burnt\"?)");
    CHECK(scene3d::check_model(crate, "props/crate.model.json::brunt", no_files).size() == 1);
    CHECK(scene3d::check_model(crate, "props/crate.model.json::big", no_files).empty());
    const std::string obj = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    auto turned = scene3d::load_model(obj, "props/sign.obj::big", no_files);
    REQUIRE_FALSE(turned.ok());
    CHECK(turned.error().message ==
          "only a model recipe (.model.json) has variants to pick after \"::\"");

    CHECK(first_error(R"({"format": 1, "parameters": {"size": 1},
        "parts": [{"name": "box", "shape": "box"}],
        "variants": {"wide": {"parameters": {"sise": 2}}}})") ==
          "/variants/wide/parameters/sise: the recipe has no parameter \"sise\" (did you mean "
          "\"size\"?)");
    CHECK(first_error(R"({"format": 1, "parts": [{"name": "box", "shape": "box"}],
        "variants": {"gone": {"parts": {"box": null}}}})") ==
          "/variants/gone/parts: it leaves the recipe no parts");
    CHECK(first_error(R"({"format": 1, "parts": [{"name": "box", "shape": "box"}],
        "quality": {"low": {"parts": {"box": {"shape": "torus", "size": [1, 1, 1]}}}}})")
              .starts_with("/quality/low: /parts/0/size: "));
    CHECK(first_error(R"({"format": 1, "parts": [{"shape": "box"}],
        "variants": {"odd": {"colour": 1}}})")
              .starts_with("/variants/odd"));
}

TEST_CASE("a recipe's checks hold its size, pivot, budget and names, and its forms' over them") {
    const auto with_checks = [](std::string_view checks) {
        std::string text(kTable);
        text.insert(text.rfind('}'), ", \"checks\": " + std::string(checks));
        return text;
    };
    CHECK(errors_of(with_checks(R"({"size": {"min": [1, 0.7, 0.7], "max": [1.2, 0.8, 0.8]},
        "pivot": [0.5, 0, 0.5], "max_triangles": 100000, "materials": ["wood", "steel"],
        "nodes": ["top", "leg", "leg2"]})"))
              .empty());

    const std::size_t made = triangles(build(kTable));
    const auto errors = errors_of(with_checks(R"({"size": {"max": [1, 1, 1]},
        "pivot": [0.5, 0.5, 0.5], "max_triangles": 10, "materials": ["wod"],
        "nodes": ["drawer"], "bones": ["top"], "animations": ["fold"]})"));
    REQUIRE(errors.size() == 7);
    CHECK(errors[0].path == "/checks/size/max/0");
    CHECK(errors[0].message == "the model is 1.2 m along x, more than 1");
    CHECK(errors[1].path == "/checks/pivot/1");
    CHECK(errors[1].message == "the model's origin is 0 of the way along its box in y, not 0.5");
    CHECK(errors[2].path == "/checks/max_triangles");
    CHECK(errors[2].message ==
          "the model has " + std::to_string(made) + " triangles, more than 10");
    CHECK(errors[3].path == "/checks/materials/0");
    CHECK(errors[3].message == "the model has no material \"wod\" (did you mean \"wood\"?)");
    CHECK(errors[4].message == "the model has no node \"drawer\"");
    CHECK(errors[5].path == "/checks/bones/0");
    CHECK(errors[5].message == "\"top\" is a node of the model but no skin's bone");
    CHECK(errors[6].message == "the model has no animation \"fold\"; it has none");
    CHECK(first_error(with_checks(R"({"size": {"max": [1, 1]}})")).starts_with("/checks/size/max"));

    const std::string crate = R"({"format": 1,
        "parts": [{"name": "box", "shape": "box"},
                  {"name": "lid", "shape": "box", "size": [1, 0.1, 1], "position": [0, 0.55, 0]}],
        "checks": {"nodes": ["box", "lid"], "size": {"max": [1, 1.1, 1]}},
        "variants": {"open": {"parts": {"lid": null}, "checks": {"nodes": ["box"]}},
                     "tall": {"parts": {"lid": {"position": [0, 1, 0]}}},
                     "bare": {"parts": {"lid": null}}}})";
    const auto forms = errors_of(crate);
    REQUIRE(forms.size() == 2);
    CHECK(forms[0].path == "/variants/bare");
    CHECK(forms[0].message == "/checks/nodes/1: the model has no node \"lid\"");
    CHECK(forms[1].path == "/variants/tall");
    CHECK(forms[1].message == "/checks/size/max/1: the model is 1.55 m along y, more than 1.1");
}

TEST_CASE("checks name a model's bones and animations, telling a bone from a plain node") {
    scene3d::Model model;
    for (const auto& [name, parent] :
         {std::pair<const char*, int>{"Armature", -1}, {"Hips", 0}, {"Spine", 1}, {"Hat", 2}}) {
        scene3d::ModelNode node;
        node.name = name;
        node.parent = parent;
        model.nodes.push_back(node);
    }
    scene3d::ModelSkin skin;
    skin.name = "body";
    skin.joints = {1, 2};
    skin.inverse_binds = {{}, {}};
    model.skins.push_back(skin);
    scene3d::ModelAnimation walk;
    walk.name = "walk-loop";
    walk.length = 1.0;
    walk.loop = true;
    model.animations.push_back(walk);
    const auto checks = parse(R"({"bones": ["Hips", "Spine", "Hat", "Neck"],
        "animations": ["walk-loop", "walkloop"], "nodes": ["Hat"]})");
    REQUIRE(json::validate(checks, scene3d::model_checks_schema()).empty());
    const auto errors = scene3d::check_model_against(model, checks);
    REQUIRE(errors.size() == 3);
    CHECK(errors[0].path == "/bones/2");
    CHECK(errors[0].message == "\"Hat\" is a node of the model but no skin's bone");
    CHECK(errors[1].path == "/bones/3");
    CHECK(errors[1].message == "the model has no bone \"Neck\"");
    CHECK(errors[2].path == "/animations/1");
    CHECK(errors[2].message ==
          "the model has no animation \"walkloop\" (did you mean \"walk-loop\"?)");
}

namespace {

constexpr std::string_view kTwoBoxes = R"({
  "format": 1,
  "materials": {"wood": {"albedo_color": [0.6, 0.4, 0.2, 1]}, "steel": {"metallic": 1}},
  "parts": [
    {"name": "left", "shape": "box", "material": "wood", "size": [1, 1, 1],
     "position": [-0.7, 0.5, 0]},
    {"name": "right", "shape": "box", "material": "steel", "size": [0.8, 0.6, 0.8],
     "position": [0.7, 0.3, 0]}
  ]
})";

float overlap_of(const scene3d::Model& model) {
    scene3d::MeshMapSettings settings;
    settings.width = 128;
    settings.height = 128;
    settings.maps = {scene3d::MeshMap::Position};
    auto baked = scene3d::bake_mesh_maps(scene3d::mesh_map_mesh(model), nullptr, settings);
    REQUIRE_MESSAGE(baked.ok(), (baked.ok() ? "" : baked.error().message));
    return baked.value().overlap;
}

}

TEST_CASE("replace_uvs unwraps every surface of every mesh into one shared atlas") {
    const scene3d::Model made = build(kTwoBoxes);
    REQUIRE(made.meshes.size() == 2);
    REQUIRE(made.parts.size() == 2);

    CHECK(overlap_of(made) > 0.0F);
    scene3d::Model only_uvs = made;
    auto skipped = scene3d::cleanup_model(only_uvs, {.uvs = true});
    REQUIRE(skipped.ok());
    CHECK(skipped.value().unwrapped == 0);
    CHECK(overlap_of(only_uvs) > 0.0F);

    scene3d::Model shared = made;
    auto report = scene3d::cleanup_model(shared, {.replace_uvs = true});
    REQUIRE_MESSAGE(report.ok(), (report.ok() ? "" : report.error().message));
    CHECK(report.value().unwrapped == 2);
    CHECK(report.value().shared == 0);
    CHECK(overlap_of(shared) == 0.0F);
    CHECK(triangles(shared) == triangles(made));
    for (std::size_t m = 0; m < made.meshes.size(); ++m) {
        REQUIRE(shared.meshes[m].surfaces.size() == made.meshes[m].surfaces.size());
        for (std::size_t s = 0; s < made.meshes[m].surfaces.size(); ++s) {
            const auto& before = made.meshes[m].surfaces[s];
            const auto& after = shared.meshes[m].surfaces[s];
            CHECK(after.material == before.material);
            float low = 1e9F;
            float high = -1e9F;
            for (const auto& vertex : after.vertices) {
                low = std::min(low, vertex.position[1]);
                high = std::max(high, vertex.position[1]);
                CHECK(vertex.uv == vertex.uv2);
            }
            float before_low = 1e9F;
            float before_high = -1e9F;
            for (const auto& vertex : before.vertices) {
                before_low = std::min(before_low, vertex.position[1]);
                before_high = std::max(before_high, vertex.position[1]);
            }
            CHECK(near(low, before_low));
            CHECK(near(high, before_high));
        }
    }
}

TEST_CASE("replace_uvs unwraps a mesh drawn by several parts once and says so") {
    scene3d::Model model = build(kTwoBoxes);
    model.parts[1].mesh = 0;
    model.parts[1].transform.origin.x += 3.0F;
    auto report = scene3d::cleanup_model(model, {.replace_uvs = true});
    REQUIRE_MESSAGE(report.ok(), (report.ok() ? "" : report.error().message));
    CHECK(report.value().shared == 1);
    CHECK(report.value().unwrapped == 2);
}

namespace {

std::size_t tangents_against_u(const scene3d::Model& model) {
    const auto sub = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
        return std::array<float, 3>{a[0] - b[0], a[1] - b[1], a[2] - b[2]};
    };
    const auto dot = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
        return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
    };
    std::size_t wrong = 0;
    for (const scene3d::ModelMesh& mesh : model.meshes) {
        for (const scene3d::ModelSurface& surface : mesh.surfaces) {
            for (std::size_t i = 0; i + 2 < surface.indices.size(); i += 3) {
                const auto& v0 = surface.vertices[surface.indices[i]];
                const auto& v1 = surface.vertices[surface.indices[i + 1]];
                const auto& v2 = surface.vertices[surface.indices[i + 2]];
                const auto e1 = sub(v1.position, v0.position);
                const auto e2 = sub(v2.position, v0.position);
                const float du1 = v1.uv[0] - v0.uv[0];
                const float du2 = v2.uv[0] - v0.uv[0];
                const float a = dot(e1, e1);
                const float b = dot(e1, e2);
                const float c = dot(e2, e2);
                const float det = (a * c) - (b * b);
                if (det <= 0.0F) {
                    continue;
                }
                const float k1 = ((du1 * c) - (du2 * b)) / det;
                const float k2 = ((du2 * a) - (du1 * b)) / det;
                const std::array<float, 3> g{(k1 * e1[0]) + (k2 * e2[0]),
                                             (k1 * e1[1]) + (k2 * e2[1]),
                                             (k1 * e1[2]) + (k2 * e2[2])};
                for (const auto* v : {&v0, &v1, &v2}) {
                    const std::array<float, 3> t{v->tangent[0], v->tangent[1], v->tangent[2]};
                    if (dot(t, g) <= 0.0F) {
                        ++wrong;
                    }
                }
            }
        }
    }
    return wrong;
}

float uv_area(const scene3d::Model& model) {
    float area = 0.0F;
    for (const scene3d::ModelMesh& mesh : model.meshes) {
        for (const scene3d::ModelSurface& surface : mesh.surfaces) {
            for (std::size_t i = 0; i + 2 < surface.indices.size(); i += 3) {
                const auto& a = surface.vertices[surface.indices[i]].uv;
                const auto& b = surface.vertices[surface.indices[i + 1]].uv;
                const auto& c = surface.vertices[surface.indices[i + 2]].uv;
                area += 0.5F *
                        std::abs(((b[0] - a[0]) * (c[1] - a[1])) - ((c[0] - a[0]) * (b[1] - a[1])));
            }
        }
    }
    return area;
}

}

TEST_CASE("replace_uvs makes tangents that run along each triangle's increasing u") {
    const scene3d::Model made = build(kTwoBoxes);
    CHECK(tangents_against_u(made) == 0);
    scene3d::Model shared = made;
    auto report = scene3d::cleanup_model(shared, {.replace_uvs = true});
    REQUIRE_MESSAGE(report.ok(), (report.ok() ? "" : report.error().message));
    for (const auto& mesh : shared.meshes) {
        for (const auto& surface : mesh.surfaces) {
            for (const auto& vertex : surface.vertices) {
                const float length = std::sqrt((vertex.tangent[0] * vertex.tangent[0]) +
                                               (vertex.tangent[1] * vertex.tangent[1]) +
                                               (vertex.tangent[2] * vertex.tangent[2]));
                CHECK(near(length, 1.0F));
                CHECK(std::abs(vertex.tangent[3]) == 1.0F);
            }
        }
    }
    CHECK(tangents_against_u(shared) == 0);
}

TEST_CASE("replace_uvs scales the atlas to fill about a paint texture") {
    scene3d::Model shared = build(kTwoBoxes);
    auto report = scene3d::cleanup_model(shared, {.replace_uvs = true});
    REQUIRE_MESSAGE(report.ok(), (report.ok() ? "" : report.error().message));
    const float area = uv_area(shared);
    INFO("uv area " << area);
    CHECK(area >= 0.6F);
}

TEST_CASE("model parts count toward kMaxShapes") {
    const scene3d::ModelPartLoader empty_loader =
        [](std::string_view /*path*/) -> slash::Result<scene3d::Model> { return scene3d::Model{}; };
    const auto has_limit_error = [&](std::string_view text) {
        const auto errors = scene3d::validate_model_recipe(parse(text), empty_loader);
        return std::ranges::any_of(errors, [](const json::ValidationError& err) {
            return err.message.find("4096") != std::string::npos;
        });
    };
    const std::string exact_models = R"({"format": 1, "parts": [
        {"name": "m1", "model": "stub.glb", "array": {"count": 1024}},
        {"name": "m2", "model": "stub.glb", "array": {"count": 1024}},
        {"name": "m3", "model": "stub.glb", "array": {"count": 1024}},
        {"name": "m4", "model": "stub.glb", "array": {"count": 1024}}]})";
    CHECK(scene3d::validate_model_recipe(parse(exact_models), empty_loader).empty());

    const std::string over_models = R"({"format": 1, "parts": [
        {"name": "m1", "model": "stub.glb", "array": {"count": 1024}},
        {"name": "m2", "model": "stub.glb", "array": {"count": 1024}},
        {"name": "m3", "model": "stub.glb", "array": {"count": 1024}},
        {"name": "m4", "model": "stub.glb", "array": {"count": 1024}},
        {"name": "m5", "model": "stub.glb"}]})";
    CHECK(has_limit_error(over_models));

    const std::string mixed_over = R"({"format": 1, "parts": [
        {"name": "b1", "shape": "box", "array": {"count": 1024}},
        {"name": "b2", "shape": "box", "array": {"count": 1024}},
        {"name": "b3", "shape": "box", "array": {"count": 1024}},
        {"name": "b4", "shape": "box", "array": {"count": 1024}},
        {"name": "m5", "model": "stub.glb"}]})";
    CHECK(has_limit_error(mixed_over));
}

TEST_CASE("variant model part self-reference hits the cycle check") {
    const std::string bytes = R"({"format": 1,
        "parts": [{"name": "body", "model": "self.model.json::v1"}],
        "variants": {"v1": {}}})";
    const scene3d::ModelReader read = [&](std::string_view path) -> slash::Result<std::string> {
        if (path == "self.model.json") {
            return bytes;
        }
        return slash::make_error(slash::ErrorCode::NotFound, "no such file");
    };
    const auto res = scene3d::load_model(bytes, "self.model.json::v1", read);
    REQUIRE_FALSE(res.ok());
    INFO("error: " << res.error().message);
    CHECK(res.error().message.find("takes in itself") != std::string::npos);
}

TEST_CASE("one variant may reference another variant of the same recipe") {
    const std::string bytes = R"({"format": 1,
        "parts": [
          {"name": "box", "shape": "box"},
          {"name": "ref", "model": "self.model.json::inner"}],
        "variants": {
          "inner": {"parts": {"ref": null}},
          "outer": {"parts": {"box": null}}}})";
    const scene3d::ModelReader read = [&](std::string_view path) -> slash::Result<std::string> {
        if (path == "self.model.json") {
            return bytes;
        }
        return slash::make_error(slash::ErrorCode::NotFound, "no such file");
    };
    const auto res = scene3d::load_model(bytes, "self.model.json::outer", read);
    CHECK_MESSAGE(res.ok(), (res.ok() ? "" : res.error().message));
}
