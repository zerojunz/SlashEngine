#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/hlod.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace asset = slash::asset;
namespace canvas = slash::canvas;
namespace command = slash::command;
namespace json = slash::json;
namespace render = slash::render;
namespace scene3d = slash::scene3d;
namespace world = slash::world;
namespace fs = std::filesystem;
using slash::Vec3;

// A world with the built-in components and the canvas asset types, seeing the 3D world through a
// camera at the origin, looking down -z.
struct Scene {
    std::map<std::string, std::string, std::less<>> files;
    asset::Assets assets{asset::FileSource{
        .read = [this](std::string_view path) -> slash::Result<std::string> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no such file");
            }
            return it->second;
        },
        .stamp = [this](std::string_view path) -> std::optional<asset::FileStamp> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return std::nullopt;
            }
            return asset::FileStamp{.modified = 1, .size = it->second.size()};
        }}};
    world::ComponentRegistry components;
    world::World world{components};

    Scene() {
        world::register_builtin_components(components);
        canvas::install(world, assets);
        slash::ui::Settings ui;
        ui.viewport = {64.0F, 64.0F};
        slash::ui::set_settings(world, ui);
        create("camera", R"({"Transform3D": {}, "Camera3D": {"far": 200}})");
    }

    entt::entity create(std::string_view id, std::string_view components_json) {
        const entt::entity entity = world.create(id).value();
        const json::Value values = json::parse(components_json).value();
        for (const auto& [name, fields] : values.as_object()) {
            std::string path;
            const auto assigned = components.find(name)->assign(world, entity, fields, path);
            REQUIRE_MESSAGE(assigned.ok(), (assigned.ok() ? "" : assigned.error().message));
        }
        return entity;
    }

    canvas::Capture capture() {
        auto captured = canvas::capture(world, assets);
        REQUIRE(captured.ok());
        return std::move(captured).value();
    }
};

render::Vertex3D corner(float x, float y) {
    render::Vertex3D vertex;
    vertex.position = {x, y, 0.0F};
    vertex.normal = {0.0F, 0.0F, 1.0F};
    return vertex;
}

// A unit quad facing +z in two materials' surfaces, each with a one-triangle LOD.
std::shared_ptr<const scene3d::Model> quads() {
    scene3d::Model model;
    model.materials.resize(2);
    model.materials[0].standard.albedo_color = {1.0F, 0.0F, 0.0F, 1.0F};
    model.materials[1].standard.albedo_color = {0.0F, 0.0F, 1.0F, 1.0F};
    scene3d::ModelMesh mesh;
    for (int material = 0; material < 2; ++material) {
        scene3d::ModelSurface surface;
        surface.vertices = {corner(0, 0), corner(1, 0), corner(1, 1), corner(0, 1)};
        surface.indices = {0, 1, 2, 0, 2, 3};
        surface.lods.push_back({.distance = 0.1F, .indices = {0, 1, 2}});
        surface.material = material;
        mesh.surfaces.push_back(std::move(surface));
    }
    model.meshes.push_back(std::move(mesh));
    scene3d::ModelPart part;
    part.node = "quad";
    model.parts.push_back(std::move(part));
    return std::make_shared<const scene3d::Model>(std::move(model));
}

// The way a merged triangle faces, by its winding: + for +z.
float facing(const scene3d::ModelSurface& surface, std::size_t triangle) {
    const auto& a = surface.vertices[surface.indices[triangle * 3]].position;
    const auto& b = surface.vertices[surface.indices[(triangle * 3) + 1]].position;
    const auto& c = surface.vertices[surface.indices[(triangle * 3) + 2]].position;
    return ((b[0] - a[0]) * (c[1] - a[1])) - ((b[1] - a[1]) * (c[0] - a[0]));
}

json::Value parse(std::string_view text) {
    auto value = json::parse(text);
    REQUIRE_MESSAGE(value.ok(), std::string(text));
    return std::move(value).value();
}

constexpr std::string_view kHouse = R"({
  "format": 1,
  "materials": {"wall": {"albedo_color": [0.9, 0.85, 0.7, 1]},
                "roof": {"albedo_color": [0.6, 0.2, 0.15, 1]}},
  "parts": [
    {"name": "walls", "shape": "box", "material": "wall", "size": [2, 2, 2], "position": [0, 1, 0]},
    {"name": "roof", "shape": "sphere", "material": "roof", "radius": 1.3, "position": [0, 2.2, 0]}
  ]
})";

constexpr std::string_view kVillage = R"({"format": 1, "entities": {
  "village": {"components": {"Transform3D": {"position": [0, 0, -40],
                                             "children": ["house_1", "house_2", "house_3"]}}},
  "house_1": {"components": {"Transform3D": {"position": [-4, 0, 0]},
                             "Model3D": {"mesh": "models/house.model.json"}}},
  "house_2": {"components": {"Transform3D": {"position": [0, 0, 0]},
                             "Model3D": {"mesh": "models/house.model.json"}}},
  "house_3": {"components": {"Transform3D": {"position": [4, 0, 0], "scale": [-1, 1, 1]},
                             "Model3D": {"mesh": "models/house.model.json"}}}
}})";

} // namespace

TEST_CASE("VisibilityRange3D hides meshes out of range, and children while their stand-in is far") {
    Scene scene;
    scene.create("near", R"({"Transform3D": {"position": [0, 0, -5]}, "Model3D": {},
                             "BoxGeometry": {}, "VisibilityRange3D": {"begin": 10}})");
    scene.create("far", R"({"Transform3D": {"position": [0, 0, -30]}, "Model3D": {},
                            "BoxGeometry": {}, "VisibilityRange3D": {"end": 20}})");
    scene.create("between", R"({"Transform3D": {"position": [0, 0, -15]}, "Model3D": {},
                                "BoxGeometry": {}, "VisibilityRange3D": {"begin": 10, "end": 20}})");
    canvas::Capture captured = scene.capture();
    CHECK(captured.meshes == 1);
    CHECK(captured.out_of_range == 2);

    // A stand-in at 40 that takes over from 50: it hides, and its child draws.
    const entt::entity proxy =
        scene.create("proxy", R"({"Transform3D": {"position": [0, 0, -40]}, "Model3D": {},
                                  "BoxGeometry": {}, "VisibilityRange3D": {"begin": 50}})");
    const entt::entity house = scene.create("house", R"({"Transform3D": {"position": [0, 0, -40]},
                                                         "Model3D": {}, "BoxGeometry": {}})");
    world::VisibilityRange3D child;
    child.parent = proxy;
    scene.world.ecs().emplace<world::VisibilityRange3D>(house, child);
    captured = scene.capture();
    CHECK(captured.meshes == 2);
    CHECK(captured.out_of_range == 3);
    // Nearer the stand-in than 30, it takes over: the child hides.
    scene.world.ecs().get<world::VisibilityRange3D>(proxy).begin = 30.0F;
    captured = scene.capture();
    CHECK(captured.meshes == 2);
    CHECK(captured.out_of_range == 3);
    scene.world.ecs().get<world::Transform3D>(scene.world.find("camera")).position = {0, 0, -35};
    // Now 5 from the stand-in, which hides, and the child draws; near (30 away) and far (5 away)
    // are in range, between (20 away) is out.
    captured = scene.capture();
    CHECK(captured.out_of_range == 2);
}

TEST_CASE("an HLOD merges its sources' surfaces by material at a coarser LOD") {
    const std::shared_ptr<const scene3d::Model> model = quads();
    world::Affine3D right;
    right.origin = {10.0F, 0.0F, 0.0F};
    world::Affine3D mirrored;
    mirrored.x = {-1.0F, 0.0F, 0.0F};
    mirrored.origin = {14.0F, 0.0F, 0.0F};
    const std::vector<scene3d::HlodSource> sources{{.model = model, .place = right},
                                                   {.model = model, .place = mirrored}};

    auto full = scene3d::build_hlod(sources, 1.0F);
    REQUIRE(full.ok());
    const scene3d::Hlod& hlod = full.value();
    CHECK(hlod.source_triangles == 8);
    CHECK(hlod.triangles == 8);
    // One surface per material, both sources in each.
    REQUIRE(hlod.model.meshes.size() == 1);
    REQUIRE(hlod.model.meshes[0].surfaces.size() == 2);
    CHECK(hlod.model.materials.size() == 2);
    CHECK(hlod.model.parts.size() == 1);
    // Around the middle of x 10 to 14, y 0 to 1.
    CHECK(hlod.center.x == doctest::Approx(12.0));
    CHECK(hlod.center.y == doctest::Approx(0.5));
    const scene3d::ModelSurface& red = hlod.model.meshes[0].surfaces[0];
    CHECK(red.material == 0);
    CHECK(red.indices.size() == 12);
    CHECK(red.vertices.size() == 8);
    CHECK(red.vertices[0].position[0] == doctest::Approx(-2.0F));
    // The mirrored copy's triangles still face +z, as its normals do.
    for (std::size_t triangle = 0; triangle < 4; ++triangle) {
        CHECK(facing(red, triangle) > 0.0F);
    }
    CHECK(red.vertices[4].normal[2] == doctest::Approx(1.0F));

    // At half the detail, each surface's one-triangle LOD.
    auto coarse = scene3d::build_hlod(sources, 0.5F);
    REQUIRE(coarse.ok());
    CHECK(coarse.value().triangles == 4);
    CHECK(coarse.value().source_triangles == 8);
    CHECK_FALSE(scene3d::build_hlod(sources, 2.0F).ok());
    CHECK_FALSE(scene3d::build_hlod({}, 0.5F).ok());
}

TEST_CASE("hlod.build writes a stand-in for a group and swaps it in far away") {
    const fs::path root = fs::absolute("hlod_test");
    fs::remove_all(root);
    fs::create_directories(root / "models");
    REQUIRE(slash::platform::write_file((root / "project.json").string(),
                                        R"({"format": 1, "name": "HLOD test"})")
                .ok());
    REQUIRE(
        slash::platform::write_file((root / "models" / "house.model.json").string(), kHouse).ok());
    REQUIRE(slash::platform::write_file((root / "main.scene.json").string(), kVillage).ok());

    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::Session session(
        components, commands,
        command::SessionOptions{.project_root = root.string(), .capture_logs = false});
    const auto call = [&](std::string_view name, std::string_view params) {
        command::Reply reply = session.call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return reply.value;
    };
    call("scene.open", R"({"path": "main.scene.json"})");

    json::Value built = call("hlod.build", R"({"root": "village", "detail": 0.25})");
    CHECK(built["id"] == "village_hlod");
    CHECK(built["file"] == "main.village_hlod.glb");
    CHECK(built["sources"] == parse(R"(["house_1", "house_2", "house_3"])"));
    CHECK(built["materials"] == 2);
    CHECK(built["triangles"].as_int() < built["source_triangles"].as_int());
    // Four times the radius of a group 10.6 wide, 3.5 high and 2.6 deep, measured at full detail
    // so it does not move with the coarse surfaces' rounding.
    CHECK(built["distance"] == 23);
    CHECK(fs::exists(root / "main.village_hlod.glb"));

    world::World& world = session.world();
    const entt::entity hlod = world.find("village_hlod");
    REQUIRE((hlod != entt::null));
    CHECK(world.ecs().get<world::Model3D>(hlod).mesh == "main.village_hlod.glb");
    CHECK(world.ecs().get<world::VisibilityRange3D>(hlod).begin == doctest::Approx(23.0F));
    const Vec3 center = world.ecs().get<world::Transform3D>(hlod).position;
    CHECK(center.x == doctest::Approx(0.0));
    CHECK(center.z == doctest::Approx(-40.0));
    for (const char* house : {"house_1", "house_2", "house_3"}) {
        CHECK((world.ecs().get<world::VisibilityRange3D>(world.find(house)).parent == hlod));
    }
    // The stand-in reads back as a model of the merged triangles.
    json::Value inspected = call("model.inspect", R"({"path": "main.village_hlod.glb"})");
    REQUIRE(inspected["meshes"].as_array().size() == 1);
    CHECK(inspected["meshes"].as_array()[0]["triangles"] == built["triangles"]);

    // Built again, it updates the same stand-in; undo takes it all back.
    call("hlod.build", R"({"ids": ["house_1", "house_2"], "id": "village_hlod", "distance": 60})");
    CHECK(world.ecs().get<world::VisibilityRange3D>(hlod).begin == doctest::Approx(60.0F));
    call("undo", "{}");
    CHECK(world.ecs().get<world::VisibilityRange3D>(world.find("village_hlod")).begin ==
          doctest::Approx(23.0F));
    call("undo", "{}");
    CHECK((world.find("village_hlod") == entt::null));
    CHECK_FALSE(world.ecs().all_of<world::VisibilityRange3D>(world.find("house_1")));
    CHECK_FALSE(fs::exists(root / "main.village_hlod.glb"));

    // Errors name the parameter.
    command::Reply reply = session.call("hlod.build", parse(R"({"ids": ["village"]})"));
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.message.starts_with("/ids/0:"));
    reply = session.call("hlod.build", parse(R"({"root": "village", "ids": ["house_1"]})"));
    CHECK_FALSE(reply.ok);
    fs::remove_all(root);
}
