#include "devices.hpp"

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/runtime/project.hpp"
#include "slash/scene3d/primitive.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/scene3d/soft_body.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace asset = slash::asset;
namespace canvas = slash::canvas;
namespace json = slash::json;
namespace render = slash::render;
namespace scene3d = slash::scene3d;
namespace world = slash::world;
using slash::Vec3;
using slash::test::drawing_devices;

namespace {

constexpr float kHalfPi = std::numbers::pi_v<float> / 2.0F;

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

struct MemoryFiles {
    std::map<std::string, std::string, std::less<>> files;

    asset::FileSource source() {
        return {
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
        slash::ui::Settings ui;
        ui.viewport = {64.0F, 64.0F};
        slash::ui::set_settings(world, ui);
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

    world::Transform3D& transform(entt::entity entity) {
        return world.ecs().get<world::Transform3D>(entity);
    }
};

using Rgba = std::array<std::uint8_t, 4>;

Rgba pixel(const render::Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = ((std::size_t{y} * image.width) + x) * 4;
    return {image.pixels[at], image.pixels[at + 1], image.pixels[at + 2], image.pixels[at + 3]};
}

float dot(Vec3 a, Vec3 b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

Vec3 cross(Vec3 a, Vec3 b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

Vec3 vec(const std::array<float, 3>& v) {
    return {v[0], v[1], v[2]};
}

bool near(Vec3 a, Vec3 b) {
    return std::abs(a.x - b.x) < 1e-5F && std::abs(a.y - b.y) < 1e-5F &&
           std::abs(a.z - b.z) < 1e-5F;
}

std::pair<std::size_t, std::size_t> windings(const scene3d::MeshData& mesh) {
    std::size_t clockwise = 0;
    std::size_t counter = 0;
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const Vec3 a = vec(mesh.vertices[mesh.indices[i]].position);
        const Vec3 b = vec(mesh.vertices[mesh.indices[i + 1]].position);
        const Vec3 c = vec(mesh.vertices[mesh.indices[i + 2]].position);
        const Vec3 facing = cross(b - a, c - a);
        const Vec3 middle{(a.x + b.x + c.x) / 3.0F, (a.y + b.y + c.y) / 3.0F,
                          (a.z + b.z + c.z) / 3.0F};
        const float side = dot(facing, middle);
        if (side < -1e-6F) {
            ++clockwise;
        } else if (side > 1e-6F) {
            ++counter;
        }
    }
    return {clockwise, counter};
}

}

TEST_CASE("primitive meshes have their corners, normals, texture coordinates and winding") {
    const scene3d::MeshData box = scene3d::box_mesh({});
    CHECK(box.vertices.size() == 24);
    CHECK(box.indices.size() == 36);
    CHECK(near(vec(box.vertices[0].position), {-0.5F, 0.5F, 0.5F}));
    CHECK(near(vec(box.vertices[0].normal), {0.0F, 0.0F, 1.0F}));
    CHECK(box.vertices[0].tangent == std::array<float, 4>{1.0F, 0.0F, 0.0F, 1.0F});
    CHECK(box.vertices[0].uv == std::array<float, 2>{0.0F, 0.0F});
    CHECK(near(vec(box.vertices[1].position), {0.5F, 0.5F, -0.5F}));
    CHECK(near(vec(box.vertices[1].normal), {0.0F, 0.0F, -1.0F}));
    CHECK(box.vertices[1].uv[0] == doctest::Approx(2.0 / 3.0));
    CHECK(box.indices[0] == 0);
    CHECK(box.indices[1] == 2);
    CHECK(box.indices[2] == 4);

    const scene3d::MeshData sphere = scene3d::sphere_mesh({});
    CHECK(sphere.vertices.size() == 34 * 65);
    CHECK(sphere.indices.size() == 33 * 64 * 6);
    const scene3d::MeshData cylinder = scene3d::cylinder_mesh({});
    CHECK(cylinder.vertices.size() == (6 * 65) + (2 * 66));
    const scene3d::MeshData plane = scene3d::plane_mesh({});
    CHECK(plane.vertices.size() == 4);
    CHECK(plane.indices == std::vector<std::uint32_t>{0, 1, 2, 1, 3, 2});
    CHECK(near(vec(plane.vertices[0].position), {1.0F, 0.0F, 1.0F}));
    CHECK(plane.vertices[0].uv == std::array<float, 2>{1.0F, 1.0F});

    for (const auto& [name, mesh] :
         {std::pair{"box", box}, std::pair{"sphere", sphere}, std::pair{"cylinder", cylinder},
          std::pair{"capsule", scene3d::capsule_mesh({})},
          std::pair{"prism", scene3d::prism_mesh({})}}) {
        CAPTURE(name);
        const auto [clockwise, counter] = windings(mesh);
        CHECK(clockwise > 0);
        CHECK(counter == 0);
        for (const render::Vertex3D& corner : mesh.vertices) {
            CHECK(dot(vec(corner.normal), vec(corner.position)) >= -1e-6F);
        }
    }

    const scene3d::MeshData inside = scene3d::sphere_mesh({.flip_faces = true});
    const auto [clockwise, counter] = windings(inside);
    CHECK(clockwise == 0);
    CHECK(counter > 0);
    CHECK(near(vec(inside.vertices[100].normal),
               {-sphere.vertices[100].normal[0], -sphere.vertices[100].normal[1],
                -sphere.vertices[100].normal[2]}));

    const auto torus = scene3d::make_mesh(world::TorusGeometry{.inner_radius = 1.0F});
    REQUIRE_FALSE(torus.ok());
    CHECK(torus.error().message ==
          "a TorusGeometry's inner_radius and outer_radius can't be the same");
    CHECK(scene3d::make_mesh(world::TorusGeometry{}).value().vertices.size() == 65 * 33);
}

TEST_CASE("make_mesh rejects zero-radius and zero-height primitives instead of dividing by zero") {
    const auto sphere_zero_radius = scene3d::make_mesh(world::SphereGeometry{.radius = 0.0F});
    REQUIRE_FALSE(sphere_zero_radius.ok());
    CHECK(sphere_zero_radius.error().message.find("radius") != std::string::npos);

    const auto sphere_zero_height = scene3d::make_mesh(world::SphereGeometry{.height = 0.0F});
    REQUIRE_FALSE(sphere_zero_height.ok());
    CHECK(sphere_zero_height.error().message.find("height") != std::string::npos);

    const auto sphere_nan_radius = scene3d::make_mesh(
        world::SphereGeometry{.radius = std::numeric_limits<float>::quiet_NaN()});
    REQUIRE_FALSE(sphere_nan_radius.ok());
    CHECK(sphere_nan_radius.error().message.find("radius") != std::string::npos);

    const auto cylinder_zero_height = scene3d::make_mesh(world::CylinderGeometry{.height = 0.0F});
    REQUIRE_FALSE(cylinder_zero_height.ok());
    CHECK(cylinder_zero_height.error().message.find("height") != std::string::npos);

    const auto capsule_zero_radius = scene3d::make_mesh(world::CapsuleGeometry{.radius = 0.0F});
    REQUIRE_FALSE(capsule_zero_radius.ok());
    CHECK(capsule_zero_radius.error().message.find("radius") != std::string::npos);

    const auto capsule_zero_height = scene3d::make_mesh(world::CapsuleGeometry{.height = 0.0F});
    REQUIRE_FALSE(capsule_zero_height.ok());
    CHECK(capsule_zero_height.error().message.find("height") != std::string::npos);

    const auto cone = scene3d::make_mesh(world::CylinderGeometry{.top_radius = 0.0F});
    CHECK(cone.ok());
}

TEST_CASE("Transform3D trees place, hide and order entities") {
    Scene scene;
    const entt::entity child =
        scene.create("child", R"({"Transform3D": {"position": [0, 0, -1]}})");
    const entt::entity parent = scene.create("parent", R"({"Transform3D": {
        "position": [1, 0, 0], "rotation": [0, 1.5707964, 0], "children": ["child"]}})");
    const entt::entity other = scene.create("other", R"({"Transform3D": {}})");
    world::Tree3D tree(scene.world);
    CHECK(tree.parent(child) == parent);
    CHECK(tree.order() == std::vector<entt::entity>{parent, child, other});
    CHECK(near(tree.global(child).origin, {0.0F, 0.0F, 0.0F}));
    CHECK(near(tree.global(child).z, {1.0F, 0.0F, 0.0F}));

    scene.transform(child).top_level = true;
    CHECK(near(world::Tree3D(scene.world).global(child).origin, {0.0F, 0.0F, -1.0F}));

    scene.transform(parent).visible = false;
    CHECK_FALSE(world::Tree3D(scene.world).visible(child));
    CHECK(world::Tree3D(scene.world).visible(other));

    scene.transform(child).children = {parent};
    world::Tree3D cycle(scene.world);
    CHECK(cycle.parent(child) == entt::entity{entt::null});
    CHECK(cycle.parent(parent) == child);

    world::Transform3D turned;
    turned.rotation = {kHalfPi, kHalfPi, 0.0F};
    const world::Affine3D basis = world::affine(turned);
    const world::Affine3D from_quat = world::rotation_basis(world::quaternion(turned.rotation));
    CHECK(near(basis.x, from_quat.x));
    CHECK(near(basis.y, from_quat.y));
    CHECK(near(basis.z, from_quat.z));
    CHECK(near(basis.z, {0.0F, -1.0F, 0.0F}));
}

TEST_CASE("the current camera, its view and the Environment3D") {
    Scene scene;
    const entt::entity first = scene.create("first", R"({"Transform3D": {}, "Camera3D": {}})");
    const entt::entity second = scene.create("second", R"({
        "Transform3D": {"position": [0, 0, 5]}, "Camera3D": {"current": true, "fov": 60}})");
    world::Tree3D tree(scene.world);
    CHECK(scene3d::current_camera(scene.world, tree) == second);
    scene.world.ecs().get<world::Camera3D>(second).current = false;
    CHECK(scene3d::current_camera(scene.world, tree) == first);

    const world::Camera3D lens{.fov = 60.0F};
    const scene3d::CameraView view =
        scene3d::camera_view(lens, world::Tree3D(scene.world).global(second), 2.0F);
    CHECK(view.projection == render::perspective(60.0F, 2.0F, 0.05F, 4000.0F));
    CHECK(view.view[14] == doctest::Approx(-5.0));
    const scene3d::CameraView wide =
        scene3d::camera_view({.keep_aspect = "width", .fov = 60.0F}, {}, 2.0F);
    const float fov_y = std::atan(std::tan(30.0F * std::numbers::pi_v<float> / 180.0F) / 2.0F) *
                        2.0F * 180.0F / std::numbers::pi_v<float>;
    const auto expected = render::perspective(fov_y, 2.0F, 0.05F, 4000.0F);
    for (std::size_t i = 0; i < 16; ++i) {
        CHECK(wide.projection[i] == doctest::Approx(expected[i]).epsilon(1e-5));
    }
    const scene3d::CameraView flat =
        scene3d::camera_view({.projection = "orthogonal", .size = 4.0F}, {}, 1.0F);
    CHECK(flat.projection == render::orthogonal(4.0F, 1.0F, 0.05F, 4000.0F));

    const render::Color clear{.r = 0.1F, .g = 0.2F, .b = 0.3F, .a = 1.0F};
    scene3d::Environment env = scene3d::environment(scene.world, clear);
    CHECK(env.background.g == doctest::Approx(0.2));
    CHECK(env.ambient == std::array<float, 3>{0.0F, 0.0F, 0.0F});
    scene.create("env", R"({"Environment3D": {"background_mode": "color",
        "background_color": [0, 0, 1, 1], "background_energy_multiplier": 0.5}})");
    env = scene3d::environment(scene.world, clear);
    CHECK(env.background.b == doctest::Approx(0.5));
    CHECK(env.ambient == std::array<float, 3>{0.0F, 0.0F, 1.0F});
    CHECK(env.ambient_energy == doctest::Approx(0.5));
}

TEST_CASE("lights shine from their entities down their -z, in tree order, and frames interpolate") {
    Scene scene;
    scene.create("sun", R"({"Transform3D": {"rotation": [-1.5707964, 0, 0]},
                            "SunLight3D": {"light_energy": 2}})");
    const entt::entity lamp = scene.create(
        "lamp",
        R"({"Transform3D": {}, "PointLight3D": {"omni_range": 3, "light_negative": true}})");
    scene.create("hidden", R"({"Transform3D": {"visible": false}, "SpotLight3D": {}})");
    world::Tree3D tree(scene.world);
    const auto lights = scene3d::lights(scene.world, tree,
                                        [&](entt::entity entity) { return tree.global(entity); });
    REQUIRE(lights.size() == 2);
    CHECK(lights[0].type == render::LightType::Directional);
    CHECK(lights[0].energy == 2.0F);
    CHECK(near(vec(lights[0].direction), {0.0F, -1.0F, 0.0F}));
    CHECK(lights[1].type == render::LightType::Omni);
    CHECK(lights[1].range == 3.0F);
    CHECK(lights[1].energy == -1.0F);

    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr);
    scene.create("camera", R"({"Transform3D": {}, "Camera3D": {}})");
    renderer.before_tick(scene.world);
    scene.transform(lamp).position = {2.0F, 0.0F, 0.0F};
    const auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 0.5, {});
    REQUIRE(frame.has_value());
    CHECK(frame->scene.lights[1].position[0] == doctest::Approx(1.0));
    CHECK(renderer.lights() == 2);
}

TEST_CASE("a frame takes 8 directional lights first, then 512 omni and spot lights") {
    Scene scene;
    scene.create("lamp", R"({"Transform3D": {}, "PointLight3D": {"omni_range": 2}})");
    for (int i = 0; i < 9; ++i) {
        scene.create("sun" + std::to_string(i),
                     R"({"Transform3D": {}, "SunLight3D": {"light_energy": )" + std::to_string(i) +
                         "}}");
    }
    for (int i = 0; i < 520; ++i) {
        scene.create("candle" + std::to_string(i), R"({"Transform3D": {}, "SpotLight3D": {}})");
    }
    world::Tree3D tree(scene.world);
    const auto lights = scene3d::lights(scene.world, tree,
                                        [&](entt::entity entity) { return tree.global(entity); });
    REQUIRE(lights.size() == render::kMaxDirectionalLights3D + render::kMaxClusteredLights3D);
    for (std::size_t i = 0; i < render::kMaxDirectionalLights3D; ++i) {
        CHECK(lights[i].type == render::LightType::Directional);
        CHECK(lights[i].energy == static_cast<float>(i));
    }
    CHECK(lights[8].type == render::LightType::Omni);
    CHECK(lights[9].type == render::LightType::Spot);
    CHECK(lights.back().type == render::LightType::Spot);
}

TEST_CASE("meshes of equal settings share one on the device, and unused meshes go") {
    Scene scene;
    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr);
    CHECK_FALSE(renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}).has_value());

    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    const entt::entity a =
        scene.create("a", R"({"Transform3D": {}, "Model3D": {}, "BoxGeometry": {}})");
    scene.create("b", R"({"Transform3D": {}, "Model3D": {}, "BoxGeometry": {}})");
    REQUIRE(renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}).has_value());
    CHECK(renderer.meshes() == 2);
    CHECK(renderer.meshes_kept() == 1);

    scene.world.ecs().get<world::BoxGeometry>(a).size = {2.0F, 1.0F, 1.0F};
    (void)renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
    CHECK(renderer.meshes_kept() == 2);

    scene.transform(a).visible = false;
    (void)renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
    CHECK(renderer.meshes() == 1);
    CHECK(renderer.meshes_kept() == 1);
    scene.transform(a).visible = true;
    auto& instance = scene.world.ecs().get<world::Model3D>(a);
    instance.layers = 1U << 21U;
    instance.cast_shadow = "off";
    (void)renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
    CHECK(renderer.meshes() == 1);
    CHECK(renderer.meshes_kept() == 1);
}

TEST_CASE("lights cast shadows and meshes cast them as their fields say") {
    Scene scene;
    scene.create("sun", R"({"Transform3D": {"rotation": [-0.7853982, 0, 0]},
                            "SunLight3D": {"shadow_enabled": true, "shadow_opacity": 0.5,
                                "shadow_caster_mask": 3, "directional_shadow_mode": "orthogonal",
                                "directional_shadow_split_1": 0.2,
                                "directional_shadow_max_distance": 40,
                                "directional_shadow_blend_splits": true}})");
    scene.create("lamp", R"({"Transform3D": {}, "PointLight3D": {"shadow_enabled": true,
                             "shadow_reverse_cull_face": true}})");
    scene.create("spot", R"({"Transform3D": {}, "SpotLight3D": {}})");
    world::Tree3D tree(scene.world);
    const auto lights = scene3d::lights(scene.world, tree,
                                        [&](entt::entity entity) { return tree.global(entity); });
    REQUIRE(lights.size() == 3);
    CHECK(lights[0].shadow);
    CHECK(lights[0].shadow_opacity == 0.5F);
    CHECK(lights[0].shadow_caster_mask == 3);
    CHECK(lights[0].shadow_normal_bias == 2.0F);
    CHECK(lights[0].shadow_mode == render::DirectionalShadowMode::Orthogonal);
    CHECK(lights[0].shadow_splits[0] == 0.2F);
    CHECK(lights[0].shadow_max_distance == 40.0F);
    CHECK(lights[0].shadow_blend_splits);
    CHECK(near(vec(lights[0].up), {0.0F, 0.70710677F, -0.70710677F}));
    CHECK(lights[1].shadow);
    CHECK(lights[1].shadow_reverse_cull_face);
    CHECK(lights[1].shadow_bias == doctest::Approx(0.1));
    CHECK_FALSE(lights[2].shadow);
    CHECK(lights[2].shadow_bias == doctest::Approx(0.03));

    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]},
                               "Camera3D": {"cull_mask": 1}})");
    scene.create("seen", R"({"Transform3D": {}, "Model3D": {}, "BoxGeometry": {}})");
    scene.create("unseen", R"({"Transform3D": {}, "Model3D": {"layers": 2},
                               "BoxGeometry": {}})");
    scene.create("ghost", R"({"Transform3D": {}, "Model3D": {"layers": 2,
                              "cast_shadow": "off"}, "BoxGeometry": {}})");
    const auto device = render::create_software_device();
    scene3d::Renderer renderer(*device, nullptr);
    const render::ShadowSettings shadows{.directional_size = 1024};
    const auto frame = renderer.prepare(scene.world, 16.0F, 16.0F, 1.0, {}, shadows);
    REQUIRE(frame.has_value());
    CHECK(frame->scene.shadows == shadows);
    CHECK(renderer.meshes() == 2);
    auto target = device->create_texture({.width = 16, .height = 16, .render_target = true});
    REQUIRE(target.ok());
    REQUIRE(
        device->begin_frame({.target = target.value(), .clear = {}, .scene = frame->scene}).ok());
    REQUIRE(renderer.draw().ok());
    REQUIRE(device->end_frame().ok());
    CHECK(device->stats().draws == 2);
    device->destroy_texture(target.value());
}

TEST_CASE("meshes that can't draw are reported, in the world and in scene files") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {}, "Camera3D": {}})");
    scene.create("none", R"({"Transform3D": {}, "Model3D": {}})");
    scene.create("two", R"({"Transform3D": {}, "Model3D": {}, "BoxGeometry": {},
                            "SphereGeometry": {}})");
    scene.create("ring", R"({"Transform3D": {}, "Model3D": {},
                             "TorusGeometry": {"inner_radius": 1}})");
    scene.create("textured", R"({"Transform3D": {}, "Model3D": {}, "QuadGeometry": {},
                                 "Surface3D": {"albedo_texture": "missing.png"}})");
    scene.create("loose", R"({"PrismGeometry": {}, "PlaneGeometry": {}})");

    const auto problems = scene3d::check_meshes(scene.world);
    REQUIRE(problems.size() == 4);
    CHECK(problems[0].path == "/components/Model3D");
    CHECK(problems[0].message.starts_with(
        "has no mesh: set mesh to a .gltf, .glb, .obj, .fbx, .blend or .model.json file"));
    CHECK(problems[1].path == "/components");
    CHECK(problems[1].message ==
          "an entity draws one mesh, but it has BoxGeometry and SphereGeometry");
    CHECK(problems[2].path == "/components/TorusGeometry");
    CHECK(problems[3].message ==
          "an entity draws one mesh, but it has PlaneGeometry and PrismGeometry");

    const auto device = render::create_null_device();
    canvas::CanvasRenderer renderer(*device, scene.assets);
    canvas::FrameContents contents;
    canvas::CanvasOptions options;
    options.contents = &contents;
    REQUIRE(renderer.draw(scene.world, options).ok());
    CHECK(renderer.meshes_drawn() == 1);
    REQUIRE(contents.problems.size() == 4);
    CHECK(contents.problems[3].path == "/components/Surface3D/albedo_texture");

    const auto errors = scene3d::check_meshes(scene.components, parse(R"({"format": 1,
        "entities": {"cube": {"components": {"Transform3D": {}, "Model3D": {}}}}})"),
                                              {});
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].path == "/entities/cube/components/Model3D");
}

TEST_CASE("a soft body's mesh draws where its points are") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    scene.create("env", R"({"Environment3D": {"background_mode": "color",
                                                 "background_color": [0, 0, 1, 1]}})");
    const entt::entity sheet = scene.create("sheet", R"({"Transform3D": {"position": [50, 0, 0]},
        "Model3D": {}, "QuadGeometry": {}, "SoftBody3D": {},
        "Surface3D": {"shading_mode": "unshaded", "albedo_color": [1, 0, 0, 1]}})");
    const auto centre = [&] {
        const auto captured = canvas::capture(scene.world, scene.assets);
        REQUIRE(captured.ok());
        return pixel(captured.value().image, 32, 32);
    };
    CHECK(centre() == Rgba{0, 0, 255, 255});

    const auto mesh = scene3d::make_mesh(world::QuadGeometry{});
    REQUIRE(mesh.ok());
    auto pose = std::make_shared<scene3d::SoftBodyPose>();
    for (const auto& vertex : mesh.value().vertices) {
        pose->positions.push_back(Vec3{vertex.position[0], vertex.position[1], 1.0F});
        pose->normals.push_back(Vec3{0.0F, 0.0F, 1.0F});
    }
    int asked = 0;
    scene3d::set_soft_body_source(scene.world,
                                  [&](const world::World& /*world*/, entt::entity entity)
                                      -> std::shared_ptr<const scene3d::SoftBodyPose> {
                                      ++asked;
                                      return entity == sheet ? pose : nullptr;
                                  });
    CHECK(centre() == Rgba{255, 0, 0, 255});
    CHECK(asked > 0);
    CHECK(scene3d::soft_body_pose(scene.world, sheet) == pose);

    pose = std::make_shared<scene3d::SoftBodyPose>();
    pose->positions.resize(1);
    pose->normals.resize(1);
    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr);
    const auto prepared = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
    REQUIRE(prepared.has_value());
    CHECK(renderer.meshes() == 0);
}

TEST_CASE("the 3D world draws under the canvas, on the software device and every GPU") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    scene.create("env", R"({"Environment3D": {"background_mode": "color",
                                                 "background_color": [0, 0, 1, 1]}})");
    scene.create("cube", R"({"Transform3D": {}, "Model3D": {}, "BoxGeometry": {},
        "Surface3D": {"shading_mode": "unshaded", "albedo_color": [1, 0, 0, 1]}})");
    scene.create("lit", R"({"Transform3D": {"position": [1.2, 0, 0], "scale": [0.5, 0.5, 0.5]},
                            "Model3D": {}, "BoxGeometry": {}})");
    scene.create("sun", R"({"Transform3D": {}, "SunLight3D": {}})");
    scene.create("badge", R"({"Widget": {"offset_right": 8, "offset_bottom": 8},
                              "ColorFill": {"color": [0, 1, 0, 1]}})");

    const auto captured = canvas::capture(scene.world, scene.assets);
    REQUIRE(captured.ok());
    const render::Image& image = captured.value().image;
    CHECK(captured.value().meshes == 2);
    CHECK(pixel(image, 32, 32) == Rgba{255, 0, 0, 255});
    CHECK(pixel(image, 32, 4) == Rgba{0, 0, 255, 255});
    CHECK(pixel(image, 4, 4) == Rgba{0, 255, 0, 255});
    const Rgba lit = pixel(image, 50, 32);
    CHECK(lit[0] > 200);
    CHECK(lit[2] >= lit[0]);

    for (const auto& device : drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        canvas::CanvasRenderer renderer(*device, scene.assets);
        auto target = device->create_texture(
            {.width = 64, .height = 64, .filter = render::Filter::Linear, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasOptions options;
        options.target = target.value();
        options.width = 64.0F;
        options.height = 64.0F;
        REQUIRE(renderer.draw(scene.world, options).ok());
        CHECK(renderer.meshes_drawn() == 2);
        CHECK(renderer.lights_3d_drawn() == 1);
        const auto drawn = device->read_texture(target.value());
        REQUIRE_MESSAGE(drawn.ok(), (drawn.ok() ? std::string() : drawn.error().message));
        for (const auto& [x, y] :
             {std::pair{32U, 32U}, std::pair{32U, 4U}, std::pair{4U, 4U}, std::pair{50U, 32U}}) {
            CAPTURE(x);
            CAPTURE(y);
            const Rgba want = pixel(image, x, y);
            const Rgba got = pixel(drawn.value(), x, y);
            for (std::size_t c = 0; c < 4; ++c) {
                CHECK(std::abs(int{got[c]} - int{want[c]}) <= 2);
            }
        }
        device->destroy_texture(target.value());
    }
}

TEST_CASE("the Environment3D's tonemap, glow and adjustments post-process the 3D world") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    scene.create("cube", R"({"Transform3D": {}, "Model3D": {}, "BoxGeometry": {},
        "Surface3D": {"shading_mode": "unshaded", "albedo_color": [1, 0, 0, 1]}})");
    const entt::entity env = scene.create("env", R"({"Environment3D": {
        "tonemap_mode": "aces", "tonemap_exposure": 2, "tonemap_white": 4, "glow_enabled": true,
        "glow_bloom": 0.25, "glow_hdr_threshold": 0.5, "adjustment_enabled": true,
        "adjustment_saturation": 0, "adjustment_color_correction": "grade.png"}})");
    const scene3d::Environment read = scene3d::environment(scene.world, {});
    CHECK(read.entity == env);
    CHECK(read.post == render::PostProcess{.tonemapper = render::Tonemapper::Aces,
                                           .exposure = 2.0F,
                                           .white = 4.0F,
                                           .glow = true,
                                           .glow_bloom = 0.25F,
                                           .glow_hdr_threshold = 0.5F,
                                           .adjustments = true,
                                           .saturation = 0.0F});
    CHECK(read.color_correction == "grade.png");

    auto& settings = scene.world.ecs().get<world::Environment3D>(env);
    settings.tonemap_mode = "linear";
    settings.tonemap_exposure = 1.0F;
    settings.glow_enabled = false;
    const auto device = render::create_software_device();
    const auto draw = [&](canvas::FrameContents& contents) {
        canvas::CanvasRenderer renderer(*device, scene.assets);
        auto target = device->create_texture({.width = 64, .height = 64, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasOptions options;
        options.target = target.value();
        options.width = 64.0F;
        options.height = 64.0F;
        options.contents = &contents;
        REQUIRE(renderer.draw(scene.world, options).ok());
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        device->destroy_texture(target.value());
        return pixel(image.value(), 32, 32);
    };
    canvas::FrameContents contents;
    Rgba middle = draw(contents);
    CHECK(std::abs(int{middle[0]} - 85) <= 2);
    CHECK(middle[1] == middle[0]);
    REQUIRE(contents.problems.size() == 1);
    CHECK(contents.problems[0].path == "/components/Environment3D/adjustment_color_correction");

    const render::Image square{
        .width = 2, .height = 2, .pixels = std::vector<std::uint8_t>(16, 255)};
    scene.files.files["square.png"] = render::encode_png(square).value();
    settings.adjustment_color_correction = "square.png";
    contents = {};
    draw(contents);
    REQUIRE(contents.problems.size() == 1);
    CHECK(contents.problems[0].message.find("not 2x2") != std::string::npos);
    const render::Image blue{.width = 2, .height = 1, .pixels = {0, 0, 255, 255, 0, 0, 255, 255}};
    scene.files.files["blue.png"] = render::encode_png(blue).value();
    settings.adjustment_color_correction = "blue.png";
    contents = {};
    CHECK(draw(contents) == Rgba{0, 0, 255, 255});
    CHECK(contents.problems.empty());
}

TEST_CASE("the Environment3D's sky and fog, and the suns its sky shows") {
    Scene scene;
    const render::Color clear{.r = 0.1F, .g = 0.2F, .b = 0.3F, .a = 1.0F};
    const entt::entity env = scene.create("env", R"({"Environment3D": {
        "background_mode": "sky", "background_energy_multiplier": 2, "sky_custom_fov": 50,
        "sky_rotation": [0, 1.5707964, 0], "ambient_light_color": [0.2, 0.2, 0.2, 1],
        "ambient_light_energy": 3}})");
    scene3d::Environment read = scene3d::environment(scene.world, clear);
    CHECK(read.sky.kind == render::SkyKind::Procedural);
    CHECK(read.sky.procedural == render::ProceduralSky{});
    CHECK(read.sky.energy == 2.0F);
    CHECK(read.sky.custom_fov == 50.0F);
    CHECK(read.ambient == std::array<float, 3>{0.2F, 0.2F, 0.2F});
    CHECK(read.ambient_energy == 3.0F);
    CHECK(read.sky_texture_field == "/components/SkyGradient/sky_cover");
    CHECK(read.problems.empty());
    const auto& m = read.sky.orientation;
    const Vec3 forward{-m[8], -m[9], -m[10]};
    CHECK(near(forward, {1.0F, 0.0F, 0.0F}));

    scene.create("unused", R"({"SkyGradient": {"sky_curve": 0.5}})");
    world::SkyGradient procedural;
    procedural.sky_top_color = {0.0F, 0.0F, 1.0F, 1.0F};
    procedural.sun_curve = 0.3F;
    procedural.sky_cover = "clouds.png";
    procedural.use_debanding = false;
    scene.world.ecs().emplace<world::SkyGradient>(env, procedural);
    read = scene3d::environment(scene.world, clear);
    CHECK(read.sky.procedural.sky_top_color == std::array<float, 3>{0.0F, 0.0F, 1.0F});
    CHECK(read.sky.procedural.sun_curve == 0.3F);
    CHECK(read.sky.procedural.sky_curve == 0.15F);
    CHECK_FALSE(read.sky.procedural.use_debanding);
    CHECK(read.sky_texture == "clouds.png");
    CHECK(read.sky_filter == render::Filter::Linear);

    scene.world.ecs().emplace<world::SkyScattering>(
        env, world::SkyScattering{.turbidity = 4.0F, .night_sky = "stars.png"});
    read = scene3d::environment(scene.world, clear);
    CHECK(read.sky.kind == render::SkyKind::Procedural);
    REQUIRE(read.problems.size() == 1);
    CHECK(read.problems[0].path == "/components/SkyScattering");
    scene.world.ecs().remove<world::SkyGradient>(env);
    read = scene3d::environment(scene.world, clear);
    CHECK(read.problems.empty());
    CHECK(read.sky.kind == render::SkyKind::Physical);
    CHECK(read.sky.physical.turbidity == 4.0F);
    CHECK(read.sky_texture == "stars.png");
    CHECK(read.sky_texture_field == "/components/SkyScattering/night_sky");
    scene.world.ecs().remove<world::SkyScattering>(env);
    scene.world.ecs().emplace<world::SkyPanorama>(
        env,
        world::SkyPanorama{.panorama = "view.png", .filter = false, .energy_multiplier = 0.5F});
    read = scene3d::environment(scene.world, clear);
    CHECK(read.sky.kind == render::SkyKind::Panorama);
    CHECK(read.sky.panorama.energy_multiplier == 0.5F);
    CHECK(read.sky_filter == render::Filter::Nearest);
    CHECK(read.sky_texture_field == "/components/SkyPanorama/panorama");
    scene.world.ecs().emplace<world::SkyAtmosphere>(
        env, world::SkyAtmosphere{.altitude = 2.0F, .mie_anisotropy = 0.7F});
    scene.world.ecs().emplace<world::VolumetricClouds>(
        env, world::VolumetricClouds{.coverage = 0.3F, .wind = {4.0F, -2.0F}, .steps = 500});
    read = scene3d::environment(scene.world, clear);
    CHECK(read.sky.kind == render::SkyKind::Atmosphere);
    CHECK(read.sky.atmosphere.altitude == 2.0F);
    CHECK(read.sky.atmosphere.mie_anisotropy == 0.7F);
    REQUIRE(read.problems.size() == 1);
    CHECK(read.problems[0].path == "/components/SkyPanorama");
    CHECK(read.sky.clouds.enabled);
    CHECK(read.sky.clouds.coverage == 0.3F);
    CHECK(read.sky.clouds.wind == std::array<float, 2>{4.0F, -2.0F});
    CHECK(read.sky.clouds.steps == 128);
    scene.world.ecs().remove<world::SkyAtmosphere>(env);
    scene.world.ecs().remove<world::VolumetricClouds>(env);

    auto& settings = scene.world.ecs().get<world::Environment3D>(env);
    CHECK_FALSE(read.fog.enabled);
    settings.fog_enabled = true;
    settings.fog_mode = "depth";
    settings.fog_light_color = {1.0F, 0.0F, 0.0F, 1.0F};
    settings.fog_density = 0.5F;
    settings.fog_depth_end = 0.0F;
    settings.fog_sky_affect = 0.25F;
    read = scene3d::environment(scene.world, clear);
    CHECK(read.fog == render::Fog3D{.enabled = true,
                                    .depth = true,
                                    .light_color = {1.0F, 0.0F, 0.0F},
                                    .density = 0.5F,
                                    .sky_affect = 0.25F,
                                    .depth_end = 0.0F});
    settings.background_mode = "color";
    settings.background_color = {0.0F, 0.5F, 0.0F, 1.0F};
    read = scene3d::environment(scene.world, clear);
    CHECK(read.sky.kind == render::SkyKind::Color);
    CHECK(read.sky.color == std::array<float, 3>{0.0F, 1.0F, 0.0F});
    CHECK(read.sky.energy == 2.0F);
    CHECK(read.sky_texture.empty());
    settings.fog_enabled = false;
    CHECK(scene3d::environment(scene.world, clear).sky.kind == render::SkyKind::None);

    std::vector<scene3d::Problem> problems;
    world::Surface3D clear_of_fog;
    clear_of_fog.disable_fog = true;
    CHECK(scene3d::material(clear_of_fog, nullptr, problems).disable_fog);

    struct SeenRequest {
        std::string path;
        render::Filter filter = render::Filter::Linear;
        bool mipmaps = false;
        std::uint8_t max_anisotropy = 1;
        bool srgb = false;
        render::MipMode mip_mode = render::MipMode::Srgb;
    };
    std::vector<SeenRequest> requests;
    const scene3d::TextureSource recorder =
        [&](const std::string& path, render::Filter filter, bool mipmaps,
            std::uint8_t max_anisotropy, bool srgb,
            render::MipMode mip_mode) -> slash::Result<scene3d::SourceTexture> {
        requests.push_back({path, filter, mipmaps, max_anisotropy, srgb, mip_mode});
        return scene3d::SourceTexture{
            .id = static_cast<render::TextureId>(requests.size()), .width = 4, .height = 4};
    };
    for (const char* mode : {"linear_with_mipmaps", "linear", "nearest_with_mipmaps", "nearest"}) {
        world::Surface3D surface;
        surface.albedo_texture = "tex.png";
        surface.filter = mode;
        (void)scene3d::material(surface, recorder, problems, entt::null, 8);
    }
    REQUIRE(requests.size() == 4);
    CHECK(requests[0].filter == render::Filter::Linear);
    CHECK(requests[0].mipmaps);
    CHECK(requests[0].max_anisotropy == 8);
    CHECK(requests[0].srgb);
    CHECK(requests[0].mip_mode == render::MipMode::Srgb);
    CHECK(requests[1].filter == render::Filter::Linear);
    CHECK_FALSE(requests[1].mipmaps);
    CHECK(requests[1].max_anisotropy == 1);
    CHECK(requests[1].srgb);
    CHECK(requests[2].filter == render::Filter::Nearest);
    CHECK(requests[2].mipmaps);
    CHECK(requests[2].max_anisotropy == 1);
    CHECK(requests[2].srgb);
    CHECK(requests[3].filter == render::Filter::Nearest);
    CHECK_FALSE(requests[3].mipmaps);
    CHECK(requests[3].max_anisotropy == 1);
    CHECK(requests[3].srgb);

    requests.clear();
    world::Surface3D channels;
    channels.albedo_texture = "albedo.png";
    channels.emission_enabled = true;
    channels.emission_texture = "emission.png";
    channels.metallic_texture = "metallic.png";
    channels.roughness_texture = "roughness.png";
    channels.normal_enabled = true;
    channels.normal_texture = "normal.png";
    (void)scene3d::material(channels, recorder, problems, entt::null, 8);
    REQUIRE(requests.size() == 5);
    CHECK(requests[0].path == "albedo.png");
    CHECK(requests[0].srgb);
    CHECK(requests[0].mip_mode == render::MipMode::Srgb);
    CHECK(requests[1].path == "metallic.png");
    CHECK_FALSE(requests[1].srgb);
    CHECK(requests[1].mip_mode == render::MipMode::Linear);
    CHECK(requests[2].path == "roughness.png");
    CHECK_FALSE(requests[2].srgb);
    CHECK(requests[2].mip_mode == render::MipMode::Linear);
    CHECK(requests[3].path == "emission.png");
    CHECK(requests[3].srgb);
    CHECK(requests[3].mip_mode == render::MipMode::Srgb);
    CHECK(requests[4].path == "normal.png");
    CHECK_FALSE(requests[4].srgb);
    CHECK(requests[4].mip_mode == render::MipMode::Normal);

    Scene suns;
    suns.create("sun", R"({"Transform3D": {"rotation": [-1.5707964, 0, 0]},
        "SunLight3D": {"light_color": [1, 0.5, 0, 1], "light_energy": 3,
                               "light_angular_distance": 2, "sky_mode": "sky_only"}})");
    suns.create("lamp", R"({"Transform3D": {}, "SunLight3D": {"sky_mode": "light_only"}})");
    suns.create("hidden", R"({"Transform3D": {"visible": false}, "SunLight3D": {}})");
    for (int i = 0; i < 4; ++i) {
        suns.create("moon" + std::to_string(i),
                    R"({"Transform3D": {}, "SunLight3D": {"light_negative": true}})");
    }
    world::Tree3D tree(suns.world);
    const auto global = [&](entt::entity entity) { return tree.global(entity); };
    const auto shown = scene3d::sky_lights(suns.world, tree, global);
    REQUIRE(shown.size() == render::kMaxSkyLights);
    CHECK(near(vec(shown[0].direction), {0.0F, -1.0F, 0.0F}));
    CHECK(shown[0].color == std::array<float, 3>{1.0F, 0.5F, 0.0F});
    CHECK(shown[0].energy == 3.0F);
    CHECK(shown[0].angular_distance == 2.0F);
    CHECK(shown[1].energy == -1.0F);
    const auto lit = scene3d::lights(suns.world, tree, global);
    REQUIRE(lit.size() == 5);
    CHECK(lit[0].direction == std::array<float, 3>{0.0F, 0.0F, -1.0F});
}

TEST_CASE("camera attributes expose the 3D world") {
    Scene scene;
    const render::Color clear{.r = 0.1F, .g = 0.2F, .b = 0.3F, .a = 1.0F};
    const entt::entity camera = scene.create("camera", R"({"Transform3D": {}, "Camera3D": {}})");
    CHECK((scene3d::camera_attributes(scene.world, camera) == entt::null));
    scene3d::Environment read = scene3d::environment(scene.world, clear, camera);
    CHECK((read.attributes == entt::null));
    CHECK(read.exposure == 1.0F);
    CHECK_FALSE(read.post.auto_exposure);

    const entt::entity env = scene.create("env", R"({"Environment3D": {
        "background_mode": "color", "background_color": [0.5, 0.25, 1, 1],
        "background_energy_multiplier": 2},
        "CameraLens": {"exposure_multiplier": 0.5, "auto_exposure_enabled": true,
                                      "auto_exposure_scale": 0.2,
                                      "auto_exposure_max_sensitivity": 1600}})");
    CHECK((scene3d::camera_attributes(scene.world, camera) == env));
    read = scene3d::environment(scene.world, clear, camera);
    CHECK((read.attributes == env));
    CHECK(read.exposure == 0.5F);
    CHECK(read.background.r == 0.5F);
    CHECK(read.background.g == 0.25F);
    CHECK(read.background.b == 1.0F);
    CHECK(read.sky.energy == 1.0F);
    CHECK(read.ambient == std::array<float, 3>{0.5F, 0.25F, 1.0F});
    CHECK(read.ambient_energy == 2.0F);
    CHECK(read.post.auto_exposure);
    CHECK(read.post.auto_exposure_scale == 0.2F);
    CHECK(read.post.auto_exposure_min == 0.0F);
    CHECK(read.post.auto_exposure_max == 2.0F);
    CHECK((scene3d::environment(scene.world, clear).attributes == env));
    auto& settings = scene.world.ecs().get<world::Environment3D>(env);
    settings.fog_enabled = true;
    read = scene3d::environment(scene.world, clear, camera);
    CHECK(read.sky.kind == render::SkyKind::Color);
    CHECK(read.sky.color == std::array<float, 3>{0.5F, 0.25F, 1.0F});
    CHECK(read.sky.energy == 1.0F);
    settings.fog_enabled = false;

    scene.world.ecs().emplace<world::CameraLens>(camera,
                                                 world::CameraLens{.exposure_sensitivity = 200.0F,
                                                                   .exposure_multiplier = 2.0F,
                                                                   .auto_exposure_enabled = true});
    CHECK((scene3d::camera_attributes(scene.world, camera) == camera));
    read = scene3d::environment(scene.world, clear, camera);
    CHECK(read.background.r == 2.0F);
    CHECK(read.post.auto_exposure_max == 0.5F);
    CHECK(read.problems.empty());
    scene.world.ecs().get<world::CameraLens>(camera).exposure_sensitivity = 0.0F;
    read = scene3d::environment(scene.world, clear, camera);
    CHECK_FALSE(read.post.auto_exposure);
    REQUIRE(read.problems.size() == 1);
    CHECK(read.problems[0].path == "/components/CameraLens/exposure_sensitivity");

    scene.world.ecs().get<world::CameraLens>(camera).exposure_sensitivity = 100.0F;
    scene.create("lamp", R"({"Transform3D": {}, "PointLight3D": {"light_energy": 3}})");
    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr);
    auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 1.0);
    REQUIRE(frame.has_value());
    REQUIRE(frame->scene.lights.size() == 1);
    CHECK(frame->scene.lights[0].energy == 6.0F);

    CHECK(frame->scene.post.auto_exposure_adjust == 0.0F);
    const std::uint64_t first = frame->scene.post.auto_exposure_version;
    CHECK(first != 0);
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 1.5);
    CHECK(frame->scene.post.auto_exposure_version == first);
    CHECK(frame->scene.post.auto_exposure_adjust == 0.25F);
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 1.0);
    const std::uint64_t back = frame->scene.post.auto_exposure_version;
    CHECK(back != first);
    CHECK(frame->scene.post.auto_exposure_adjust == 0.0F);
    scene.world.ecs().remove<world::CameraLens>(camera);
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 2.0);
    CHECK(frame->scene.post.auto_exposure_version != back);
    CHECK(frame->scene.post.auto_exposure_max == 2.0F);
    const std::uint64_t environment = frame->scene.post.auto_exposure_version;
    scene.world.ecs().get<world::CameraLens>(env).auto_exposure_enabled = false;
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 3.0);
    CHECK_FALSE(frame->scene.post.auto_exposure);
    scene.world.ecs().get<world::CameraLens>(env).auto_exposure_enabled = true;
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 4.0);
    CHECK(frame->scene.post.auto_exposure_version != environment);
}

TEST_CASE("camera attributes blur near and far") {
    Scene scene;
    const entt::entity camera = scene.create("camera", R"({"Transform3D": {}, "Camera3D": {},
        "CameraLens": {"dof_blur_far_enabled": true, "dof_blur_far_distance": 6,
            "dof_blur_far_transition": -1, "dof_blur_near_enabled": true,
            "dof_blur_near_distance": 1.5, "dof_blur_near_transition": 0.5,
            "dof_blur_amount": 0.3}})");
    const scene3d::Environment read = scene3d::environment(scene.world, {}, camera);
    CHECK(read.post.dof_far);
    CHECK(read.post.dof_far_distance == 6.0F);
    CHECK(read.post.dof_far_transition == -1.0F);
    CHECK(read.post.dof_near);
    CHECK(read.post.dof_near_distance == 1.5F);
    CHECK(read.post.dof_near_transition == 0.5F);
    CHECK(read.post.dof_amount == 0.3F);
    CHECK_FALSE(read.post.auto_exposure);
    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr);
    const render::DepthOfFieldSettings settings{.bokeh_shape = render::BokehShape::Circle,
                                                .bokeh_quality = render::BokehQuality::High,
                                                .use_jitter = true};
    auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 3.25, settings);
    REQUIRE(frame.has_value());
    CHECK(frame->scene.post.depth_of_field == settings);
    CHECK(frame->scene.post.dof_jitter_seed == 250.0F);
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 3.25);
    CHECK(frame->scene.post.depth_of_field == render::DepthOfFieldSettings{});
    CHECK(frame->scene.post.dof_jitter_seed == 0.0F);
}

TEST_CASE("camera attributes carry the lens effects, and film grain changes each tick") {
    Scene scene;
    const entt::entity camera = scene.create("camera", R"({"Transform3D": {}, "Camera3D": {},
        "CameraLens": {"chromatic_aberration": 0.02, "lens_flare": 0.5, "lens_flare_ghosts": 6,
            "lens_flare_dispersal": 0.4, "lens_flare_halo": 0.3, "vignette": 0.25,
            "film_grain": 0.1}})");
    scene3d::Environment read = scene3d::environment(scene.world, {}, camera);
    CHECK(read.post.chromatic_aberration == 0.02F);
    CHECK(read.post.lens_flare == 0.5F);
    CHECK(read.post.lens_flare_ghosts == 6);
    CHECK(read.post.lens_flare_dispersal == 0.4F);
    CHECK(read.post.lens_flare_halo == 0.3F);
    CHECK(read.post.vignette == 0.25F);
    CHECK(read.post.film_grain == 0.1F);
    REQUIRE(read.problems.size() == 1);
    CHECK(read.problems[0].path == "/components/CameraLens/lens_flare");
    scene.create("env", R"({"Environment3D": {"glow_enabled": true}})");
    read = scene3d::environment(scene.world, {}, camera);
    CHECK(read.problems.empty());
    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr);
    auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 2.0);
    REQUIRE(frame.has_value());
    CHECK(frame->scene.post.film_grain_seed == 120);
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 2.5);
    CHECK(frame->scene.post.film_grain_seed == 150);
}

TEST_CASE("a captured frame blurs what is past dof_blur_far_distance") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    const entt::entity env = scene.create("env", R"({"Environment3D": {
        "background_mode": "color", "background_color": [0, 0, 0, 1]}})");
    scene.create("cube", R"({"Transform3D": {}, "Model3D": {}, "BoxGeometry": {},
        "Surface3D": {"albedo_color": [0, 0, 0, 1], "emission_enabled": true,
        "emission": [1, 0, 0, 1]}})");
    const auto row = [&] {
        const auto captured = canvas::capture(scene.world, scene.assets, {});
        REQUIRE(captured.ok());
        std::array<int, 64> red{};
        for (std::uint32_t x = 0; x < red.size(); ++x) {
            red.at(x) = pixel(captured.value().image, x, 32)[0];
        }
        return red;
    };
    const std::array<int, 64> sharp = row();
    std::size_t edge = 32;
    while (edge < 63 && sharp.at(edge) > 0) {
        ++edge;
    }
    REQUIRE(sharp.at(edge - 1) == 255);
    REQUIRE(sharp.at(edge + 2) == 0);
    scene.world.ecs().emplace<world::CameraLens>(
        env, world::CameraLens{.dof_blur_far_enabled = true,
                               .dof_blur_far_distance = 1.0F,
                               .dof_blur_far_transition = 1.0F});
    const std::array<int, 64> blurred = row();
    CHECK(blurred.at(edge - 1) < 255);
    CHECK(blurred.at(edge + 2) > 0);
    scene.world.ecs().get<world::CameraLens>(env).dof_blur_far_distance = 5.0F;
    const std::array<int, 64> behind = row();
    for (std::size_t x = 32; x < edge; ++x) {
        CHECK(behind.at(x) == sharp.at(x));
    }
    CHECK(behind.at(edge + 2) < blurred.at(edge + 2));
}

TEST_CASE("the Environment3D's SSAO fields and the project's settings reach the frame") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {}, "Camera3D": {}})");
    scene.create("env", R"({"Environment3D": {"ssao_enabled": true, "ssao_radius": 2,
        "ssao_intensity": 3, "ssao_power": 2, "ssao_detail": 1, "ssao_horizon": 0.1,
        "ssao_sharpness": 0.5, "ssao_light_affect": 0.25, "ssao_ao_channel_affect": 0.5}})");
    const scene3d::Environment read = scene3d::environment(scene.world, {});
    CHECK(read.ssao == render::Ssao3D{.enabled = true,
                                      .radius = 2.0F,
                                      .intensity = 3.0F,
                                      .power = 2.0F,
                                      .detail = 1.0F,
                                      .horizon = 0.1F,
                                      .sharpness = 0.5F,
                                      .light_affect = 0.25F,
                                      .ao_channel_affect = 0.5F});
    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr);
    const render::SsaoSettings settings{
        .quality = render::SsaoQuality::Ultra, .half_size = false, .blur_passes = 4};
    auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, settings);
    REQUIRE(frame.has_value());
    CHECK(frame->scene.ssao.enabled);
    CHECK(frame->scene.ssao.radius == 2.0F);
    CHECK(frame->scene.ssao.settings == settings);
    scene.world.ecs().get<world::Environment3D>(scene.world.find("env")).ssao_enabled = false;
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, settings);
    CHECK_FALSE(frame->scene.ssao.enabled);
}

TEST_CASE("a captured frame darkens a wall where a slab stands against it, with SSAO") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    const entt::entity env = scene.create("env", R"({"Environment3D": {
        "background_mode": "color", "background_color": [0, 0, 0, 1],
        "ambient_light_source": "color", "ambient_light_color": [1, 1, 1, 1],
        "ambient_light_energy": 0.5}})");
    scene.create("wall", R"({"Transform3D": {"position": [0, 0, -1]}, "Model3D": {},
        "BoxGeometry": {"size": [8, 8, 0.2]}, "Surface3D": {}})");
    scene.create("slab", R"({"Transform3D": {"position": [0, 0, -0.75]}, "Model3D": {},
        "BoxGeometry": {"size": [1, 1, 0.3]},
        "Surface3D": {"albedo_color": [0.5, 0.5, 0.5, 1]}})");
    const auto row = [&] {
        const auto captured = canvas::capture(scene.world, scene.assets, {});
        REQUIRE(captured.ok());
        std::array<int, 64> red{};
        for (std::uint32_t x = 0; x < red.size(); ++x) {
            red.at(x) = pixel(captured.value().image, x, 32)[0];
        }
        return red;
    };
    const std::array<int, 64> plain = row();
    std::size_t edge = 32;
    while (edge < 60 && plain.at(edge) == plain.at(32)) {
        ++edge;
    }
    REQUIRE(plain.at(edge) > plain.at(32));
    scene.world.ecs().get<world::Environment3D>(env).ssao_enabled = true;
    const std::array<int, 64> occluded = row();
    CHECK(occluded.at(edge + 1) < plain.at(edge + 1) - 4);
    CHECK(occluded.at(62) >= plain.at(62) - 2);
}

TEST_CASE("a path-traced capture shades a wall darker where a slab stands against it") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    scene.create("env", R"({"Environment3D": {
        "background_mode": "color", "background_color": [0, 0, 0, 1],
        "ambient_light_source": "color", "ambient_light_color": [1, 1, 1, 1],
        "ambient_light_energy": 0.5}})");
    scene.create("wall", R"({"Transform3D": {"position": [0, 0, -1]}, "Model3D": {},
        "BoxGeometry": {"size": [8, 8, 0.2]}, "Surface3D": {}})");
    scene.create("slab", R"({"Transform3D": {"position": [0, 0, -0.75]}, "Model3D": {},
        "BoxGeometry": {"size": [1, 1, 0.3]},
        "Surface3D": {"albedo_color": [0.5, 0.5, 0.5, 1]}})");
    canvas::CaptureOptions options;
    options.path_trace = render::PathTrace3D{.samples = 32, .bounces = 2};
    const auto captured = canvas::capture(scene.world, scene.assets, options);
    REQUIRE(captured.ok());
    CHECK(captured.value().path_samples == 32);
    const auto red = [&](std::uint32_t x) { return pixel(captured.value().image, x, 32)[0]; };
    std::uint32_t edge = 32;
    while (edge < 60 && std::abs(red(edge) - red(32)) < 8) {
        ++edge;
    }
    REQUIRE(edge < 60);
    CHECK(red(edge + 1) + 10 < red(63));
    const auto drawn = canvas::capture(scene.world, scene.assets, {});
    REQUIRE(drawn.ok());
    CHECK(drawn.value().path_samples == 0);
}

TEST_CASE("the Environment3D's SSR fields and the project's settings reach the frame") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {}, "Camera3D": {}})");
    scene.create("env", R"({"Environment3D": {"ssr_enabled": true, "ssr_max_steps": 32,
        "ssr_fade_in": 0.5, "ssr_fade_out": 3, "ssr_depth_tolerance": 0.25}})");
    const scene3d::Environment read = scene3d::environment(scene.world, {});
    CHECK(read.ssr == render::Ssr3D{.enabled = true,
                                    .max_steps = 32,
                                    .fade_in = 0.5F,
                                    .fade_out = 3.0F,
                                    .depth_tolerance = 0.25F});
    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr);
    const render::SsrSettings settings{.half_size = false};
    auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, {}, settings);
    REQUIRE(frame.has_value());
    CHECK(frame->scene.ssr.enabled);
    CHECK(frame->scene.ssr.max_steps == 32);
    CHECK(frame->scene.ssr.settings == settings);
    scene.world.ecs().get<world::Environment3D>(scene.world.find("env")).ssr_enabled = false;
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, {}, settings);
    CHECK_FALSE(frame->scene.ssr.enabled);
}

TEST_CASE("a captured frame reflects a glowing cube in a polished floor, with SSR") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {"position": [0, 1, 3], "rotation": [-0.3, 0, 0]},
        "Camera3D": {}})");
    const entt::entity env = scene.create("env", R"({"Environment3D": {
        "background_mode": "color", "background_color": [0, 0, 0, 1],
        "ambient_light_source": "color", "ambient_light_color": [1, 1, 1, 1],
        "ambient_light_energy": 0.3}})");
    scene.create("floor", R"({"Transform3D": {"position": [0, -0.1, 0]}, "Model3D": {},
        "BoxGeometry": {"size": [8, 0.2, 8]},
        "Surface3D": {"metallic": 1, "roughness": 0.05}})");
    scene.create("cube", R"({"Transform3D": {"position": [0, 0.5, -1]}, "Model3D": {},
        "BoxGeometry": {}, "Surface3D": {"albedo_color": [0, 0, 0, 1],
        "emission_enabled": true, "emission": [1, 0, 0, 1]}})");
    const auto column = [&] {
        const auto captured = canvas::capture(scene.world, scene.assets, {});
        REQUIRE(captured.ok());
        std::array<int, 64> red{};
        for (std::uint32_t y = 0; y < red.size(); ++y) {
            red.at(y) = pixel(captured.value().image, 32, y)[0];
        }
        return red;
    };
    const std::array<int, 64> plain = column();
    std::size_t edge = 63;
    while (edge > 0 && plain.at(edge) < 200) {
        --edge;
    }
    REQUIRE(edge > 16);
    REQUIRE(edge < 56);
    scene.world.ecs().get<world::Environment3D>(env).ssr_enabled = true;
    const std::array<int, 64> reflected = column();
    CHECK(reflected.at(edge + 3) > plain.at(edge + 3) + 40);
    CHECK(reflected.at(edge - 2) == plain.at(edge - 2));
}

TEST_CASE("ReflectionProbes reach the frame largest first, with cubes in one atlas") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {}, "Camera3D": {}})");
    scene.create("small", R"({"Transform3D": {"position": [1, 2, 3]},
        "ReflectionProbe": {"size": [2, 2, 2], "intensity": 0.5, "box_projection": true,
        "ambient_mode": "color", "ambient_color": [1, 0, 0, 1], "ambient_color_energy": 2}})");
    scene.create("large", R"({"Transform3D": {"rotation": [0, 1.5708, 0], "scale": [2, 2, 2]},
        "ReflectionProbe": {"size": [10, 4, 10], "origin_offset": [0, 1, 0],
        "blend_distance": 2, "reflection_mask": 3}})");
    const entt::entity hidden =
        scene.create("hidden", R"({"Transform3D": {"visible": false}, "ReflectionProbe": {}})");
    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr);
    auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
    REQUIRE(frame.has_value());
    CHECK(renderer.problems().empty());
    const render::Reflections3D& reflections = frame->scene.reflections;
    CHECK(reflections.atlas != render::TextureId::None);
    REQUIRE(reflections.probes.size() == 2);
    const render::ReflectionProbe3D& large = reflections.probes.at(0);
    const render::ReflectionProbe3D& small = reflections.probes.at(1);
    CHECK(large.size == std::array{10.0F, 4.0F, 10.0F});
    CHECK(large.origin_offset == std::array{0.0F, 1.0F, 0.0F});
    CHECK(large.blend_distance == 2.0F);
    CHECK(large.reflection_mask == 3U);
    CHECK(large.transform.at(0) == doctest::Approx(0.0F).epsilon(0.0001));
    CHECK(large.transform.at(2) == doctest::Approx(-1.0F).epsilon(0.0001));
    CHECK(small.transform.at(12) == 1.0F);
    CHECK(small.transform.at(13) == 2.0F);
    CHECK(small.transform.at(14) == 3.0F);
    CHECK(small.intensity == 0.5F);
    CHECK(small.box_projection);
    CHECK(small.ambient_mode == render::ReflectionAmbient::Color);
    CHECK(small.ambient_color == std::array{1.0F, 0.0F, 0.0F});
    CHECK(small.ambient_color_energy == 2.0F);
    CHECK(large.cube != small.cube);
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, {}, {}, {},
                             render::RenderMethod::Compatibility);
    CHECK(frame->scene.reflections.probes.empty());
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, {}, {},
                             {.reflection_size = 64, .reflection_count = 1});
    REQUIRE(frame->scene.reflections.probes.size() == 1);
    CHECK(frame->scene.reflections.probes.at(0).size == std::array{10.0F, 4.0F, 10.0F});
    scene.world.ecs().get<world::Transform3D>(hidden).visible = true;
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
    CHECK(frame->scene.reflections.probes.size() == 3);
}

TEST_CASE("Decals reach the frame in the clustered renderer, their textures by path") {
    Scene scene;
    std::map<std::string, std::shared_ptr<const render::Image>, std::less<>> images;
    images["red.png"] = std::make_shared<const render::Image>(
        render::Image{.width = 1, .height = 1, .pixels = {255, 0, 0, 255}});
    images["flat.png"] = std::make_shared<const render::Image>(
        render::Image{.width = 1, .height = 1, .pixels = {128, 128, 255, 255}});
    const scene3d::ImageSource source =
        [&images](const std::string& path) -> slash::Result<std::shared_ptr<const render::Image>> {
        const auto it = images.find(path);
        if (it == images.end()) {
            return slash::make_error(slash::ErrorCode::NotFound, "no such file");
        }
        return it->second;
    };
    scene.create("camera", R"({"Transform3D": {}, "Camera3D": {"cull_mask": 3}})");
    scene.create("decal", R"({"Transform3D": {"position": [1, 2, -5]},
        "Decal": {"size": [4, 2, 4], "texture_albedo": "red.png", "texture_normal": "flat.png",
        "emission_energy": 2, "modulate": [1, 0.5, 0.5, 1], "albedo_mix": 0.5,
        "normal_fade": 2, "upper_fade": -1, "lower_fade": 0.5, "distance_fade_enabled": true,
        "distance_fade_begin": 20, "distance_fade_length": 5, "cull_mask": 3, "layers": 2,
        "sorting_offset": 1.5}})");
    const entt::entity hidden = scene.create(
        "hidden", R"({"Transform3D": {"visible": false}, "Decal": {"texture_albedo": "red.png"}})");
    scene.create("masked", R"({"Transform3D": {}, "Decal": {"texture_albedo": "red.png",
        "layers": 4}})");
    const entt::entity missing =
        scene.create("missing", R"({"Transform3D": {}, "Decal": {"texture_albedo": "gone.png"}})");
    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr, {}, {}, {}, source);
    auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, {}, {}, {},
                                  render::RenderMethod::ForwardPlus, false, false, std::nullopt,
                                  render::DecalFilter::Nearest);
    REQUIRE(frame.has_value());
    REQUIRE(renderer.problems().size() == 1);
    CHECK(renderer.problems()[0].entity == missing);
    CHECK(renderer.problems()[0].path == "/components/Decal/texture_albedo");
    CHECK(renderer.problems()[0].message == "no such file");
    const render::Decals3D& decals = frame->scene.decals;
    CHECK(decals.filter == render::DecalFilter::Nearest);
    REQUIRE(decals.decals.size() == 1);
    const render::Decal3D& decal = decals.decals[0];
    CHECK(decal.transform.at(12) == 1.0F);
    CHECK(decal.transform.at(13) == 2.0F);
    CHECK(decal.transform.at(14) == -5.0F);
    CHECK(decal.size == std::array{4.0F, 2.0F, 4.0F});
    CHECK(decal.albedo == images["red.png"]);
    CHECK(decal.normal == images["flat.png"]);
    CHECK(decal.orm == nullptr);
    CHECK(decal.emission == nullptr);
    CHECK(decal.emission_energy == 2.0F);
    CHECK(decal.modulate == std::array{1.0F, 0.5F, 0.5F, 1.0F});
    CHECK(decal.albedo_mix == 0.5F);
    CHECK(decal.normal_fade == 1.0F);
    CHECK(decal.upper_fade == 0.0F);
    CHECK(decal.lower_fade == 0.5F);
    CHECK(decal.distance_fade);
    CHECK(decal.distance_fade_begin == 20.0F);
    CHECK(decal.distance_fade_length == 5.0F);
    CHECK(decal.cull_mask == 3U);
    CHECK(decal.sorting_offset == 1.5F);
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, {}, {}, {},
                             render::RenderMethod::Compatibility);
    CHECK(frame->scene.decals.decals.empty());
    scene.world.ecs().get<world::Transform3D>(hidden).visible = true;
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
    CHECK(frame->scene.decals.decals.size() == 2);
    CHECK(frame->scene.decals.filter == render::DecalFilter::LinearMipmaps);
}

TEST_CASE("decals whose textures overflow the atlas are reported, and those before them kept") {
    Scene scene;
    std::map<std::string, std::shared_ptr<const render::Image>, std::less<>> images;
    const scene3d::ImageSource source =
        [&images](const std::string& path) -> slash::Result<std::shared_ptr<const render::Image>> {
        const auto it = images.find(path);
        if (it == images.end()) {
            return slash::make_error(slash::ErrorCode::NotFound, "no such file");
        }
        return it->second;
    };
    scene.create("camera", R"({"Transform3D": {}, "Camera3D": {}})");
    constexpr std::size_t kDecals = 10;
    constexpr std::uint32_t kWide = 16384;
    for (std::size_t i = 0; i < kDecals; ++i) {
        std::string fields;
        for (const char* field : {"albedo", "normal", "orm", "emission"}) {
            const std::string path = std::to_string(i) + field + ".png";
            images[path] = std::make_shared<const render::Image>(render::Image{
                .width = kWide, .height = 1, .pixels = std::vector<std::uint8_t>(kWide * 4)});
            fields += std::string(fields.empty() ? "" : ", ") + "\"texture_" + field + "\": \"" +
                      path + "\"";
        }
        scene.create("decal" + std::to_string(i),
                     R"({"Transform3D": {}, "Decal": {)" + fields + "}}");
    }
    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr, {}, {}, {}, source);
    const auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
    REQUIRE(frame.has_value());
    const std::size_t kept = frame->scene.decals.decals.size();
    CHECK(kept > 0);
    CHECK(kept < kDecals);
    CHECK(render::check_decals(frame->scene.decals).ok());
    REQUIRE(renderer.problems().size() == kDecals - kept);
    for (const auto& problem : renderer.problems()) {
        CHECK(problem.path == "/components/Decal");
        CHECK(problem.message.find("past the 33554432 it holds") != std::string::npos);
    }
}

TEST_CASE("FogVolumes reach the frame's volumetric fog in the clustered renderer, with their "
          "FogMaterials") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {}, "Camera3D": {"cull_mask": 3}})");
    scene.create("env", R"({"Environment3D": {"volumetric_fog_enabled": true}})");
    scene.create("box", R"({"Transform3D": {"position": [1, 2, -5]},
        "FogVolume": {"size": [4, -1, 2], "layers": 2}})");
    scene.create("glow", R"({"Transform3D": {"position": [0, 0, -8]},
        "FogVolume": {"shape": "ellipsoid"}, "FogVolumeLook": {"density": -0.5,
        "albedo": [1, 0.5, 0.25, 1], "emission": [0, 1, 0, 1], "height_falloff": -2,
        "edge_fade": 0.5}})");
    const entt::entity hidden = scene.create(
        "hidden", R"({"Transform3D": {"visible": false}, "FogVolume": {"shape": "world"}})");
    scene.create("masked", R"({"Transform3D": {}, "FogVolume": {"layers": 4}})");
    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr);
    auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
    REQUIRE(frame.has_value());
    CHECK(renderer.problems().empty());
    const std::vector<render::FogVolume3D>& volumes = frame->scene.volumetric_fog.volumes;
    REQUIRE(volumes.size() == 2);
    CHECK(volumes[0].shape == render::FogVolumeShape::Box);
    CHECK(volumes[0].transform.at(12) == 1.0F);
    CHECK(volumes[0].transform.at(14) == -5.0F);
    CHECK(volumes[0].size == std::array{4.0F, 0.0F, 2.0F});
    CHECK_FALSE(volumes[0].material);
    CHECK(volumes[1].shape == render::FogVolumeShape::Ellipsoid);
    CHECK(volumes[1].material);
    CHECK(volumes[1].density == -0.5F);
    CHECK(volumes[1].albedo == std::array{1.0F, 0.5F, 0.25F});
    CHECK(volumes[1].emission == std::array{0.0F, 1.0F, 0.0F});
    CHECK(volumes[1].height_falloff == 0.0F);
    CHECK(volumes[1].edge_fade == 0.5F);
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, {}, {}, {},
                             render::RenderMethod::Compatibility);
    CHECK(frame->scene.volumetric_fog.volumes.empty());
    scene.world.ecs().get<world::Transform3D>(hidden).visible = true;
    for (int i = 0; i < 31; ++i) {
        scene.create("more" + std::to_string(i), R"({"Transform3D": {}, "FogVolume": {}})");
    }
    frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
    CHECK(frame->scene.volumetric_fog.volumes.size() == render::kMaxFogVolumes);
    REQUIRE(renderer.problems().size() == 2);
    CHECK(renderer.problems()[0].path == "/components/FogVolume");
    CHECK(renderer.problems()[0].message ==
          "a frame draws at most 32 fog volumes; this one is left out");
}

TEST_CASE("a captured frame reflects a glowing cube in a polished floor, with a ReflectionProbe") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {"position": [0, 1, 3], "rotation": [-0.3, 0, 0]},
        "Camera3D": {}})");
    scene.create("env", R"({"Environment3D": {
        "background_mode": "color", "background_color": [0, 0, 0, 1],
        "ambient_light_source": "color", "ambient_light_color": [1, 1, 1, 1],
        "ambient_light_energy": 0.3}})");
    scene.create("floor", R"({"Transform3D": {"position": [0, -0.1, 0]}, "Model3D": {},
        "BoxGeometry": {"size": [8, 0.2, 8]},
        "Surface3D": {"metallic": 1, "roughness": 0.05}})");
    scene.create("cube", R"({"Transform3D": {"position": [0, 0.5, -1]}, "Model3D": {},
        "BoxGeometry": {}, "Surface3D": {"albedo_color": [0, 0, 0, 1],
        "emission_enabled": true, "emission": [1, 0, 0, 1]}})");
    const auto column = [&] {
        const auto captured = canvas::capture(scene.world, scene.assets, {});
        REQUIRE(captured.ok());
        std::array<int, 64> red{};
        for (std::uint32_t y = 0; y < red.size(); ++y) {
            red.at(y) = pixel(captured.value().image, 32, y)[0];
        }
        return red;
    };
    const std::array<int, 64> plain = column();
    std::size_t edge = 63;
    while (edge > 0 && plain.at(edge) < 200) {
        --edge;
    }
    REQUIRE(edge > 16);
    REQUIRE(edge < 56);
    const entt::entity probe = scene.create("probe", R"({"Transform3D":
        {"position": [0, 0.5, 0]}, "ReflectionProbe": {"size": [8, 4, 8]}})");
    const std::array<int, 64> reflected = column();
    CHECK(reflected.at(edge + 3) > plain.at(edge + 3) + 20);
    CHECK(std::abs(reflected.at(edge - 2) - plain.at(edge - 2)) <= 2);
    scene.world.ecs().get<world::ReflectionProbe>(probe).reflection_mask = 2;
    CHECK(column() == plain);
}

TEST_CASE("a captured frame adapts to the 3D world's brightness over game time") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    const entt::entity env = scene.create("env", R"({"Environment3D": {
        "background_mode": "color", "background_color": [0, 0, 0, 1]}})");
    const entt::entity cube = scene.create("cube", R"({"Transform3D": {}, "Model3D": {},
        "BoxGeometry": {}, "Surface3D": {"albedo_color": [0, 0, 0, 1],
        "emission_enabled": true, "emission": [1, 0, 0, 1],
        "emission_energy_multiplier": 0.2}})");
    const auto red = [&](double time) {
        const auto captured = canvas::capture(scene.world, scene.assets, {.time = time});
        REQUIRE(captured.ok());
        return int{pixel(captured.value().image, 32, 32)[0]};
    };
    CHECK(std::abs(red(0.0) - 124) <= 1);
    scene.world.ecs().emplace<world::CameraLens>(env,
                                                 world::CameraLens{.exposure_multiplier = 2.0F});
    CHECK(std::abs(red(0.0) - 170) <= 1);

    auto& attributes = scene.world.ecs().get<world::CameraLens>(env);
    attributes.auto_exposure_enabled = true;
    attributes.auto_exposure_scale = 0.02F;
    attributes.auto_exposure_max_sensitivity = 80000.0F;
    const int adapted = red(0.0);
    CHECK(adapted != 170);
    scene.world.ecs().get<world::Surface3D>(cube).emission_energy_multiplier = 2.0F;
    CHECK(red(0.0) == 255);
    const int most = red(1.8);
    CHECK(most < 255);
    CHECK(most > adapted);
    CHECK(std::abs(red(3.8) - adapted) <= 1);
}

TEST_CASE("the sky lights and is reflected in meshes by the Environment3D's sources") {
    Scene scene;
    const render::Color clear{.r = 0.1F, .g = 0.2F, .b = 0.3F, .a = 1.0F};
    const entt::entity env =
        scene.create("env", R"({"Environment3D": {"background_mode": "sky"}})");
    scene3d::Environment read = scene3d::environment(scene.world, clear);
    CHECK(read.radiance == render::Radiance3D{.kind = render::SkyKind::Procedural,
                                              .ambient = true,
                                              .reflections = true});
    CHECK(read.sky_material == render::SkyKind::Procedural);
    auto& settings = scene.world.ecs().get<world::Environment3D>(env);
    settings.ambient_light_source = "color";
    read = scene3d::environment(scene.world, clear);
    CHECK(read.radiance ==
          render::Radiance3D{.kind = render::SkyKind::Procedural, .reflections = true});
    settings.ambient_light_source = "disabled";
    settings.reflected_light_source = "disabled";
    read = scene3d::environment(scene.world, clear);
    CHECK(read.radiance == render::Radiance3D{});
    CHECK(read.ambient == std::array<float, 3>{0.0F, 0.0F, 0.0F});
    CHECK(read.sky.kind == render::SkyKind::Procedural);

    settings.background_mode = "color";
    settings.ambient_light_source = "sky";
    settings.ambient_light_color = {1.0F, 0.0F, 0.0F, 1.0F};
    settings.ambient_light_sky_contribution = 0.25F;
    settings.sky_radiance_size = 64;
    scene.world.ecs().emplace<world::SkyScattering>(env,
                                                    world::SkyScattering{.night_sky = "stars.png"});
    read = scene3d::environment(scene.world, clear);
    CHECK(read.sky.kind == render::SkyKind::None);
    CHECK(read.sky_material == render::SkyKind::Physical);
    CHECK(read.radiance == render::Radiance3D{.kind = render::SkyKind::Physical,
                                              .size = 64,
                                              .ambient = true,
                                              .ambient_mix = 0.25F});
    CHECK(read.ambient == std::array<float, 3>{1.0F, 0.0F, 0.0F});
    CHECK(read.sky_texture == "stars.png");
    CHECK(read.problems.empty());
    settings.fog_enabled = true;
    settings.reflected_light_source = "sky";
    read = scene3d::environment(scene.world, clear);
    CHECK(read.sky.kind == render::SkyKind::Color);
    CHECK(read.radiance.reflections);

    settings.sky_radiance_size = 100;
    read = scene3d::environment(scene.world, clear);
    REQUIRE(read.problems.size() == 1);
    CHECK(read.problems[0].path == "/components/Environment3D/sky_radiance_size");
    CHECK(read.radiance.size == 256);
}

TEST_CASE("a sky behind nothing lights the meshes it surrounds, its texture by path") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    scene.create("box", R"({"Transform3D": {}, "Model3D": {}, "BoxGeometry": {}})");
    scene.create("env", R"({"Environment3D": {"background_mode": "color",
        "ambient_light_source": "sky"}, "SkyPanorama": {"panorama": "view.png"}})");
    const auto device = render::create_software_device();
    const auto draw = [&](canvas::FrameContents& contents) {
        canvas::CanvasRenderer renderer(*device, scene.assets);
        auto target = device->create_texture({.width = 64, .height = 64, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasOptions options;
        options.target = target.value();
        options.width = 64.0F;
        options.height = 64.0F;
        options.contents = &contents;
        REQUIRE(renderer.draw(scene.world, options).ok());
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        device->destroy_texture(target.value());
        return std::pair{pixel(image.value(), 32, 32), pixel(image.value(), 2, 2)};
    };
    canvas::FrameContents contents;
    auto [box, background] = draw(contents);
    CHECK(box == Rgba{0, 0, 0, 255});
    REQUIRE(contents.problems.size() == 1);
    CHECK(contents.problems[0].path == "/components/SkyPanorama/panorama");
    const render::Image green{.width = 2, .height = 1, .pixels = {0, 255, 0, 255, 0, 255, 0, 255}};
    scene.files.files["view.png"] = render::encode_png(green).value();
    contents = {};
    std::tie(box, background) = draw(contents);
    CHECK(contents.problems.empty());
    CHECK(box[0] == 0);
    CHECK(box[1] > 200);
    CHECK(box[2] == 0);
    CHECK(background == Rgba{0, 0, 0, 255});
}

TEST_CASE("skies and fog draw behind and over the 3D world, their textures by path") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    const entt::entity env = scene.create("env", R"({"Environment3D": {
        "background_mode": "color", "background_color": [0, 0, 1, 1], "fog_enabled": true}})");
    const auto device = render::create_software_device();
    const auto draw = [&](canvas::FrameContents& contents) {
        canvas::CanvasRenderer renderer(*device, scene.assets);
        auto target = device->create_texture({.width = 64, .height = 64, .render_target = true});
        REQUIRE(target.ok());
        canvas::CanvasOptions options;
        options.target = target.value();
        options.width = 64.0F;
        options.height = 64.0F;
        options.contents = &contents;
        REQUIRE(renderer.draw(scene.world, options).ok());
        auto image = device->read_texture(target.value());
        REQUIRE(image.ok());
        device->destroy_texture(target.value());
        return pixel(image.value(), 32, 32);
    };
    canvas::FrameContents contents;
    Rgba middle = draw(contents);
    CHECK(std::abs(int{middle[0]} - 132) <= 1);
    CHECK(std::abs(int{middle[1]} - 141) <= 1);
    CHECK(std::abs(int{middle[2]} - 155) <= 1);
    CHECK(contents.problems.empty());

    auto& settings = scene.world.ecs().get<world::Environment3D>(env);
    settings.background_mode = "sky";
    settings.fog_enabled = false;
    scene.world.ecs().emplace<world::SkyPanorama>(env, world::SkyPanorama{.panorama = "view.png"});
    contents = {};
    CHECK(draw(contents) == Rgba{0, 0, 0, 255});
    REQUIRE(contents.problems.size() == 1);
    CHECK(contents.problems[0].path == "/components/SkyPanorama/panorama");
    const render::Image green{.width = 2, .height = 1, .pixels = {0, 255, 0, 255, 0, 255, 0, 255}};
    scene.files.files["view.png"] = render::encode_png(green).value();
    contents = {};
    CHECK(draw(contents) == Rgba{0, 255, 0, 255});
    CHECK(contents.problems.empty());
}

TEST_CASE("project.json's rendering.renderer picks how 3D meshes are lit") {
    json::Value project = parse(R"({"format": 1, "name": "Lamps", "version": "1.0.0",
        "main_scene": "main.scene.json", "rendering": {"renderer": "compatibility"}})");
    CHECK(slash::runtime::validate_project(project).empty());
    CHECK(slash::runtime::parse_project(project).value().rendering_method ==
          render::RenderMethod::Compatibility);
    project["rendering"] = json::Object{};
    CHECK(slash::runtime::parse_project(project).value().rendering_method ==
          render::RenderMethod::ForwardPlus);
    project["rendering"]["renderer"] = "mobile";
    const auto errors = slash::runtime::validate_project(project);
    REQUIRE(errors.size() == 1);
    CHECK(errors.front().path == "/rendering/renderer");
    CHECK(render::parse_render_method("clustered") == render::RenderMethod::ForwardPlus);
    CHECK(render::parse_render_method("compatibility") == render::RenderMethod::Compatibility);
    CHECK(render::parse_render_method("forward_plus") == render::RenderMethod::ForwardPlus);
    CHECK(render::parse_render_method("gl_compatibility") == render::RenderMethod::Compatibility);
    project["rendering"]["renderer"] = "gl_compatibility";
    CHECK(slash::runtime::validate_project(project).empty());
    CHECK(slash::runtime::parse_project(project).value().rendering_method ==
          render::RenderMethod::Compatibility);
    CHECK_FALSE(render::parse_render_method("forward").has_value());
}

TEST_CASE("project.json's rendering.shadows is read and checked") {
    json::Value project = parse(R"({"format": 1, "name": "Shadows", "version": "1.0.0",
        "main_scene": "main.scene.json",
        "rendering": {"shadows": {"directional_size": 2048, "directional_softness": "soft_high",
            "positional_atlas_size": 8192}}})");
    CHECK(slash::runtime::validate_project(project).empty());
    const slash::runtime::Project parsed = slash::runtime::parse_project(project).value();
    CHECK(parsed.shadows ==
          render::ShadowSettings{.directional_size = 2048,
                                 .directional_quality = render::ShadowQuality::SoftHigh,
                                 .positional_size = 8192});
    const auto first_error = [&](std::string_view settings) {
        project["rendering"]["shadows"] = parse(settings);
        const auto errors = slash::runtime::validate_project(project);
        REQUIRE_FALSE(errors.empty());
        return errors.front().path;
    };
    CHECK(first_error(R"({"directional_size": 1000})") == "/rendering/shadows/directional_size");
    CHECK(first_error(R"({"positional_atlas_size": 128})") ==
          "/rendering/shadows/positional_atlas_size");
    CHECK(first_error(R"({"positional_softness": "soft"})") ==
          "/rendering/shadows/positional_softness");
    CHECK(first_error(R"({"omni_size": 1024})") == "/rendering/shadows/omni_size");
}

TEST_CASE("project.json's rendering.ssao is read and checked") {
    json::Value project = parse(R"({"format": 1, "name": "Corners", "version": "1.0.0",
        "main_scene": "main.scene.json",
        "rendering": {"ssao": {"quality": "ultra", "half_size": false,
            "adaptive_target": 0.75, "blur_passes": 3, "fadeout_from": 10,
            "fadeout_to": 20}}})");
    CHECK(slash::runtime::validate_project(project).empty());
    CHECK(slash::runtime::parse_project(project).value().ssao ==
          render::SsaoSettings{.quality = render::SsaoQuality::Ultra,
                               .half_size = false,
                               .adaptive_target = 0.75F,
                               .blur_passes = 3,
                               .fadeout_from = 10.0F,
                               .fadeout_to = 20.0F});
    CHECK(render::ssao_settings_from_json(parse(R"({"quality": "extreme"})")) ==
          render::SsaoSettings{});
    project["rendering"]["ssao"]["blur_passes"] = 7;
    const auto errors = slash::runtime::validate_project(project);
    REQUIRE(errors.size() == 1);
    CHECK(errors.front().path == "/rendering/ssao/blur_passes");
}

TEST_CASE("project.json's rendering.ssr is read and checked") {
    json::Value project = parse(R"({"format": 1, "name": "Mirror", "version": "1.0.0",
        "main_scene": "main.scene.json",
        "rendering": {"ssr": {"half_size": false}}})");
    CHECK(slash::runtime::validate_project(project).empty());
    CHECK(slash::runtime::parse_project(project).value().ssr ==
          render::SsrSettings{.half_size = false});
    project["rendering"]["ssr"]["half_size"] = 1;
    const auto errors = slash::runtime::validate_project(project);
    REQUIRE(errors.size() == 1);
    CHECK(errors.front().path == "/rendering/ssr/half_size");
}

TEST_CASE("project.json's rendering.depth_of_field is read and checked") {
    json::Value project = parse(R"({"format": 1, "name": "Focus", "version": "1.0.0",
        "main_scene": "main.scene.json",
        "rendering": {"depth_of_field": {"bokeh_shape": "box", "bokeh_quality": "very_low",
            "jitter": true}}})");
    CHECK(slash::runtime::validate_project(project).empty());
    CHECK(slash::runtime::parse_project(project).value().depth_of_field ==
          render::DepthOfFieldSettings{.bokeh_shape = render::BokehShape::Box,
                                       .bokeh_quality = render::BokehQuality::VeryLow,
                                       .use_jitter = true});
    CHECK(render::depth_of_field_settings_from_json(parse(R"({"bokeh_shape": "star"})")) ==
          render::DepthOfFieldSettings{});
    project["rendering"]["depth_of_field"]["bokeh_quality"] = "ultra";
    const auto errors = slash::runtime::validate_project(project);
    REQUIRE(errors.size() == 1);
    CHECK(errors.front().path == "/rendering/depth_of_field/bokeh_quality");
}

namespace {

render::Image render_persistent_frame(scene3d::Renderer& renderer, render::RenderDevice& device,
                                      render::TextureId target, world::World& world,
                                      std::uint32_t width, std::uint32_t height,
                                      double interpolation = 1.0, double time = 0.0,
                                      bool use_taa = false,
                                      const render::ShadowSettings& shadows = {},
                                      const render::ReflectionAtlasSettings& probes = {},
                                      std::optional<scene3d::Frame3D>* out_frame = nullptr) {
    auto frame = renderer.prepare(
        world, static_cast<float>(width), static_cast<float>(height), interpolation,
        render::Color{.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F}, shadows, time, {}, {}, {},
        probes, render::RenderMethod::ForwardPlus, false, use_taa);
    REQUIRE(frame.has_value());
    if (!frame.has_value()) {
        return {};
    }
    const scene3d::Frame3D& prepared = *frame;
    REQUIRE(device
                .begin_frame(render::Frame{
                    .target = target, .clear = prepared.clear, .scene = prepared.scene})
                .ok());
    REQUIRE(renderer.draw().ok());
    REQUIRE(device.end_frame().ok());
    if (out_frame != nullptr) {
        *out_frame = std::move(frame);
    }
    auto image = device.read_texture(target);
    REQUIRE(image.ok());
    return std::move(image).value();
}

render::TextureId make_target(render::RenderDevice& device, std::uint32_t w, std::uint32_t h) {
    auto made = device.create_texture(render::TextureDesc{
        .width = w,
        .height = h,
        .render_target = true,
        .format = render::TextureFormat::Rgba8,
    });
    REQUIRE(made.ok());
    return made.value();
}

std::array<std::uint8_t, 4> pixel_at(const render::Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t idx = (std::size_t{y} * image.width + x) * 4U;
    return {image.pixels[idx], image.pixels[idx + 1], image.pixels[idx + 2], image.pixels[idx + 3]};
}

scene3d::Model make_box_model(const slash::Vec4& color, const std::string& shading) {
    const scene3d::MeshData cube =
        scene3d::box_mesh(world::BoxGeometry{.size = {0.8F, 0.8F, 0.8F}});
    scene3d::ModelSurface surf;
    surf.vertices = cube.vertices;
    surf.indices = cube.indices;
    surf.material = 0;
    scene3d::ModelMesh mesh;
    mesh.surfaces.push_back(std::move(surf));
    scene3d::ModelMaterial mat;
    mat.standard.albedo_color = color;
    mat.standard.shading = shading;
    scene3d::ModelPart part;
    part.mesh = 0;
    scene3d::Model model;
    model.meshes.push_back(std::move(mesh));
    model.materials.push_back(std::move(mat));
    model.parts.push_back(part);
    return model;
}

class LegacyDrawOnlyDevice final : public render::RenderDevice {
public:
    LegacyDrawOnlyDevice() : inner_(render::create_null_device()) {}

    [[nodiscard]] render::Backend backend() const override { return inner_->backend(); }
    [[nodiscard]] bool supports(render::TextureFormat format) const override {
        return inner_->supports(format);
    }
    [[nodiscard]] slash::Result<render::TextureId>
    create_texture(const render::TextureDesc& desc,
                   std::span<const std::uint8_t> texels = {}) override {
        return inner_->create_texture(desc, texels);
    }
    [[nodiscard]] slash::Result<void>
    update_texture(render::TextureId texture, std::span<const std::uint8_t> texels) override {
        return inner_->update_texture(texture, texels);
    }
    [[nodiscard]] slash::Result<void>
    update_texture_region(render::TextureId texture, std::uint32_t x, std::uint32_t y,
                          std::uint32_t width, std::uint32_t height,
                          std::span<const std::uint8_t> texels) override {
        return inner_->update_texture_region(texture, x, y, width, height, texels);
    }
    void destroy_texture(render::TextureId texture) override { inner_->destroy_texture(texture); }
    [[nodiscard]] slash::Result<render::ShaderId>
    create_shader(const render::CompiledShader& shader) override {
        return inner_->create_shader(shader);
    }
    void destroy_shader(render::ShaderId shader) override { inner_->destroy_shader(shader); }
    [[nodiscard]] slash::Result<render::ParticlesId>
    create_particles(std::uint32_t amount, std::uint32_t trail = 1) override {
        return inner_->create_particles(amount, trail);
    }
    void destroy_particles(render::ParticlesId particles) override {
        inner_->destroy_particles(particles);
    }
    [[nodiscard]] slash::Result<void>
    process_particle_chain(std::span<const render::ParticleRun> chain) override {
        return inner_->process_particle_chain(chain);
    }
    [[nodiscard]] slash::Result<void> draw_particles(render::ParticlesId particles,
                                                     render::TextureId texture,
                                                     const render::ParticleDraw& look,
                                                     const render::Material& material) override {
        return inner_->draw_particles(particles, texture, look, material);
    }
    [[nodiscard]] slash::Result<std::vector<render::Particle>>
    read_particles(render::ParticlesId particles) override {
        return inner_->read_particles(particles);
    }
    [[nodiscard]] slash::Result<render::MeshId>
    create_mesh(std::span<const render::Vertex3D> vertices, std::span<const std::uint32_t> indices,
                std::span<const std::span<const std::uint32_t>> lods = {},
                std::span<const float> lod_distances = {}) override {
        return inner_->create_mesh(vertices, indices, lods, lod_distances);
    }
    [[nodiscard]] slash::Result<void>
    update_mesh(render::MeshId mesh, std::span<const render::Vertex3D> vertices) override {
        return inner_->update_mesh(mesh, vertices);
    }
    [[nodiscard]] slash::Result<void>
    update_mesh_indices(render::MeshId mesh, std::span<const std::uint32_t> indices) override {
        return inner_->update_mesh_indices(mesh, indices);
    }
    void destroy_mesh(render::MeshId mesh) override { inner_->destroy_mesh(mesh); }
    [[nodiscard]] slash::Result<bool> begin_frame(const render::Frame& frame) override {
        return inner_->begin_frame(frame);
    }
    [[nodiscard]] slash::Result<void> draw(render::TextureId texture,
                                           std::span<const render::Vertex2D> vertices,
                                           const render::Material& material) override {
        return inner_->draw(texture, vertices, material);
    }
    [[nodiscard]] slash::Result<void>
    draw_mesh(render::MeshId mesh, const render::Mat4& transform,
              const render::Material3D& material, std::uint32_t layers = 1,
              render::ShadowCasting shadows = render::ShadowCasting::On,
              const std::optional<render::Mat4>& previous = std::nullopt, std::uint32_t lod = 0,
              float lod_bias = 1.0F) override {
        ++immediate_draw_calls;
        return inner_->draw_mesh(mesh, transform, material, layers, shadows, previous, lod,
                                 lod_bias);
    }
    [[nodiscard]] slash::Result<void> end_frame() override { return inner_->end_frame(); }
    [[nodiscard]] slash::Result<render::Image> read_texture(render::TextureId texture) override {
        return inner_->read_texture(texture);
    }
    render::VsyncMode set_vsync(render::VsyncMode mode) override { return inner_->set_vsync(mode); }
    [[nodiscard]] render::VsyncMode vsync() const override { return inner_->vsync(); }
    [[nodiscard]] render::Stats stats() const override { return inner_->stats(); }

    std::size_t immediate_draw_calls = 0;

private:
    std::unique_ptr<render::RenderDevice> inner_;
};

}

TEST_CASE("scene3d::Renderer uses persistent draws with zero stationary uploads and delta motion "
          "settling") {
    constexpr std::uint32_t kSize = 32;
    for (const auto& entry : drawing_devices()) {
        CAPTURE(entry->backend());
        render::RenderDevice& device = *entry;
        const render::TextureId target = make_target(device, kSize, kSize);
        Scene scene;
        scene.create("camera",
                     R"({"Camera3D": {"current": true, "projection": "orthogonal", "size": 6},
                                   "Transform3D": {"position": [0, 0, 5]}})");
        scene.create("env", R"({"Environment3D": {"background_mode": "color",
                                                   "background_color": [0, 0, 0, 1]}})");
        scene.create("a", R"({"BoxGeometry": {"size": [1, 1, 1]}, "Model3D": {},
                              "Surface3D": {"albedo_color": [1, 0, 0, 1], "shading": "unshaded"},
                              "Transform3D": {"position": [-2, 0, 0]}})");
        const entt::entity b =
            scene.create("b", R"({"BoxGeometry": {"size": [1, 1, 1]}, "Model3D": {},
                     "Surface3D": {"albedo_color": [0, 1, 0, 1], "shading": "unshaded"},
                     "Transform3D": {"position": [0, 0, 0]}})");
        scene.create("c", R"({"BoxGeometry": {"size": [1, 1, 1]}, "Model3D": {},
                              "Surface3D": {"albedo_color": [0, 0, 1, 1], "shading": "unshaded"},
                              "Transform3D": {"position": [2, 0, 0]}})");

        scene3d::Renderer renderer(device, nullptr);
        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0, 0.0,
                                      true);
        CHECK(device.stats().persistent_instances == 3U);

        const render::Stats s1 = device.stats();
        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0,
                                      0.016, true);
        const render::Stats s2 = device.stats();
        CHECK(s2.scene_instance_uploads - s1.scene_instance_uploads == 0U);
        CHECK(s2.scene_material_uploads - s1.scene_material_uploads == 0U);

        scene.world.ecs().get<world::Transform3D>(b).position = {0.5F, 0.0F, 0.0F};
        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0,
                                      0.032, true);
        const render::Stats s3 = device.stats();
        CHECK(s3.scene_instance_uploads - s2.scene_instance_uploads == 1U);
        CHECK(s3.scene_material_uploads - s2.scene_material_uploads == 0U);

        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0,
                                      0.048, true);
        const render::Stats s4 = device.stats();
        CHECK(s4.scene_instance_uploads - s3.scene_instance_uploads == 1U);
        CHECK(s4.scene_material_uploads - s3.scene_material_uploads == 0U);

        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0,
                                      0.064, true);
        const render::Stats s5 = device.stats();
        CHECK(s5.scene_instance_uploads - s4.scene_instance_uploads == 0U);
        CHECK(s5.scene_material_uploads - s4.scene_material_uploads == 0U);

        scene.world.ecs().get<world::Surface3D>(b).albedo_color = {1.0F, 1.0F, 0.0F, 1.0F};
        const render::Image yellow = render_persistent_frame(renderer, device, target, scene.world,
                                                             kSize, kSize, 1.0, 0.080, true);
        const render::Stats s6 = device.stats();
        CHECK(s6.scene_instance_uploads - s5.scene_instance_uploads == 0U);
        CHECK(s6.scene_material_uploads - s5.scene_material_uploads == 1U);
        CHECK(pixel_at(yellow, 18, 16)[0] > 200);
        CHECK(pixel_at(yellow, 18, 16)[1] > 200);

        renderer.before_tick(scene.world);
        scene.world.ecs().get<world::Transform3D>(b).position = {-0.5F, 0.0F, 0.0F};
        const render::Stats t0 = device.stats();
        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 0.5,
                                      0.090, true);
        const render::Stats t1 = device.stats();
        CHECK(t1.scene_instance_uploads - t0.scene_instance_uploads == 1U);
        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0,
                                      0.100, true);
        const render::Stats t2 = device.stats();
        CHECK(t2.scene_instance_uploads - t1.scene_instance_uploads == 1U);
        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0,
                                      0.116, true);
        const render::Stats t3 = device.stats();
        CHECK(t3.scene_instance_uploads - t2.scene_instance_uploads == 1U);
        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0,
                                      0.132, true);
        const render::Stats t4 = device.stats();
        CHECK(t4.scene_instance_uploads - t3.scene_instance_uploads == 0U);
        CHECK(t4.scene_material_uploads - t3.scene_material_uploads == 0U);

        device.destroy_texture(target);
    }
}

TEST_CASE("scene3d::Renderer rebases persistent handles across render_origin_ shifts") {
    constexpr std::uint32_t kSize = 32;
    for (const auto& entry : drawing_devices()) {
        CAPTURE(entry->backend());
        render::RenderDevice& device = *entry;
        const render::TextureId target = make_target(device, kSize, kSize);
        Scene scene;
        const entt::entity camera = scene.create(
            "camera", R"({"Camera3D": {"current": true, "projection": "orthogonal", "size": 4},
                          "Transform3D": {"position": [0, 0, 5]}})");
        scene.create("env", R"({"Environment3D": {"background_mode": "color",
                                                   "background_color": [0, 0, 0, 1]}})");
        const entt::entity box =
            scene.create("box", R"({"BoxGeometry": {"size": [1.5, 1.5, 1.5]}, "Model3D": {},
                       "Surface3D": {"albedo_color": [0, 1, 0, 1], "shading": "unshaded"},
                       "Transform3D": {"position": [0, 0, 0]}})");

        Scene stationary_scene;
        const entt::entity scam = stationary_scene.create(
            "camera", R"({"Camera3D": {"current": true, "projection": "orthogonal", "size": 4},
                          "Transform3D": {"position": [0, 0, 5]}})");
        stationary_scene.create("env", R"({"Environment3D": {"background_mode": "color",
                                                              "background_color": [0, 0, 0, 1]}})");
        stationary_scene.create("anchor",
                                R"({"BoxGeometry": {"size": [1.5, 1.5, 1.5]}, "Model3D": {},
                          "Surface3D": {"albedo_color": [0, 1, 0, 1], "shading": "unshaded"},
                          "Transform3D": {"position": [2048, 0, 0]}})");
        scene3d::Renderer stationary_renderer(device, nullptr);
        std::optional<scene3d::Frame3D> sf1;
        (void)render_persistent_frame(stationary_renderer, device, target, stationary_scene.world,
                                      kSize, kSize, 1.0, 0.0, true, {}, {}, &sf1);
        REQUIRE(sf1.has_value());
        if (!sf1.has_value()) {
            continue;
        }
        const render::Stats st1 = device.stats();
        stationary_scene.world.ecs().get<world::Transform3D>(scam).position = {2048.0F, 0.0F, 5.0F};
        std::optional<scene3d::Frame3D> sf2;
        const render::Image simg2 =
            render_persistent_frame(stationary_renderer, device, target, stationary_scene.world,
                                    kSize, kSize, 1.0, 0.016, true, {}, {}, &sf2);
        REQUIRE(sf2.has_value());
        if (!sf2.has_value()) {
            continue;
        }
        CHECK(pixel_at(simg2, 16, 16)[1] > 200);
        const render::Stats st2 = device.stats();
        (void)render_persistent_frame(stationary_renderer, device, target, stationary_scene.world,
                                      kSize, kSize, 1.0, 0.032, true);
        const render::Stats st3 = device.stats();
        if constexpr (std::is_same_v<slash::real_t, double>) {
            CHECK(stationary_renderer.render_origin().x == doctest::Approx(2048.0));
            CHECK(sf2->scene.hzb_origin_revision > sf1->scene.hzb_origin_revision);
            CHECK(st2.scene_instance_uploads - st1.scene_instance_uploads == 1U);
            CHECK(st3.scene_instance_uploads - st2.scene_instance_uploads == 0U);
        } else {
            CHECK(stationary_renderer.render_origin().x == 0.0F);
            CHECK(sf2->scene.hzb_origin_revision == sf1->scene.hzb_origin_revision);
            CHECK(st2.scene_instance_uploads - st1.scene_instance_uploads == 0U);
            CHECK(st3.scene_instance_uploads - st2.scene_instance_uploads == 0U);
        }
        CHECK(st3.scene_material_uploads - st2.scene_material_uploads == 0U);

        scene3d::Renderer renderer(device, nullptr);
        std::optional<scene3d::Frame3D> f1;
        const render::Image img1 = render_persistent_frame(
            renderer, device, target, scene.world, kSize, kSize, 1.0, 0.0, true, {}, {}, &f1);
        CHECK(pixel_at(img1, 16, 16)[1] > 200);
        REQUIRE(f1.has_value());
        if (!f1.has_value()) {
            continue;
        }
        const std::uint64_t rev1 = f1->scene.hzb_origin_revision;

        scene.world.ecs().get<world::Transform3D>(camera).position = {2048.0F, 0.0F, 5.0F};
        scene.world.ecs().get<world::Transform3D>(box).position = {2048.0F, 0.0F, 0.0F};
        std::optional<scene3d::Frame3D> f2;
        const render::Image img2 = render_persistent_frame(
            renderer, device, target, scene.world, kSize, kSize, 1.0, 0.016, true, {}, {}, &f2);
        REQUIRE(f2.has_value());
        if (!f2.has_value()) {
            continue;
        }
        CHECK(pixel_at(img2, 16, 16)[1] > 200);
        const render::Stats s2 = device.stats();
        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0,
                                      0.032, true);
        const render::Stats s3 = device.stats();
        if constexpr (std::is_same_v<slash::real_t, double>) {
            CHECK(renderer.render_origin().x == doctest::Approx(2048.0));
            CHECK(f2->scene.hzb_origin_revision > rev1);
        } else {
            CHECK(renderer.render_origin().x == 0.0F);
            CHECK(f2->scene.hzb_origin_revision == rev1);
        }
        CHECK(s3.scene_instance_uploads - s2.scene_instance_uploads == 1U);
        CHECK(s3.scene_material_uploads - s2.scene_material_uploads == 0U);
        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0,
                                      0.040, true);
        const render::Stats s3b = device.stats();
        CHECK(s3b.scene_instance_uploads - s3.scene_instance_uploads == 0U);
        CHECK(s3b.scene_material_uploads - s3.scene_material_uploads == 0U);

        scene.world.ecs().get<world::Transform3D>(box).position = {0.0F, 0.0F, 0.0F};
        scene.world.ecs().get<world::Transform3D>(camera).position = {0.0F, 0.0F, 5.0F};
        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0,
                                      0.048, true);
        const render::Stats s4a = device.stats();
        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0,
                                      0.056, true);
        const render::Stats s4 = device.stats();
        CHECK(s4.scene_instance_uploads - s4a.scene_instance_uploads == 1U);
        (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0,
                                      0.064, true);
        const render::Stats s5 = device.stats();
        CHECK(s5.scene_instance_uploads - s4.scene_instance_uploads == 0U);

        device.destroy_texture(target);
    }
}

TEST_CASE("ModelInstances3D submits one persistent draw with Software parity, shadows, probes, and "
          "SDFGI") {
    constexpr std::uint32_t kSize = 32;
    const auto model =
        std::make_shared<scene3d::Model>(make_box_model({0.9F, 0.2F, 0.2F, 1.0F}, "unshaded"));
    const scene3d::ModelSource models =
        [&](const std::string& path) -> slash::Result<scene3d::SourceModel> {
        if (path == "pillar.model.json") {
            return scene3d::SourceModel{.model = model, .version = 1};
        }
        return slash::make_error(slash::ErrorCode::NotFound, "missing model");
    };

    auto build_world = [] {
        auto scene = std::make_unique<Scene>();
        scene->create("camera",
                      R"({"Camera3D": {"current": true, "projection": "orthogonal", "size": 6},
                                    "Transform3D": {"position": [0, 0, 6]}})");
        scene->create("env", R"({"Environment3D": {"background_mode": "color",
                                                    "background_color": [0, 0, 0, 1]}})");
        scene->create("many", R"({"ModelInstances3D": {"mesh": "pillar.model.json", "instances": [
                                      {"position": [-2, 0, 0]},
                                      {"position": [-0.7, 0, 0]},
                                      {"position": [0.7, 0, 0]},
                                      {"position": [2, 0, 0]}]},
                                  "Transform3D": {}})");
        return scene;
    };

    const auto sw = render::create_software_device();
    const render::TextureId sw_target = make_target(*sw, kSize, kSize);
    auto sw_scene = build_world();
    scene3d::Renderer sw_renderer(*sw, nullptr, models);
    const render::Image sw_img =
        render_persistent_frame(sw_renderer, *sw, sw_target, sw_scene->world, kSize, kSize);
    CHECK(sw_renderer.meshes() == 4U);
    CHECK(sw->stats().draws == 1U);
    sw->destroy_texture(sw_target);

    for (const auto& entry : drawing_devices()) {
        CAPTURE(entry->backend());
        render::RenderDevice& device = *entry;
        const render::TextureId target = make_target(device, kSize, kSize);
        auto scene = build_world();
        scene3d::Renderer renderer(device, nullptr, models);

        const render::Stats s0 = device.stats();
        const render::Image img1 =
            render_persistent_frame(renderer, device, target, scene->world, kSize, kSize);
        const render::Stats s1 = device.stats();
        CHECK(renderer.meshes() == 4U);
        CHECK(s1.draws - s0.draws == 1U);
        CHECK(s1.persistent_instances == 4U);
        CHECK(pixel_at(img1, 6, 16)[0] > 200);
        CHECK(pixel_at(img1, 26, 16)[0] > 200);
        CHECK(pixel_at(img1, 16, 16)[0] == pixel_at(sw_img, 16, 16)[0]);

        (void)render_persistent_frame(renderer, device, target, scene->world, kSize, kSize);
        const render::Stats s2 = device.stats();
        CHECK(s2.scene_instance_uploads - s1.scene_instance_uploads == 0U);
        CHECK(s2.scene_material_uploads - s1.scene_material_uploads == 0U);
        CHECK(s2.draws - s1.draws == 1U);

        auto& multi = scene->world.ecs().get<world::ModelInstances3D>(scene->world.find("many"));
        multi.visible_instance_count = 2;
        const render::Image img_shrunk =
            render_persistent_frame(renderer, device, target, scene->world, kSize, kSize);
        const render::Stats s3 = device.stats();
        CHECK(renderer.meshes() == 2U);
        CHECK(s3.draws - s2.draws == 1U);
        CHECK(s3.persistent_instances == 2U);
        CHECK(pixel_at(img_shrunk, 6, 16)[0] > 200);
        CHECK(pixel_at(img_shrunk, 26, 16)[0] < 30);

        multi.visible_instance_count = 4;
        const render::Image img_regrown =
            render_persistent_frame(renderer, device, target, scene->world, kSize, kSize);
        CHECK(renderer.meshes() == 4U);
        CHECK(pixel_at(img_regrown, 26, 16)[0] > 200);

        if (device.backend() != render::Backend::OpenGl &&
            device.backend() != render::Backend::OpenGlEs) {
            scene->create("probe", R"({"ReflectionProbe": {"size": [10, 10, 10]},
                                       "Transform3D": {"position": [0, 0, 2]}})");
            (void)render_persistent_frame(renderer, device, target, scene->world, kSize, kSize, 1.0,
                                          0.016, false, {},
                                          {.reflection_size = 32, .reflection_count = 2});
            const render::Stats p1 = device.stats();
            CHECK(p1.persistent_instances == 4U);
            (void)render_persistent_frame(renderer, device, target, scene->world, kSize, kSize, 1.0,
                                          0.032, false, {},
                                          {.reflection_size = 32, .reflection_count = 2});
            const render::Stats p2 = device.stats();
            CHECK(p2.scene_instance_uploads - p1.scene_instance_uploads == 0U);
            CHECK(p2.scene_material_uploads - p1.scene_material_uploads == 0U);
        }

        scene->create("sun", R"({"SunLight3D": {"shadow_enabled": true},
                                 "Transform3D": {"rotation": [-0.7, 0.3, 0]}})");
        auto& env = scene->world.ecs().get<world::Environment3D>(scene->world.find("env"));
        env.field_lighting_enabled = true;
        env.field_lighting_cascades = 1;
        (void)render_persistent_frame(renderer, device, target, scene->world, kSize, kSize, 1.0,
                                      0.048, false, {.directional_size = 256});
        CHECK(renderer.problems().empty());

        device.destroy_texture(target);
    }
}

TEST_CASE(
    "scene3d::Renderer spawn/despawn churn keeps deterministic order and clears on camera loss") {
    constexpr std::uint32_t kSize = 32;
    const auto sw = render::create_software_device();
    const render::TextureId sw_target = make_target(*sw, kSize, kSize);
    Scene scene;
    const entt::entity camera = scene.create(
        "camera", R"({"Camera3D": {"current": true, "projection": "orthogonal", "size": 6},
                      "Transform3D": {"position": [0, 0, 5]}})");
    scene.create("env", R"({"Environment3D": {"background_mode": "color",
                                               "background_color": [0, 0, 0, 1]}})");
    scene.create("e0", R"({"BoxGeometry": {"size": [1, 1, 1]}, "Model3D": {},
                           "Surface3D": {"albedo_color": [1, 0, 0, 1], "shading": "unshaded"},
                           "Transform3D": {"position": [-1.8, 0, 0]}})");
    const entt::entity e1 =
        scene.create("e1", R"({"BoxGeometry": {"size": [1, 1, 1]}, "Model3D": {},
                  "Surface3D": {"albedo_color": [0, 1, 0, 1], "shading": "unshaded"},
                  "Transform3D": {"position": [-0.6, 0, 0]}})");
    const entt::entity e2 =
        scene.create("e2", R"({"BoxGeometry": {"size": [1, 1, 1]}, "Model3D": {},
                  "Surface3D": {"albedo_color": [0, 0, 1, 1], "shading": "unshaded"},
                  "Transform3D": {"position": [0.6, 0, 0]}})");
    scene.create("e3", R"({"BoxGeometry": {"size": [1, 1, 1]}, "Model3D": {},
                           "Surface3D": {"albedo_color": [1, 1, 0, 1], "shading": "unshaded"},
                           "Transform3D": {"position": [1.8, 0, 0]}})");

    scene3d::Renderer renderer(*sw, nullptr);
    (void)render_persistent_frame(renderer, *sw, sw_target, scene.world, kSize, kSize);
    CHECK(sw->stats().persistent_instances == 4U);

    scene.world.destroy(e1);
    scene.world.destroy(e2);
    (void)render_persistent_frame(renderer, *sw, sw_target, scene.world, kSize, kSize);
    CHECK(sw->stats().persistent_instances == 2U);

    scene.create("e1_new", R"({"BoxGeometry": {"size": [1, 1, 1]}, "Model3D": {},
                               "Surface3D": {"albedo_color": [0, 1, 0, 1], "shading": "unshaded"},
                               "Transform3D": {"position": [-0.6, 0, 0]}})");
    scene.create("e2_new", R"({"BoxGeometry": {"size": [1, 1, 1]}, "Model3D": {},
                               "Surface3D": {"albedo_color": [0, 0, 1, 1], "shading": "unshaded"},
                               "Transform3D": {"position": [0.6, 0, 0]}})");
    const render::Image after_churn =
        render_persistent_frame(renderer, *sw, sw_target, scene.world, kSize, kSize);
    CHECK(sw->stats().persistent_instances == 4U);

    const auto fresh_sw = render::create_software_device();
    const render::TextureId fresh_target = make_target(*fresh_sw, kSize, kSize);
    scene3d::Renderer fresh_renderer(*fresh_sw, nullptr);
    const render::Image fresh_img =
        render_persistent_frame(fresh_renderer, *fresh_sw, fresh_target, scene.world, kSize, kSize);
    CHECK(after_churn.pixels == fresh_img.pixels);
    fresh_sw->destroy_texture(fresh_target);

    scene.world.destroy(camera);
    CHECK_FALSE(renderer.prepare(scene.world, 32.0F, 32.0F, 1.0, {}).has_value());
    CHECK(sw->stats().persistent_instances == 0U);
    sw->destroy_texture(sw_target);
}

TEST_CASE(
    "scene3d::Renderer falls back to immediate draw_mesh when persistent API is unsupported") {
    LegacyDrawOnlyDevice device;
    const render::TextureId target = make_target(device, 16, 16);
    Scene scene;
    scene.create("camera", R"({"Camera3D": {"current": true, "projection": "orthogonal", "size": 4},
                               "Transform3D": {"position": [0, 0, 5]}})");
    scene.create("box", R"({"BoxGeometry": {"size": [1, 1, 1]}, "Model3D": {},
                            "Transform3D": {"position": [0, 0, 0]}})");
    scene3d::Renderer renderer(device, nullptr);
    auto frame = renderer.prepare(scene.world, 16.0F, 16.0F, 1.0, {});
    REQUIRE(frame.has_value());
    if (!frame.has_value()) {
        return;
    }
    const scene3d::Frame3D& prepared = *frame;
    REQUIRE(device
                .begin_frame(render::Frame{
                    .target = target, .clear = prepared.clear, .scene = prepared.scene})
                .ok());
    REQUIRE(renderer.draw().ok());
    REQUIRE(device.end_frame().ok());
    CHECK(device.immediate_draw_calls == 1U);
    CHECK(renderer.problems().empty());
    device.destroy_texture(target);
}

TEST_CASE("scene3d::Renderer immediate fallback draws all ModelInstances3D instances") {
    const auto model =
        std::make_shared<scene3d::Model>(make_box_model({0.9F, 0.2F, 0.2F, 1.0F}, "unshaded"));
    const scene3d::ModelSource models =
        [&](const std::string& path) -> slash::Result<scene3d::SourceModel> {
        if (path == "pillar.model.json") {
            return scene3d::SourceModel{.model = model, .version = 1};
        }
        return slash::make_error(slash::ErrorCode::NotFound, "missing model");
    };
    LegacyDrawOnlyDevice device;
    const render::TextureId target = make_target(device, 16, 16);
    Scene scene;
    scene.create("camera", R"({"Camera3D": {"current": true, "projection": "orthogonal", "size": 6},
                               "Transform3D": {"position": [0, 0, 6]}})");
    scene.create("many", R"({"ModelInstances3D": {"mesh": "pillar.model.json", "instances": [
                                  {"position": [-2, 0, 0]},
                                  {"position": [-0.7, 0, 0]},
                                  {"position": [0.7, 0, 0]},
                                  {"position": [2, 0, 0]}]},
                              "Transform3D": {}})");
    scene3d::Renderer renderer(device, nullptr, models);
    auto frame = renderer.prepare(scene.world, 16.0F, 16.0F, 1.0, {});
    REQUIRE(frame.has_value());
    if (!frame.has_value()) {
        device.destroy_texture(target);
        return;
    }
    const scene3d::Frame3D& prepared = *frame;
    REQUIRE(device
                .begin_frame(render::Frame{
                    .target = target, .clear = prepared.clear, .scene = prepared.scene})
                .ok());
    REQUIRE(renderer.draw().ok());
    REQUIRE(device.end_frame().ok());
    CHECK(device.immediate_draw_calls == 4U);
    CHECK(renderer.problems().empty());

    device.immediate_draw_calls = 0;
    scene.create("probe", R"({"ReflectionProbe": {"size": [10, 10, 10]},
                              "Transform3D": {"position": [0, 0, 2]}})");
    auto frame2 = renderer.prepare(scene.world, 16.0F, 16.0F, 1.0, {}, {}, 0.0, {}, {}, {},
                                   {.reflection_size = 32, .reflection_count = 2});
    REQUIRE(frame2.has_value());
    if (frame2.has_value()) {
        const scene3d::Frame3D& prepared2 = *frame2;
        REQUIRE(device
                    .begin_frame(render::Frame{
                        .target = target, .clear = prepared2.clear, .scene = prepared2.scene})
                    .ok());
        REQUIRE(renderer.draw().ok());
        REQUIRE(device.end_frame().ok());
        CHECK(device.immediate_draw_calls == 28U);
        CHECK(renderer.problems().empty());
    }
    device.destroy_texture(target);
}

TEST_CASE("ReflectionProbe honors mesh_lod_threshold and mesh replacement updates persistent LOD") {
    class PersistentSpyDevice final : public render::RenderDevice {
    public:
        PersistentSpyDevice() : inner_(render::create_null_device()) {}

        [[nodiscard]] render::Backend backend() const override { return inner_->backend(); }
        [[nodiscard]] bool supports(render::TextureFormat format) const override {
            return inner_->supports(format);
        }
        [[nodiscard]] slash::Result<render::TextureId>
        create_texture(const render::TextureDesc& desc,
                       std::span<const std::uint8_t> texels = {}) override {
            return inner_->create_texture(desc, texels);
        }
        [[nodiscard]] slash::Result<void>
        update_texture(render::TextureId texture, std::span<const std::uint8_t> texels) override {
            return inner_->update_texture(texture, texels);
        }
        [[nodiscard]] slash::Result<void>
        update_texture_region(render::TextureId texture, std::uint32_t x, std::uint32_t y,
                              std::uint32_t width, std::uint32_t height,
                              std::span<const std::uint8_t> texels) override {
            return inner_->update_texture_region(texture, x, y, width, height, texels);
        }
        void destroy_texture(render::TextureId texture) override {
            inner_->destroy_texture(texture);
        }
        [[nodiscard]] slash::Result<render::ShaderId>
        create_shader(const render::CompiledShader& shader) override {
            return inner_->create_shader(shader);
        }
        void destroy_shader(render::ShaderId shader) override { inner_->destroy_shader(shader); }
        [[nodiscard]] slash::Result<render::ParticlesId>
        create_particles(std::uint32_t amount, std::uint32_t trail = 1) override {
            return inner_->create_particles(amount, trail);
        }
        void destroy_particles(render::ParticlesId particles) override {
            inner_->destroy_particles(particles);
        }
        [[nodiscard]] slash::Result<void>
        process_particle_chain(std::span<const render::ParticleRun> chain) override {
            return inner_->process_particle_chain(chain);
        }
        [[nodiscard]] slash::Result<void>
        draw_particles(render::ParticlesId particles, render::TextureId texture,
                       const render::ParticleDraw& look,
                       const render::Material& material) override {
            return inner_->draw_particles(particles, texture, look, material);
        }
        [[nodiscard]] slash::Result<std::vector<render::Particle>>
        read_particles(render::ParticlesId particles) override {
            return inner_->read_particles(particles);
        }
        [[nodiscard]] slash::Result<render::MeshId>
        create_mesh(std::span<const render::Vertex3D> vertices,
                    std::span<const std::uint32_t> indices,
                    std::span<const std::span<const std::uint32_t>> lods = {},
                    std::span<const float> lod_distances = {}) override {
            return inner_->create_mesh(vertices, indices, lods, lod_distances);
        }
        [[nodiscard]] slash::Result<void>
        update_mesh(render::MeshId mesh, std::span<const render::Vertex3D> vertices) override {
            return inner_->update_mesh(mesh, vertices);
        }
        [[nodiscard]] slash::Result<void>
        update_mesh_indices(render::MeshId mesh, std::span<const std::uint32_t> indices) override {
            return inner_->update_mesh_indices(mesh, indices);
        }
        void destroy_mesh(render::MeshId mesh) override { inner_->destroy_mesh(mesh); }
        [[nodiscard]] slash::Result<render::MaterialId>
        create_material(const render::Material3D& material) override {
            return inner_->create_material(material);
        }
        [[nodiscard]] slash::Result<void>
        update_material(render::MaterialId id, const render::Material3D& material) override {
            return inner_->update_material(id, material);
        }
        void destroy_material(render::MaterialId id) override { inner_->destroy_material(id); }
        [[nodiscard]] slash::Result<render::MeshInstanceId>
        create_mesh_instance(const render::MeshInstanceDesc& desc) override {
            last_desc_lod = desc.lod;
            return inner_->create_mesh_instance(desc);
        }
        [[nodiscard]] slash::Result<void>
        update_mesh_instance(render::MeshInstanceId id,
                             const render::MeshInstanceDesc& desc) override {
            last_desc_lod = desc.lod;
            auto res = inner_->update_mesh_instance(id, desc);
            if (!res) {
                ++update_errors;
            }
            return res;
        }
        [[nodiscard]] slash::Result<render::MeshInstanceId>
        create_mesh_instances(const render::MultiMeshInstanceDesc& desc) override {
            last_desc_lod = desc.lod;
            return inner_->create_mesh_instances(desc);
        }
        [[nodiscard]] slash::Result<void>
        update_mesh_instances(render::MeshInstanceId id,
                              const render::MultiMeshInstanceDesc& desc) override {
            last_desc_lod = desc.lod;
            auto res = inner_->update_mesh_instances(id, desc);
            if (!res) {
                ++update_errors;
            }
            return res;
        }
        void destroy_mesh_instance(render::MeshInstanceId id) override {
            inner_->destroy_mesh_instance(id);
        }
        [[nodiscard]] slash::Result<void>
        draw_mesh_instance(render::MeshInstanceId id,
                           const render::MeshInstanceDraw& draw = {}) override {
            if (in_probe_capture_) {
                probe_lods.push_back(draw.lod);
            } else {
                main_lods.push_back(draw.lod);
            }
            return inner_->draw_mesh_instance(id, draw);
        }
        [[nodiscard]] slash::Result<bool> begin_frame(const render::Frame& frame) override {
            in_probe_capture_ = frame.scene.has_value() && frame.scene->capture.has_value();
            return inner_->begin_frame(frame);
        }
        [[nodiscard]] slash::Result<void> draw(render::TextureId texture,
                                               std::span<const render::Vertex2D> vertices,
                                               const render::Material& material) override {
            return inner_->draw(texture, vertices, material);
        }
        [[nodiscard]] slash::Result<void>
        draw_mesh(render::MeshId mesh, const render::Mat4& transform,
                  const render::Material3D& material, std::uint32_t layers = 1,
                  render::ShadowCasting shadows = render::ShadowCasting::On,
                  const std::optional<render::Mat4>& previous = std::nullopt, std::uint32_t lod = 0,
                  float lod_bias = 1.0F) override {
            ++immediate_draw_calls;
            return inner_->draw_mesh(mesh, transform, material, layers, shadows, previous, lod,
                                     lod_bias);
        }
        [[nodiscard]] slash::Result<void> end_frame() override {
            in_probe_capture_ = false;
            return inner_->end_frame();
        }
        [[nodiscard]] slash::Result<render::Image>
        read_texture(render::TextureId texture) override {
            return inner_->read_texture(texture);
        }
        render::VsyncMode set_vsync(render::VsyncMode mode) override {
            return inner_->set_vsync(mode);
        }
        [[nodiscard]] render::VsyncMode vsync() const override { return inner_->vsync(); }
        [[nodiscard]] render::Stats stats() const override { return inner_->stats(); }

        std::vector<std::optional<std::uint32_t>> probe_lods;
        std::vector<std::optional<std::uint32_t>> main_lods;
        std::uint32_t last_desc_lod = 0;
        std::size_t update_errors = 0;
        std::size_t immediate_draw_calls = 0;

    private:
        bool in_probe_capture_ = false;
        std::unique_ptr<render::RenderDevice> inner_;
    };

    auto lod_model =
        std::make_shared<scene3d::Model>(make_box_model({0.2F, 0.8F, 0.3F, 1.0F}, "unshaded"));
    auto& surf = lod_model->meshes[0].surfaces[0];
    surf.lods.push_back(
        {.distance = 1.0F,
         .indices = std::vector<std::uint32_t>(surf.indices.begin(), surf.indices.begin() + 6)});
    surf.lods.push_back(
        {.distance = 2.0F,
         .indices = std::vector<std::uint32_t>(surf.indices.begin(), surf.indices.begin() + 3)});
    auto single_model =
        std::make_shared<scene3d::Model>(make_box_model({0.9F, 0.3F, 0.2F, 1.0F}, "unshaded"));

    const scene3d::ModelSource models =
        [&](const std::string& path) -> slash::Result<scene3d::SourceModel> {
        if (path == "lod.model.json") {
            return scene3d::SourceModel{.model = lod_model, .version = 1};
        }
        if (path == "single.model.json") {
            return scene3d::SourceModel{.model = single_model, .version = 1};
        }
        return slash::make_error(slash::ErrorCode::NotFound, "missing model");
    };

    PersistentSpyDevice device;
    const render::TextureId target = make_target(device, 32, 32);
    Scene scene;
    scene.create("camera", R"({"Camera3D": {"current": true, "fov": 60},
                               "Transform3D": {"position": [0, 0, 10]}})");
    const entt::entity obj =
        scene.create("obj", R"({"Model3D": {"mesh": "lod.model.json"}, "Transform3D": {}})");
    scene.create("probe", R"({"ReflectionProbe": {"size": [20, 20, 20],
                                                  "mesh_lod_threshold": 16.0,
                                                  "update_mode": "always"},
                              "Transform3D": {"position": [0, 0, 5]}})");
    scene3d::Renderer renderer(device, nullptr, models);

    auto f1 = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, {}, {},
                               {.reflection_size = 32, .reflection_count = 2},
                               render::RenderMethod::ForwardPlus, false, false, std::nullopt,
                               render::DecalFilter::LinearMipmaps, {}, 0.0F);
    REQUIRE(f1.has_value());
    if (!f1.has_value()) {
        device.destroy_texture(target);
        return;
    }
    REQUIRE(device.begin_frame({.target = target, .clear = f1->clear, .scene = f1->scene}).ok());
    REQUIRE(renderer.draw().ok());
    REQUIRE(device.end_frame().ok());
    REQUIRE(device.probe_lods.size() == 6U);
    for (const auto lod : device.probe_lods) {
        CHECK_FALSE(lod.has_value());
    }
    REQUIRE(device.main_lods.size() == 1U);
    CHECK_FALSE(device.main_lods[0].has_value());
    CHECK(device.last_desc_lod == render::kAutoLod);
    CHECK(device.immediate_draw_calls == 0U);

    const std::uint64_t uploads_after_f1 = device.stats().scene_instance_uploads;
    device.probe_lods.clear();
    device.main_lods.clear();
    auto f2 = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.016, {}, {}, {},
                               {.reflection_size = 32, .reflection_count = 2},
                               render::RenderMethod::ForwardPlus, false, false, std::nullopt,
                               render::DecalFilter::LinearMipmaps, {}, 100.0F);
    REQUIRE(f2.has_value());
    if (!f2.has_value()) {
        device.destroy_texture(target);
        return;
    }
    REQUIRE(f2->scene.mesh_lod_threshold == 100.0F);
    REQUIRE(device.begin_frame({.target = target, .clear = f2->clear, .scene = f2->scene}).ok());
    REQUIRE(renderer.draw().ok());
    REQUIRE(device.end_frame().ok());
    CHECK(device.last_desc_lod == render::kAutoLod);
    CHECK(device.stats().scene_instance_uploads == uploads_after_f1);

    device.probe_lods.clear();
    device.main_lods.clear();
    scene.world.ecs().get<world::Model3D>(obj).mesh = "single.model.json";
    auto f3 = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.032, {}, {}, {},
                               {.reflection_size = 32, .reflection_count = 2},
                               render::RenderMethod::ForwardPlus, false, false, std::nullopt,
                               render::DecalFilter::LinearMipmaps, {}, 100.0F);
    REQUIRE(f3.has_value());
    if (!f3.has_value()) {
        device.destroy_texture(target);
        return;
    }
    REQUIRE(device.begin_frame({.target = target, .clear = f3->clear, .scene = f3->scene}).ok());
    REQUIRE(renderer.draw().ok());
    REQUIRE(device.end_frame().ok());
    CHECK(device.update_errors == 0U);
    CHECK(device.immediate_draw_calls == 0U);
    CHECK(device.last_desc_lod == 0U);
    CHECK(device.stats().persistent_instances == 1U);
    CHECK(renderer.problems().empty());

    device.destroy_texture(target);
}

TEST_CASE("scene3d::Renderer stationary MeshBlend3D performs zero material uploads") {
    constexpr std::uint32_t kSize = 32;
    for (const auto& entry : drawing_devices()) {
        CAPTURE(entry->backend());
        render::RenderDevice& device = *entry;
        const render::TextureId target = make_target(device, kSize, kSize);
        Scene scene;
        scene.create("camera",
                     R"({"Camera3D": {"current": true, "projection": "orthogonal", "size": 4},
                         "Transform3D": {"position": [0, 0, 5]}})");
        scene.create("env", R"({"Environment3D": {"background_mode": "color",
                                                  "background_color": [0, 0, 0, 1]}})");
        scene.create("a", R"({"BoxGeometry": {"size": [1.5, 1.5, 1.5]}, "Model3D": {},
                              "MeshBlend3D": {"enabled": true},
                              "Surface3D": {"albedo_color": [1, 0, 0, 1]},
                              "Transform3D": {"position": [-0.3, 0, 0]}})");
        scene.create("b", R"({"BoxGeometry": {"size": [1.5, 1.5, 1.5]}, "Model3D": {},
                              "MeshBlend3D": {"enabled": true},
                              "Surface3D": {"albedo_color": [0, 0, 1, 1]},
                              "Transform3D": {"position": [0.3, 0, 0]}})");

        render::MeshBlendSettings blend_settings;
        blend_settings.quality = render::MeshBlendQuality::Medium;
        scene3d::Renderer renderer(device, nullptr);
        auto run_frame = [&](const render::MeshBlendSettings& settings, double time) {
            auto frame = renderer.prepare(
                scene.world, static_cast<float>(kSize), static_cast<float>(kSize), 1.0,
                render::Color{.r = 0.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F}, {}, time, {}, {}, {}, {},
                render::RenderMethod::ForwardPlus, false, false, std::nullopt,
                render::DecalFilter::LinearMipmaps, {}, 1.0F, {}, {}, false, settings);
            REQUIRE(frame.has_value());
            if (!frame.has_value()) {
                return;
            }
            frame->scene.mesh_blend = settings;
            REQUIRE(
                device.begin_frame({.target = target, .clear = frame->clear, .scene = frame->scene})
                    .ok());
            REQUIRE(renderer.draw().ok());
            REQUIRE(device.end_frame().ok());
        };

        run_frame(blend_settings, 0.0);
        const render::Stats s1 = device.stats();
        CHECK(s1.scene_material_uploads == 2U);

        run_frame(blend_settings, 0.016);
        const render::Stats s2 = device.stats();
        CHECK(s2.scene_material_uploads - s1.scene_material_uploads == 0U);
        CHECK(s2.scene_instance_uploads - s1.scene_instance_uploads == 0U);

        run_frame(blend_settings, 0.032);
        const render::Stats s3 = device.stats();
        CHECK(s3.scene_material_uploads - s2.scene_material_uploads == 0U);
        CHECK(s3.scene_instance_uploads - s2.scene_instance_uploads == 0U);

        render::MeshBlendSettings disabled = blend_settings;
        disabled.quality = render::MeshBlendQuality::Disabled;
        run_frame(disabled, 0.048);
        const render::Stats s4 = device.stats();
        CHECK(s4.scene_material_uploads - s3.scene_material_uploads == 2U);

        device.destroy_texture(target);
    }
}

TEST_CASE("ModelInstances3D counts all instances in lods_drawn_ when using a coarser LOD") {
    auto lod_model =
        std::make_shared<scene3d::Model>(make_box_model({0.9F, 0.2F, 0.2F, 1.0F}, "unshaded"));
    auto& surf = lod_model->meshes[0].surfaces[0];
    surf.lods.push_back(
        {.distance = 2.0F,
         .indices = std::vector<std::uint32_t>(surf.indices.begin(), surf.indices.begin() + 6)});
    const scene3d::ModelSource models =
        [&](const std::string& path) -> slash::Result<scene3d::SourceModel> {
        if (path == "lod.model.json") {
            return scene3d::SourceModel{.model = lod_model, .version = 1};
        }
        return slash::make_error(slash::ErrorCode::NotFound, "missing model");
    };
    const auto device = render::create_null_device();
    Scene scene;
    scene.create("camera", R"({"Camera3D": {"current": true, "fov": 60},
                               "Transform3D": {"position": [0, 0, 20]}})");
    scene.create("many", R"({"ModelInstances3D": {"mesh": "lod.model.json", "instances": [
                                  {"position": [-2, 0, 0]},
                                  {"position": [0, 0, 0]},
                                  {"position": [2, 0, 0]}]},
                              "Transform3D": {}})");
    scene3d::Renderer renderer(*device, nullptr, models);
    auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, {}, {}, {},
                                  render::RenderMethod::ForwardPlus, false, false, std::nullopt,
                                  render::DecalFilter::LinearMipmaps, {}, 100.0F);
    REQUIRE(frame.has_value());
    CHECK(renderer.meshes() == 3U);
    CHECK(renderer.lods_drawn() == 3U);
}

TEST_CASE("path-traced frames report zero ordinary-mesh lods_drawn") {
    auto lod_model =
        std::make_shared<scene3d::Model>(make_box_model({0.9F, 0.2F, 0.2F, 1.0F}, "unshaded"));
    auto& surf = lod_model->meshes[0].surfaces[0];
    surf.lods.push_back(
        {.distance = 2.0F,
         .indices = std::vector<std::uint32_t>(surf.indices.begin(), surf.indices.begin() + 6)});
    const scene3d::ModelSource models =
        [&](const std::string& path) -> slash::Result<scene3d::SourceModel> {
        if (path == "lod.model.json") {
            return scene3d::SourceModel{.model = lod_model, .version = 1};
        }
        return slash::make_error(slash::ErrorCode::NotFound, "missing model");
    };
    const auto device = render::create_null_device();
    Scene scene;
    scene.create("camera", R"({"Camera3D": {"current": true, "fov": 60},
                               "Transform3D": {"position": [0, 0, 20]}})");
    scene.create("box", R"({"Model3D": {"mesh": "lod.model.json"},
                              "Transform3D": {}})");
    scene3d::Renderer renderer(*device, nullptr, models);
    auto traced = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, {}, {}, {},
                                   render::RenderMethod::ForwardPlus, false, false, std::nullopt,
                                   render::DecalFilter::LinearMipmaps, {}, 100.0F, {}, {}, true);
    REQUIRE(traced.has_value());
    CHECK(traced->scene.mesh_lod_threshold == 0.0F);
    CHECK(renderer.lods_drawn() == 0U);
}

TEST_CASE("scene3d tracks previous transforms for moving ordinary meshes without TAA while keeping "
          "static uploads at zero") {
    class PreviousTrackingDevice final : public render::RenderDevice {
    public:
        explicit PreviousTrackingDevice(std::unique_ptr<render::RenderDevice> inner)
            : inner_(std::move(inner)) {}
        [[nodiscard]] render::Backend backend() const override { return inner_->backend(); }
        [[nodiscard]] bool supports(render::TextureFormat format) const override {
            return inner_->supports(format);
        }
        [[nodiscard]] slash::Result<render::TextureId>
        create_texture(const render::TextureDesc& desc,
                       std::span<const std::uint8_t> texels = {}) override {
            return inner_->create_texture(desc, texels);
        }
        [[nodiscard]] slash::Result<void>
        update_texture(render::TextureId texture, std::span<const std::uint8_t> texels) override {
            return inner_->update_texture(texture, texels);
        }
        [[nodiscard]] slash::Result<void>
        update_texture_region(render::TextureId texture, std::uint32_t x, std::uint32_t y,
                              std::uint32_t width, std::uint32_t height,
                              std::span<const std::uint8_t> texels) override {
            return inner_->update_texture_region(texture, x, y, width, height, texels);
        }
        void destroy_texture(render::TextureId id) override { inner_->destroy_texture(id); }
        [[nodiscard]] slash::Result<render::ShaderId>
        create_shader(const render::CompiledShader& shader) override {
            return inner_->create_shader(shader);
        }
        void destroy_shader(render::ShaderId shader) override { inner_->destroy_shader(shader); }
        [[nodiscard]] slash::Result<render::ParticlesId>
        create_particles(std::uint32_t amount, std::uint32_t trail = 1) override {
            return inner_->create_particles(amount, trail);
        }
        void destroy_particles(render::ParticlesId particles) override {
            inner_->destroy_particles(particles);
        }
        [[nodiscard]] slash::Result<void>
        process_particle_chain(std::span<const render::ParticleRun> chain) override {
            return inner_->process_particle_chain(chain);
        }
        [[nodiscard]] slash::Result<void>
        draw_particles(render::ParticlesId particles, render::TextureId texture,
                       const render::ParticleDraw& look,
                       const render::Material& material) override {
            return inner_->draw_particles(particles, texture, look, material);
        }
        [[nodiscard]] slash::Result<std::vector<render::Particle>>
        read_particles(render::ParticlesId particles) override {
            return inner_->read_particles(particles);
        }
        [[nodiscard]] slash::Result<render::MeshId>
        create_mesh(std::span<const render::Vertex3D> vertices,
                    std::span<const std::uint32_t> indices,
                    std::span<const std::span<const std::uint32_t>> lods = {},
                    std::span<const float> lod_distances = {}) override {
            return inner_->create_mesh(vertices, indices, lods, lod_distances);
        }
        [[nodiscard]] slash::Result<void>
        update_mesh(render::MeshId mesh, std::span<const render::Vertex3D> vertices) override {
            return inner_->update_mesh(mesh, vertices);
        }
        [[nodiscard]] slash::Result<void>
        update_mesh_indices(render::MeshId mesh, std::span<const std::uint32_t> indices) override {
            return inner_->update_mesh_indices(mesh, indices);
        }
        void destroy_mesh(render::MeshId mesh) override { inner_->destroy_mesh(mesh); }
        [[nodiscard]] slash::Result<render::MaterialId>
        create_material(const render::Material3D& material) override {
            return inner_->create_material(material);
        }
        [[nodiscard]] slash::Result<void>
        update_material(render::MaterialId id, const render::Material3D& material) override {
            return inner_->update_material(id, material);
        }
        void destroy_material(render::MaterialId id) override { inner_->destroy_material(id); }
        [[nodiscard]] slash::Result<render::MeshInstanceId>
        create_mesh_instance(const render::MeshInstanceDesc& desc) override {
            return inner_->create_mesh_instance(desc);
        }
        [[nodiscard]] slash::Result<void>
        update_mesh_instance(render::MeshInstanceId id,
                             const render::MeshInstanceDesc& desc) override {
            updates.push_back({desc.transform, desc.previous});
            return inner_->update_mesh_instance(id, desc);
        }
        void destroy_mesh_instance(render::MeshInstanceId id) override {
            inner_->destroy_mesh_instance(id);
        }
        [[nodiscard]] slash::Result<void>
        draw_mesh_instance(render::MeshInstanceId id,
                           const render::MeshInstanceDraw& draw = {}) override {
            return inner_->draw_mesh_instance(id, draw);
        }
        [[nodiscard]] slash::Result<bool> begin_frame(const render::Frame& frame) override {
            return inner_->begin_frame(frame);
        }
        [[nodiscard]] slash::Result<void> draw(render::TextureId texture,
                                               std::span<const render::Vertex2D> vertices,
                                               const render::Material& material) override {
            return inner_->draw(texture, vertices, material);
        }
        [[nodiscard]] slash::Result<void>
        draw_mesh(render::MeshId mesh, const render::Mat4& transform,
                  const render::Material3D& material, std::uint32_t layers = 1,
                  render::ShadowCasting shadows = render::ShadowCasting::On,
                  const std::optional<render::Mat4>& previous = std::nullopt, std::uint32_t lod = 0,
                  float lod_bias = 1.0F) override {
            return inner_->draw_mesh(mesh, transform, material, layers, shadows, previous, lod,
                                     lod_bias);
        }
        [[nodiscard]] slash::Result<void> end_frame() override { return inner_->end_frame(); }
        [[nodiscard]] slash::Result<render::Image>
        read_texture(render::TextureId texture) override {
            return inner_->read_texture(texture);
        }
        render::VsyncMode set_vsync(render::VsyncMode mode) override {
            return inner_->set_vsync(mode);
        }
        [[nodiscard]] render::VsyncMode vsync() const override { return inner_->vsync(); }
        [[nodiscard]] render::Stats stats() const override { return inner_->stats(); }

        std::vector<std::pair<render::Mat4, std::optional<render::Mat4>>> updates;

    private:
        std::unique_ptr<render::RenderDevice> inner_;
    };

    constexpr std::uint32_t kSize = 32;
    auto sw = render::create_software_device();
    REQUIRE(sw != nullptr);
    PreviousTrackingDevice device(std::move(sw));
    const render::TextureId target = make_target(device, kSize, kSize);
    Scene scene;
    scene.create("camera", R"({"Camera3D": {"current": true, "fov": 60},
                               "Transform3D": {"position": [0, 0, 5]}})");
    scene.create("static_box",
                 R"({"BoxGeometry": {"size": [1, 1, 1]}, "Model3D": {},
                     "Surface3D": {"albedo_color": [1, 0, 0, 1], "shading": "unshaded"},
                     "Transform3D": {"position": [-1.5, 0, 0]}})");
    const entt::entity mover =
        scene.create("mover", R"({"BoxGeometry": {"size": [1, 1, 1]}, "Model3D": {},
                     "Surface3D": {"albedo_color": [0, 1, 0, 1], "shading": "unshaded"},
                     "Transform3D": {"position": [0, 0, 0]}})");

    scene3d::Renderer renderer(device, nullptr);
    (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0, 0.0,
                                  false);
    const render::Stats s1 = device.stats();
    (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0, 0.016,
                                  false);
    const render::Stats s2 = device.stats();
    CHECK(s2.scene_instance_uploads - s1.scene_instance_uploads == 0U);
    CHECK(device.updates.empty());

    scene.world.ecs().get<world::Transform3D>(mover).position = {1.0F, 0.0F, 0.0F};
    (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0, 0.032,
                                  false);
    const render::Stats s3 = device.stats();
    CHECK(s3.scene_instance_uploads - s2.scene_instance_uploads == 1U);
    REQUIRE(device.updates.size() == 1U);
    REQUIRE(device.updates[0].second.has_value());
    CHECK((*device.updates[0].second)[12] == doctest::Approx(0.0F));
    CHECK(device.updates[0].first[12] == doctest::Approx(1.0F));

    (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0, 0.048,
                                  false);
    const render::Stats s4 = device.stats();
    CHECK(s4.scene_instance_uploads - s3.scene_instance_uploads == 1U);
    REQUIRE(device.updates.size() == 2U);
    CHECK(!device.updates[1].second.has_value());

    (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0, 0.064,
                                  false);
    const render::Stats s5 = device.stats();
    CHECK(s5.scene_instance_uploads - s4.scene_instance_uploads == 0U);
    CHECK(device.updates.size() == 2U);

    device.destroy_texture(target);
}

TEST_CASE("scene3d tracks previous transforms for moving ModelInstances3D without TAA while "
          "keeping static uploads at zero") {
    class MultiPreviousTrackingDevice final : public render::RenderDevice {
    public:
        explicit MultiPreviousTrackingDevice(std::unique_ptr<render::RenderDevice> inner)
            : inner_(std::move(inner)) {}
        [[nodiscard]] render::Backend backend() const override { return inner_->backend(); }
        [[nodiscard]] bool supports(render::TextureFormat format) const override {
            return inner_->supports(format);
        }
        [[nodiscard]] slash::Result<render::TextureId>
        create_texture(const render::TextureDesc& desc,
                       std::span<const std::uint8_t> texels = {}) override {
            return inner_->create_texture(desc, texels);
        }
        [[nodiscard]] slash::Result<void>
        update_texture(render::TextureId texture, std::span<const std::uint8_t> texels) override {
            return inner_->update_texture(texture, texels);
        }
        [[nodiscard]] slash::Result<void>
        update_texture_region(render::TextureId texture, std::uint32_t x, std::uint32_t y,
                              std::uint32_t width, std::uint32_t height,
                              std::span<const std::uint8_t> texels) override {
            return inner_->update_texture_region(texture, x, y, width, height, texels);
        }
        void destroy_texture(render::TextureId id) override { inner_->destroy_texture(id); }
        [[nodiscard]] slash::Result<render::ShaderId>
        create_shader(const render::CompiledShader& shader) override {
            return inner_->create_shader(shader);
        }
        void destroy_shader(render::ShaderId shader) override { inner_->destroy_shader(shader); }
        [[nodiscard]] slash::Result<render::ParticlesId>
        create_particles(std::uint32_t amount, std::uint32_t trail = 1) override {
            return inner_->create_particles(amount, trail);
        }
        void destroy_particles(render::ParticlesId particles) override {
            inner_->destroy_particles(particles);
        }
        [[nodiscard]] slash::Result<void>
        process_particle_chain(std::span<const render::ParticleRun> chain) override {
            return inner_->process_particle_chain(chain);
        }
        [[nodiscard]] slash::Result<void>
        draw_particles(render::ParticlesId particles, render::TextureId texture,
                       const render::ParticleDraw& look,
                       const render::Material& material) override {
            return inner_->draw_particles(particles, texture, look, material);
        }
        [[nodiscard]] slash::Result<std::vector<render::Particle>>
        read_particles(render::ParticlesId particles) override {
            return inner_->read_particles(particles);
        }
        [[nodiscard]] slash::Result<render::MeshId>
        create_mesh(std::span<const render::Vertex3D> vertices,
                    std::span<const std::uint32_t> indices,
                    std::span<const std::span<const std::uint32_t>> lods = {},
                    std::span<const float> lod_distances = {}) override {
            return inner_->create_mesh(vertices, indices, lods, lod_distances);
        }
        [[nodiscard]] slash::Result<void>
        update_mesh(render::MeshId mesh, std::span<const render::Vertex3D> vertices) override {
            return inner_->update_mesh(mesh, vertices);
        }
        [[nodiscard]] slash::Result<void>
        update_mesh_indices(render::MeshId mesh, std::span<const std::uint32_t> indices) override {
            return inner_->update_mesh_indices(mesh, indices);
        }
        void destroy_mesh(render::MeshId mesh) override { inner_->destroy_mesh(mesh); }
        [[nodiscard]] slash::Result<render::MaterialId>
        create_material(const render::Material3D& material) override {
            return inner_->create_material(material);
        }
        [[nodiscard]] slash::Result<void>
        update_material(render::MaterialId id, const render::Material3D& material) override {
            return inner_->update_material(id, material);
        }
        void destroy_material(render::MaterialId id) override { inner_->destroy_material(id); }
        [[nodiscard]] slash::Result<render::MeshInstanceId>
        create_mesh_instance(const render::MeshInstanceDesc& desc) override {
            return inner_->create_mesh_instance(desc);
        }
        [[nodiscard]] slash::Result<void>
        update_mesh_instance(render::MeshInstanceId id,
                             const render::MeshInstanceDesc& desc) override {
            return inner_->update_mesh_instance(id, desc);
        }
        [[nodiscard]] slash::Result<render::MeshInstanceId>
        create_mesh_instances(const render::MultiMeshInstanceDesc& desc) override {
            return inner_->create_mesh_instances(desc);
        }
        [[nodiscard]] slash::Result<void>
        update_mesh_instances(render::MeshInstanceId id,
                              const render::MultiMeshInstanceDesc& desc) override {
            RecordedUpdate rec;
            rec.transforms.assign(desc.transforms.begin(), desc.transforms.end());
            rec.previous.assign(desc.previous_transforms.begin(), desc.previous_transforms.end());
            updates.push_back(std::move(rec));
            return inner_->update_mesh_instances(id, desc);
        }
        void destroy_mesh_instance(render::MeshInstanceId id) override {
            inner_->destroy_mesh_instance(id);
        }
        [[nodiscard]] slash::Result<void>
        draw_mesh_instance(render::MeshInstanceId id,
                           const render::MeshInstanceDraw& draw = {}) override {
            return inner_->draw_mesh_instance(id, draw);
        }
        [[nodiscard]] slash::Result<bool> begin_frame(const render::Frame& frame) override {
            return inner_->begin_frame(frame);
        }
        [[nodiscard]] slash::Result<void> draw(render::TextureId texture,
                                               std::span<const render::Vertex2D> vertices,
                                               const render::Material& material) override {
            return inner_->draw(texture, vertices, material);
        }
        [[nodiscard]] slash::Result<void>
        draw_mesh(render::MeshId mesh, const render::Mat4& transform,
                  const render::Material3D& material, std::uint32_t layers = 1,
                  render::ShadowCasting shadows = render::ShadowCasting::On,
                  const std::optional<render::Mat4>& previous = std::nullopt, std::uint32_t lod = 0,
                  float lod_bias = 1.0F) override {
            return inner_->draw_mesh(mesh, transform, material, layers, shadows, previous, lod,
                                     lod_bias);
        }
        [[nodiscard]] slash::Result<void> end_frame() override { return inner_->end_frame(); }
        [[nodiscard]] slash::Result<render::Image>
        read_texture(render::TextureId texture) override {
            return inner_->read_texture(texture);
        }
        render::VsyncMode set_vsync(render::VsyncMode mode) override {
            return inner_->set_vsync(mode);
        }
        [[nodiscard]] render::VsyncMode vsync() const override { return inner_->vsync(); }
        [[nodiscard]] render::Stats stats() const override { return inner_->stats(); }

        struct RecordedUpdate {
            std::vector<render::Mat4> transforms;
            std::vector<render::Mat4> previous;
        };
        std::vector<RecordedUpdate> updates;

    private:
        std::unique_ptr<render::RenderDevice> inner_;
    };

    constexpr std::uint32_t kSize = 32;
    auto sw = render::create_software_device();
    REQUIRE(sw != nullptr);
    MultiPreviousTrackingDevice device(std::move(sw));
    const render::TextureId target = make_target(device, kSize, kSize);
    const auto model =
        std::make_shared<scene3d::Model>(make_box_model({0.9F, 0.2F, 0.2F, 1.0F}, "unshaded"));
    const scene3d::ModelSource models =
        [&](const std::string& path) -> slash::Result<scene3d::SourceModel> {
        if (path == "pillar.model.json") {
            return scene3d::SourceModel{.model = model, .version = 1};
        }
        return slash::make_error(slash::ErrorCode::NotFound, "missing model");
    };
    Scene scene;
    scene.create("camera", R"({"Camera3D": {"current": true, "fov": 60},
                               "Transform3D": {"position": [0, 0, 5]}})");
    scene.create("many", R"({"ModelInstances3D": {"mesh": "pillar.model.json", "instances": [
                                {"position": [-1.5, 0, 0]},
                                {"position": [0.5, 0, 0]}]},
                             "Transform3D": {}})");

    scene3d::Renderer renderer(device, nullptr, models);
    (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0, 0.0,
                                  false);
    const render::Stats s1 = device.stats();
    (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0, 0.016,
                                  false);
    const render::Stats s2 = device.stats();
    CHECK(s2.scene_instance_uploads - s1.scene_instance_uploads == 0U);
    CHECK(device.updates.empty());

    const entt::entity many = scene.world.find("many");
    auto& multi = scene.world.ecs().get<world::ModelInstances3D>(many);
    multi.instances[1].position = {1.5F, 0.0F, 0.0F};
    (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0, 0.032,
                                  false);
    const render::Stats s3 = device.stats();
    CHECK(s3.scene_instance_uploads - s2.scene_instance_uploads > 0U);
    REQUIRE(device.updates.size() == 1U);
    REQUIRE(device.updates[0].transforms.size() == 2U);
    REQUIRE(device.updates[0].previous.size() == 2U);
    CHECK(device.updates[0].previous[0][12] == doctest::Approx(-1.5F));
    CHECK(device.updates[0].transforms[0][12] == doctest::Approx(-1.5F));
    CHECK(device.updates[0].previous[1][12] == doctest::Approx(0.5F));
    CHECK(device.updates[0].transforms[1][12] == doctest::Approx(1.5F));

    (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0, 0.048,
                                  false);
    const render::Stats s4 = device.stats();
    CHECK(s4.scene_instance_uploads - s3.scene_instance_uploads > 0U);
    REQUIRE(device.updates.size() == 2U);
    CHECK(device.updates[1].previous.empty());

    (void)render_persistent_frame(renderer, device, target, scene.world, kSize, kSize, 1.0, 0.064,
                                  false);
    const render::Stats s5 = device.stats();
    CHECK(s5.scene_instance_uploads - s4.scene_instance_uploads == 0U);
    CHECK(device.updates.size() == 2U);

    device.destroy_texture(target);
}
