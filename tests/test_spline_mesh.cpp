#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/render/device.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/spline_mesh.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/path.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace asset = slash::asset;
namespace canvas = slash::canvas;
namespace command = slash::command;
namespace json = slash::json;
namespace render = slash::render;
namespace scene3d = slash::scene3d;
namespace world = slash::world;
using slash::Vec3;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

bool near(float a, float b, float within = 1e-3F) {
    return std::abs(a - b) < within;
}

bool near(const std::array<float, 3>& a, Vec3 b) {
    return near(a[0], static_cast<float>(b.x)) && near(a[1], static_cast<float>(b.y)) &&
           near(a[2], static_cast<float>(b.z));
}

render::Vertex3D corner(float x, float y, float z, std::array<float, 3> normal) {
    return {.position = {x, y, z}, .normal = normal, .tangent = {1, 0, 0, 1}, .uv = {0, 0}};
}

// A plank 1 wide (x) and 2 long (z), its top at y 1 facing up and its right side at x 0.5.
std::shared_ptr<const scene3d::Model> plank() {
    scene3d::ModelSurface surface;
    surface.vertices = {corner(-0.5F, 1, -1, {0, 1, 0}), corner(0.5F, 1, -1, {0, 1, 0}),
                        corner(0.5F, 1, 1, {0, 1, 0}),   corner(-0.5F, 1, 1, {0, 1, 0}),
                        corner(0.5F, 0, -1, {1, 0, 0}),  corner(0.5F, 1, 1, {1, 0, 0})};
    surface.indices = {0, 2, 1, 0, 3, 2};
    auto model = std::make_shared<scene3d::Model>();
    model->meshes.push_back({.name = "Plank", .surfaces = {surface}});
    model->parts.push_back({.node = "Plank", .mesh = 0, .transform = {}});
    return model;
}

// A straight curve from the origin to (0, 0, -length).
world::Curve3D straight(float length) {
    return world::Curve3D({{.position = {0, 0, 0}, .in = {}, .out = {}},
                           {.position = {0, 0, -length}, .in = {}, .out = {}}},
                          false, 0.2F, true);
}

const render::Vertex3D& vertex(const scene3d::BentMesh& bent, std::size_t copy, std::size_t at) {
    return bent.surfaces.at(0).vertices.at((copy * 6) + at);
}

} // namespace

TEST_CASE("bend_mesh lays a model's copies end to end along a curve") {
    world::SplineMesh3D spline;
    auto bent = scene3d::bend_mesh(plank(), "plank.obj", straight(10.0F), spline, entt::null);
    REQUIRE_MESSAGE(bent.ok(), bent.error().message);
    CHECK(bent.value().copies == 5);
    CHECK(near(bent.value().model_length, 2.0F));
    CHECK(near(bent.value().end, 10.0F));
    REQUIRE(bent.value().surfaces.size() == 1);
    CHECK(bent.value().surfaces[0].vertices.size() == 30);
    CHECK(bent.value().surfaces[0].indices.size() == 30);
    CHECK(bent.value().surfaces[0].indices[6] == 6);
    CHECK(bent.value().surfaces[0].material.model_path == "plank.obj");
    // The model's +z goes along the curve (-z here), its +x to the curve's left, as a 180 degree
    // turn about y keeps it right-handed.
    CHECK(near(vertex(bent.value(), 0, 0).position, {0.5, 1, 0}));
    CHECK(near(vertex(bent.value(), 0, 2).position, {-0.5, 1, -2}));
    CHECK(near(vertex(bent.value(), 4, 2).position, {-0.5, 1, -10}));
    CHECK(near(vertex(bent.value(), 2, 4).normal, {-1, 0, 0}));
    CHECK(near(vertex(bent.value(), 2, 0).normal, {0, 1, 0}));
    CHECK(near(bent.value().min.x, -0.5F));
    CHECK(near(bent.value().max.z, 0.0F));
    CHECK(near(bent.value().min.z, -10.0F));

    // A curve that isn't a whole number of models squeezes or stretches each copy to fit.
    bent = scene3d::bend_mesh(plank(), "plank.obj", straight(9.0F), spline, entt::null);
    REQUIRE(bent.ok());
    CHECK(bent.value().copies == 5);
    CHECK(near(vertex(bent.value(), 0, 2).position, {-0.5F, 1.0F, -1.8F}));

    // Stretch lays one copy from start to end.
    spline.mode = "stretch";
    spline.start = 2.0F;
    spline.end = 6.0F;
    bent = scene3d::bend_mesh(plank(), "plank.obj", straight(10.0F), spline, entt::null);
    REQUIRE(bent.ok());
    CHECK(bent.value().copies == 1);
    CHECK(near(vertex(bent.value(), 0, 0).position, {0.5, 1, -2}));
    CHECK(near(vertex(bent.value(), 0, 2).position, {-0.5, 1, -6}));
    // Beyond the curve, the stretch ends where it does.
    spline.end = 40.0F;
    bent = scene3d::bend_mesh(plank(), "plank.obj", straight(10.0F), spline, entt::null);
    REQUIRE(bent.ok());
    CHECK(near(bent.value().end, 10.0F));
}

TEST_CASE("bend_mesh scales and rolls the cross-section from start to end") {
    world::SplineMesh3D spline;
    spline.mode = "stretch";
    spline.start_scale = {2.0F, 1.0F};
    spline.end_scale = {2.0F, 3.0F};
    auto bent = scene3d::bend_mesh(plank(), "plank.obj", straight(10.0F), spline, entt::null);
    REQUIRE(bent.ok());
    CHECK(near(vertex(bent.value(), 0, 0).position, {1, 1, 0}));
    CHECK(near(vertex(bent.value(), 0, 2).position, {-1, 3, -10}));
    // Normals stay unit length and turn with the frame.
    CHECK(near(vertex(bent.value(), 0, 4).normal, {-1, 0, 0}));

    // A quarter turn about the curve puts the model's up to the curve's left (-x) and its left
    // (+x) up.
    spline = {};
    spline.start_roll = std::numbers::pi_v<float> / 2.0F;
    spline.end_roll = spline.start_roll;
    bent = scene3d::bend_mesh(plank(), "plank.obj", straight(2.0F), spline, entt::null);
    REQUIRE(bent.ok());
    CHECK(near(vertex(bent.value(), 0, 0).position, {-1, 0.5, 0}));
    CHECK(near(vertex(bent.value(), 0, 0).normal, {-1, 0, 0}));

    // x forward: x along the curve, y up and z to the right, so the plank's -z edge is on the left.
    spline = {};
    spline.forward_axis = "x";
    scene3d::Model along_x = *plank();
    for (render::Vertex3D& v : along_x.meshes[0].surfaces[0].vertices) {
        v.position = {v.position[2], v.position[1], v.position[0]};
    }
    bent = scene3d::bend_mesh(std::make_shared<const scene3d::Model>(along_x), "plank.obj",
                              straight(2.0F), spline, entt::null);
    REQUIRE(bent.ok());
    CHECK(near(vertex(bent.value(), 0, 0).position, {-0.5, 1, 0}));
}

TEST_CASE("bend_mesh refuses what can't bend") {
    world::SplineMesh3D spline;
    auto flat = std::make_shared<scene3d::Model>(*plank());
    for (render::Vertex3D& v : flat->meshes[0].surfaces[0].vertices) {
        v.position[2] = 0.0F;
    }
    auto bent = scene3d::bend_mesh(flat, "flat.obj", straight(10.0F), spline, entt::null);
    REQUIRE_FALSE(bent.ok());
    CHECK(bent.error().message == "flat.obj has no length along z to lay along the curve");

    spline.start = 5.0F;
    spline.end = 5.0F;
    bent = scene3d::bend_mesh(plank(), "plank.obj", straight(10.0F), spline, entt::null);
    REQUIRE_FALSE(bent.ok());
    CHECK(bent.error().message ==
          "nothing to bend along: the curve is 10.0 meters, and end is not after start");

    auto tiny = std::make_shared<scene3d::Model>(*plank());
    for (render::Vertex3D& v : tiny->meshes[0].surfaces[0].vertices) {
        v.position[2] *= 0.0005F;
    }
    spline = {};
    bent = scene3d::bend_mesh(tiny, "tiny.obj", straight(10.0F), spline, entt::null);
    REQUIRE_FALSE(bent.ok());
    CHECK(bent.error().message ==
          "it would take 10000 copies, more than 4096: use a longer model or a shorter stretch");
}

namespace {

constexpr std::string_view kPlankObj = R"(v -0.5 1 -1
v 0.5 1 -1
v 0.5 1 1
v -0.5 1 1
vn 0 1 0
f 1//1 4//1 3//1 2//1
)";

struct MemoryFiles {
    std::map<std::string, std::string, std::less<>> files;

    [[nodiscard]] scene3d::ModelReader reader() const {
        return [this](std::string_view path) -> slash::Result<std::string> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no such file");
            }
            return it->second;
        };
    }

    asset::FileSource source() {
        return {
            .read = reader(),
            .stamp = [this](std::string_view path) -> std::optional<asset::FileStamp> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return std::nullopt;
                }
                return asset::FileStamp{.modified = 1, .size = it->second.size()};
            },
        };
    }
};

struct Scene {
    MemoryFiles files;
    asset::Assets assets{files.source()};
    world::ComponentRegistry components;
    world::World world{components};

    Scene() {
        world::register_builtin_components(components);
        canvas::install(world, assets);
        world.set_file_reader(files.reader());
        slash::ui::Settings ui;
        ui.viewport = {64.0F, 64.0F};
        slash::ui::set_settings(world, ui);
        create("camera", R"({"Transform3D": {"position": [0, 6, 4], "rotation": [-0.9, 0, 0]},
                             "Camera3D": {}})");
        files.files["models/plank.obj"] = kPlankObj;
    }

    entt::entity create(std::string_view id, std::string_view components_json) {
        const entt::entity entity = world.create(id).value();
        const json::Value values = parse(components_json);
        for (const auto& [name, fields] : values.as_object()) {
            std::string path;
            const auto assigned = components.find(name)->assign(world, entity, fields, path);
            REQUIRE_MESSAGE(assigned.ok(), (assigned.ok() ? "" : assigned.error().message));
        }
        return entity;
    }

    canvas::FrameContents draw(std::size_t& meshes) {
        const auto device = render::create_null_device();
        canvas::CanvasRenderer renderer(*device, assets);
        canvas::FrameContents contents;
        canvas::CanvasOptions options;
        options.contents = &contents;
        REQUIRE(renderer.draw(world, options).ok());
        meshes = renderer.meshes_drawn();
        return contents;
    }
};

} // namespace

TEST_CASE("SplineMesh3D draws its model bent along its path, and reports what it can't") {
    Scene scene;
    const entt::entity road = scene.create("road", R"({"Transform3D": {}, "Spline3D": {"points":
        [{"position": [0, 0, 0]}, {"position": [0, 0, -6]}]},
        "SplineMesh3D": {"mesh": "models/plank.obj"}})");
    std::size_t meshes = 0;
    canvas::FrameContents contents = scene.draw(meshes);
    CHECK(contents.problems.empty());
    CHECK(meshes == 1);

    // Under a path, or naming one, it bends along that.
    const entt::entity rail = scene.create("rail", R"({"Transform3D": {}, "SplineMesh3D":
        {"mesh": "models/plank.obj", "mode": "stretch"}})");
    scene.world.ecs().get<world::Transform3D>(road).children.push_back(rail);
    const entt::entity named = scene.create("named", R"({"Transform3D": {}, "SplineMesh3D":
        {"mesh": "models/plank.obj", "path": "road"}})");
    CHECK(scene3d::spline_mesh_path(scene.world, rail) == road);
    CHECK(scene3d::spline_mesh_path(scene.world, named) == road);
    contents = scene.draw(meshes);
    CHECK(contents.problems.empty());
    CHECK(meshes == 3);

    scene.create("lost", R"({"Transform3D": {}, "SplineMesh3D": {"mesh": "models/plank.obj"}})");
    scene.create("bare", R"({"Transform3D": {}, "Spline3D": {"points": [{"position": [0, 0, 0]},
        {"position": [1, 0, 0]}]}, "SplineMesh3D": {}})");
    scene.create("gone", R"({"Transform3D": {}, "SplineMesh3D": {"mesh": "models/gone.obj",
        "path": "road"}})");
    scene.create("short", R"({"Transform3D": {}, "SplineMesh3D": {"mesh": "models/plank.obj",
        "path": "road", "start": 4, "end": 2}})");
    contents = scene.draw(meshes);
    CHECK(meshes == 3);
    REQUIRE(contents.problems.size() == 4);
    CHECK(contents.problems[0].path == "/components/SplineMesh3D/path");
    CHECK(contents.problems[0].message == "has no path: it has no Spline3D, nor its parent");
    CHECK(contents.problems[1].path == "/components/SplineMesh3D/mesh");
    CHECK(contents.problems[1].message == "has no mesh: set mesh to a model file");
    CHECK(contents.problems[2].path == "/components/SplineMesh3D/mesh");
    CHECK(contents.problems[3].path == "/components/SplineMesh3D");
    CHECK(contents.problems[3].message.starts_with("nothing to bend along"));
}

TEST_CASE("spline_mesh.get says how a SplineMesh3D bends its model") {
    const std::filesystem::path root = "spline_mesh_project";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "models");
    std::ofstream(root / "models/plank.obj") << kPlankObj;
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    command::Registry commands;
    command::register_builtin_commands(commands);
    command::SessionOptions options;
    options.project_root = root.string();
    command::Session session(components, commands, std::move(options));
    const auto call = [&](std::string_view name, std::string_view params) {
        return session.call(name, parse(params));
    };
    command::Reply reply = call("entity.create", R"({"id": "road", "components": {
        "Transform3D": {}, "Spline3D": {"points": [{"position": [0, 0, 0]},
        {"position": [0, 0, -9]}]}, "SplineMesh3D": {"mesh": "models/plank.obj"}}})");
    REQUIRE_MESSAGE(reply.ok, reply.message);

    reply = call("spline_mesh.get", R"({"id": "road"})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(json::write(reply.value, json::Style::Compact) ==
          R"({"bounds":{"max":[0.5,1,0],"min":[-0.5,1,-9]},"copies":5,"copy_length":1.8,)"
          R"("curve_length":9,"end":9,"model_length":2,"path":"road","start":0,"triangles":10,)"
          R"("vertices":20})");

    reply = call("entity.create", R"({"id": "lost", "components": {"Transform3D": {},
        "SplineMesh3D": {"mesh": "models/plank.obj"}}})");
    REQUIRE(reply.ok);
    reply = call("spline_mesh.get", R"({"id": "lost"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.message == "/id: \"lost\"'s SplineMesh3D has no path: set path to an entity with a "
                           "Spline3D, or put it on one or under one");
    reply = call("spline_mesh.get", R"({"id": "nobody"})");
    CHECK_FALSE(reply.ok);
    std::filesystem::remove_all(root);
}

TEST_CASE("bend_mesh rolls the cross-section by the cos_sin of the roll") {
    world::SplineMesh3D spline;
    spline.start_roll = 1.23F;
    spline.end_roll = 1.23F;
    auto bent = scene3d::bend_mesh(plank(), "plank.obj", straight(2.0F), spline, entt::null);
    REQUIRE(bent.ok());
    // The plank's right edge at the start sits half a meter out along the rolled side axis.
    const slash::Vec2f turn = slash::cos_sin(1.23F);
    const render::Vertex3D& edge = vertex(bent.value(), 0, 4);
    CHECK(edge.position[0] == -0.5F * turn.x);
    CHECK(edge.position[1] == -0.5F * turn.y);
}
