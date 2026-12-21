
#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/canvas/distortion.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/core/math.hpp"
#include "slash/physics2d/physics2d.hpp"
#include "slash/physics3d/physics3d.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/serialize.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/tree3d.hpp"
#include "slash/world/vfx.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace asset = slash::asset;
namespace canvas = slash::canvas;
namespace command = slash::command;
namespace json = slash::json;
namespace physics2d = slash::physics2d;
namespace physics3d = slash::physics3d;
namespace world = slash::world;
using slash::Vec2;
using slash::Vec2f;
using slash::Vec3;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE(parsed.ok());
    return std::move(parsed).value();
}

constexpr std::string_view kBoom = R"({"format": 1, "name": "Boom", "duration": 1.5,
    "parameters": {"intensity": 1, "color": [1, 0.6, 0.2, 1]},
    "layers": [
        {"name": "flash", "duration": 0.3,
         "components": {"PointLight3D": {"light_color": "=color", "omni_range": 6}},
         "curves": {"PointLight3D/light_energy": [[0, "=8 * intensity"], [0.3, 0]]}},
        {"name": "sparks", "duration": 0.5,
         "components": {"Emitter3D": {"amount": "=40 * intensity", "lifetime": 0.6,
                                           "explosiveness": 1}}},
        {"name": "smoke", "start": 0.2, "detail": 0.75, "offset": [0, 0.5, 0],
         "components": {"Emitter3D": {"amount": 30, "lifetime": 1}}},
        {"name": "scorch", "start": 0.1, "world": true,
         "components": {"Decal": {"size": [2, 1, 2]}}},
        {"name": "shake", "duration": 0.4,
         "components": {"CameraShake": {"strength": 0.2, "frequency": 20}},
         "curves": {"CameraShake/strength": {"keys": [[0, 0.2], [0.4, 0]], "ease": "smooth"}}}],
    "lod": [{"distance": 30, "detail": 0.5}, {"distance": 80, "detail": 0.2}],
    "budget": {"particles": 60, "lights": 1}})";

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
    std::vector<world::Event> events;

    Scene() {
        world::register_builtin_components(components);
        canvas::install(world, assets);
        world.set_event_listener([this](const world::Event& event) { events.push_back(event); });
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

    void step(int ticks) {
        for (int i = 0; i < ticks; ++i) {
            world.step(1.0 / 60.0);
        }
    }

    [[nodiscard]] bool has(std::string_view id) const { return world.find(id) != entt::null; }

    [[nodiscard]] int count(std::string_view kind) const {
        return static_cast<int>(std::ranges::count_if(
            events, [&](const world::Event& event) { return event.kind == kind; }));
    }
};

std::vector<std::string> messages(const std::vector<json::ValidationError>& errors) {
    std::vector<std::string> out;
    out.reserve(errors.size());
    for (const auto& error : errors) {
        out.push_back(error.path + ": " + error.message);
    }
    return out;
}

}

TEST_CASE("vfx: recipes parse, and validation finds expressions, names and keys out of order") {
    const json::Value doc = parse(kBoom);
    CHECK(world::validate_vfx(doc).empty());
    auto recipe = world::parse_vfx(doc);
    REQUIRE(recipe.ok());
    const world::VfxRecipe& boom = recipe.value();
    CHECK(boom.name == "Boom");
    CHECK(boom.dimension == "3d");
    CHECK(boom.duration == doctest::Approx(1.5));
    REQUIRE(boom.layers.size() == 5);
    CHECK(boom.layers[1].name == "sparks");
    CHECK(boom.layers[2].detail == doctest::Approx(0.75));
    CHECK(boom.layers[3].world);
    REQUIRE(boom.layers[4].curves.size() == 1);
    CHECK(boom.layers[4].curves[0].ease == "smooth");
    CHECK(boom.lod.size() == 2);
    CHECK(boom.budget.particles == 60);
    CHECK(world::vfx_layer_length(boom, boom.layers[2]) == doctest::Approx(1.3));

    const auto bad = messages(world::validate_vfx(parse(R"({"format": 1, "layers": [
        {"name": "a", "components": {"PointLight3D": {"light_energy": "=2 *"}}},
        {"name": "a", "components": {},
         "curves": {"PointLight3D/light_energy": [[0.5, 1], [0.2, 0]]}}],
        "lod": [{"distance": 50, "detail": 0.5}, {"distance": 10, "detail": 0.2}]})")));
    REQUIRE(bad.size() == 4);
    CHECK(bad[0].starts_with("/layers/1/name: another layer"));
    CHECK(bad[1].starts_with("/layers/1/curves/PointLight3D~1light_energy: keys"));
    CHECK(bad[2].starts_with("/lod/1: levels go nearest first"));
    CHECK(bad[3].starts_with("/layers/0/components/PointLight3D/light_energy: at character 4"));
    CHECK_FALSE(world::validate_vfx(parse(R"({"format": 1, "layers": [
        {"name": "bad name", "components": {}}]})"))
                    .empty());
}

TEST_CASE("vfx: values work out over parameters, and particles thin with detail") {
    auto recipe = world::parse_vfx(parse(kBoom));
    REQUIRE(recipe.ok());
    const world::VfxRecipe& boom = recipe.value();
    const json::Value params = world::vfx_parameters(boom, parse(R"({"intensity": 2})"));
    CHECK(params.find("intensity")->as_double() == doctest::Approx(2.0));
    CHECK(params.find("color")->as_array().size() == 4);
    auto sixteen = world::vfx_value(json::Value("=8 * intensity"), params, 1.0F);
    REQUIRE(sixteen.ok());
    CHECK(sixteen.value().is_integral());
    CHECK(sixteen.value().as_int() == 16);
    auto mixed =
        world::vfx_value(parse(R"([1, "=detail", {"x": "=intensity / 4.0"}])"), params, 0.5F);
    REQUIRE(mixed.ok());
    CHECK(mixed.value().as_array()[1].as_double() == doctest::Approx(0.5));
    CHECK(mixed.value().as_array()[2].find("x")->as_double() == doctest::Approx(0.5));
    CHECK_FALSE(world::vfx_value(json::Value("=nope + 1"), params, 1.0F).ok());

    auto full = world::vfx_components(boom.layers[1], params, 1.0F);
    REQUIRE(full.ok());
    CHECK(full.value().find("Emitter3D")->find("amount")->as_int() == 80);
    auto half = world::vfx_components(boom.layers[1], params, 0.5F);
    REQUIRE(half.ok());
    CHECK(half.value().find("Emitter3D")->find("amount")->as_int() == 40);
    auto none = world::vfx_components(boom.layers[1], params, 0.0F);
    REQUIRE(none.ok());
    CHECK(none.value().find("Emitter3D")->find("amount")->as_int() == 1);

    auto energy = world::vfx_curve_value(boom.layers[0].curves[0], 0.15F, 0.3F, params, 1.0F);
    REQUIRE(energy.ok());
    CHECK(energy.value().as_double() == doctest::Approx(8.0));
    auto shake = world::vfx_curve_value(boom.layers[4].curves[0], 0.1F, 0.4F, params, 1.0F);
    REQUIRE(shake.ok());
    CHECK(shake.value().as_double() > 0.15);
    CHECK(shake.value().as_double() < 0.2);

    CHECK(world::vfx_detail(boom, 0.0F) == doctest::Approx(1.0));
    CHECK(world::vfx_detail(boom, 40.0F) == doctest::Approx(0.5));
    CHECK(world::vfx_detail(boom, 100.0F) == doctest::Approx(0.2));
}

TEST_CASE("vfx: cost is the busiest moment, and the budget says what goes past it") {
    auto recipe = world::parse_vfx(parse(kBoom));
    REQUIRE(recipe.ok());
    const world::VfxRecipe& boom = recipe.value();
    auto cost = world::vfx_cost(boom, world::vfx_parameters(boom, json::Object{}), 1.0F);
    REQUIRE(cost.ok());
    CHECK(cost.value().particles == 70);
    CHECK(cost.value().lights == 1);
    CHECK(cost.value().decals == 1);
    CHECK(cost.value().layers == 5);
    CHECK(world::vfx_over_budget(boom, cost.value()) ==
          std::vector<std::string>{"particles: 70 of 60"});
    auto far = world::vfx_cost(boom, world::vfx_parameters(boom, json::Object{}), 0.5F);
    REQUIRE(far.ok());
    CHECK(far.value().particles == 20);
    CHECK(far.value().layers == 4);
    CHECK(world::vfx_over_budget(boom, far.value()).empty());
}

TEST_CASE("vfx: an effect plays its layers as entities under it on its timeline") {
    Scene scene;
    scene.files["boom.vfx.json"] = std::string(kBoom);
    scene.create("camera", R"({"Transform3D": {"position": [0, 1, 10]},
                               "Camera3D": {"current": true}})");
    const entt::entity boom = scene.create("boom", R"({"Transform3D": {"position": [2, 0, 0]},
                    "VisualEffect3D": {"recipe": "boom.vfx.json",
                                       "parameters": {"intensity": 2}}})");
    const auto& ecs = scene.world.ecs();
    scene.step(1);
    CHECK(scene.count("vfx_started") == 1);
    const entt::entity flash = world::vfx_layer_entity(scene.world, boom, "flash");
    REQUIRE((flash != entt::null));
    CHECK(scene.world.id_of(flash) == "boom_flash");
    CHECK(ecs.get<const world::VfxPart>(flash).effect == "boom");
    const auto& children = ecs.get<const world::Transform3D>(boom).children;
    CHECK(std::ranges::find(children, flash) != children.end());
    CHECK(world::Tree3D(scene.world).global(flash).origin.x == doctest::Approx(2.0));
    CHECK(ecs.get<const world::PointLight3D>(flash).light_energy ==
          doctest::Approx(16.0F * (1.0F - (1.0F / 60.0F / 0.3F))).epsilon(0.01));
    CHECK(ecs.get<const world::PointLight3D>(flash).light_color.x == doctest::Approx(1.0));
    const entt::entity sparks = world::vfx_layer_entity(scene.world, boom, "sparks");
    REQUIRE((sparks != entt::null));
    CHECK(ecs.get<const world::Emitter3D>(sparks).amount == 80);
    CHECK_FALSE(scene.has("boom_smoke"));

    scene.step(12);
    REQUIRE(scene.has("boom_smoke"));
    CHECK(world::Tree3D(scene.world).global(scene.world.find("boom_smoke")).origin.y ==
          doctest::Approx(0.5));
    const entt::entity scorch = scene.world.find("boom_scorch");
    REQUIRE((scorch != entt::null));
    CHECK(ecs.get<const world::Transform3D>(scorch).top_level);
    CHECK(ecs.get<const world::Transform3D>(scorch).position.x == doctest::Approx(2.0));

    scene.step(6);
    CHECK_FALSE(scene.has("boom_flash"));
    CHECK(std::ranges::find(ecs.get<const world::Transform3D>(boom).children, flash) ==
          ecs.get<const world::Transform3D>(boom).children.end());
    scene.step(12);
    REQUIRE(scene.has("boom_sparks"));
    CHECK_FALSE(ecs.get<const world::Emitter3D>(sparks).emitting);
    CHECK(ecs.get<const world::VfxPart>(sparks).linger > 0.0F);
    CHECK((world::vfx_layer_entity(scene.world, boom, "sparks") == entt::null));
    scene.step(42);
    CHECK_FALSE(scene.has("boom_sparks"));

    scene.step(18);
    CHECK(scene.count("vfx_finished") == 1);
    CHECK_FALSE(ecs.get<const world::VisualEffect3D>(boom).playing);
    CHECK(ecs.get<const world::VisualEffect3D>(boom).time == doctest::Approx(1.5));
    CHECK_FALSE(scene.has("boom_scorch"));
    CHECK(scene.has("boom_smoke"));
    scene.step(70);
    CHECK_FALSE(scene.has("boom_smoke"));
    CHECK(scene.has("boom"));
    CHECK(scene.count("vfx_finished") == 1);
}

TEST_CASE("vfx: far from the camera layers drop and particles thin; one-shots free themselves") {
    Scene scene;
    scene.files["boom.vfx.json"] = std::string(kBoom);
    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 40]},
                               "Camera3D": {"current": true}})");
    const entt::entity boom = scene.create("boom", R"({"Transform3D": {},
                    "VisualEffect3D": {"recipe": "boom.vfx.json", "free_on_finish": true}})");
    scene.step(20);
    const auto& ecs = scene.world.ecs();
    CHECK_FALSE(scene.has("boom_smoke"));
    const entt::entity sparks = world::vfx_layer_entity(scene.world, boom, "sparks");
    REQUIRE((sparks != entt::null));
    CHECK(ecs.get<const world::Emitter3D>(sparks).amount == 20);
    scene.world.ecs().get<world::VisualEffect3D>(boom).lod_bias = 4.0F;
    scene.step(1);
    CHECK(scene.has("boom_smoke"));

    scene.step(100);
    CHECK(scene.count("vfx_finished") == 1);
    CHECK(scene.has("boom"));
    scene.step(70);
    CHECK_FALSE(scene.has("boom_smoke"));
    CHECK_FALSE(scene.has("boom"));
}

TEST_CASE("vfx: a looping effect starts its layers again each cycle with new seeds") {
    Scene scene;
    scene.files["torch.vfx.json"] = R"({"format": 1, "duration": 0.5, "loop": true,
        "layers": [{"name": "embers", "duration": 0.25,
                    "components": {"Emitter3D": {"amount": 4, "lifetime": 0.1, "seed": 3}}}]})";
    const entt::entity torch = scene.create("torch", R"({"Transform3D": {},
                     "VisualEffect3D": {"recipe": "torch.vfx.json", "seed": 10}})");
    const auto& ecs = scene.world.ecs();
    scene.step(1);
    const entt::entity first = world::vfx_layer_entity(scene.world, torch, "embers");
    REQUIRE((first != entt::null));
    CHECK(ecs.get<const world::Emitter3D>(first).seed == 13);
    scene.step(30);
    const entt::entity second = world::vfx_layer_entity(scene.world, torch, "embers");
    REQUIRE((second != entt::null));
    CHECK((second != first));
    CHECK(ecs.get<const world::VfxPart>(second).cycle == 1);
    CHECK(ecs.get<const world::Emitter3D>(second).seed == 13 + 7919);
    CHECK(scene.count("vfx_finished") == 0);
    CHECK(ecs.get<const world::VisualEffect3D>(torch).playing);
    scene.world.ecs().get<world::VisualEffect3D>(torch).playing = false;
    scene.step(30);
    CHECK((world::vfx_layer_entity(scene.world, torch, "embers") == entt::null));
}

TEST_CASE("vfx: a 2D effect plays in pixels, flashes the screen and shakes the camera") {
    Scene scene;
    scene.files["hit.vfx.json"] = R"({"format": 1, "dimension": "2d", "duration": 0.5,
        "layers": [
            {"name": "sparks", "duration": 0.2, "offset": [10, 0],
             "components": {"Emitter2D": {"amount": 12, "lifetime": 0.3}}},
            {"name": "glow", "duration": 0.3,
             "components": {"PointLight2D": {"energy": 2}},
             "curves": {"PointLight2D/energy": [[0, 2], [0.3, 0]]}},
            {"name": "flash", "duration": 0.2,
             "components": {"Widget": {"anchor_right": 1, "anchor_bottom": 1},
                            "ColorFill": {"color": [1, 1, 1, 0.8]}},
             "curves": {"ColorFill/color/a": [[0, 0.8], [0.2, 0]]}},
            {"name": "shake", "duration": 0.3,
             "components": {"CameraShake": {"strength": 6, "frequency": 25}}}]})";
    const entt::entity camera =
        scene.create("camera", R"({"Transform2D": {}, "Camera2D": {"offset": [5, 0]}})");
    const entt::entity hit = scene.create("hit", R"({"Transform2D": {"position": [100, 50]},
                   "VisualEffect2D": {"recipe": "hit.vfx.json"}})");
    const auto& ecs = scene.world.ecs();
    scene.step(6);
    const entt::entity sparks = world::vfx_layer_entity(scene.world, hit, "sparks");
    REQUIRE((sparks != entt::null));
    CHECK(ecs.get<const world::Transform2D>(sparks).position.x == doctest::Approx(10.0));
    CHECK(ecs.get<const world::Emitter2D>(sparks).amount == 12);
    const entt::entity glow = world::vfx_layer_entity(scene.world, hit, "glow");
    REQUIRE((glow != entt::null));
    CHECK(ecs.get<const world::PointLight2D>(glow).energy == doctest::Approx(4.0 / 3.0));
    const entt::entity flash = world::vfx_layer_entity(scene.world, hit, "flash");
    REQUIRE((flash != entt::null));
    CHECK_FALSE(ecs.all_of<world::Transform2D>(flash));
    CHECK(ecs.get<const world::ColorFill>(flash).color.w == doctest::Approx(0.4));
    const Vec2 shaken = ecs.get<const world::Camera2D>(camera).offset;
    CHECK((shaken.x != 5.0F || shaken.y != 0.0F));
    const world::CameraShakeOffsets offsets = world::camera_shake_offsets(scene.world);
    CHECK(shaken.x - offsets.camera_2d.x == doctest::Approx(5.0));
    CHECK(std::abs(offsets.camera_2d.x) <= 6.0F);
    scene.step(20);
    CHECK(ecs.get<const world::Camera2D>(camera).offset.x == doctest::Approx(5.0));
    CHECK(ecs.get<const world::Camera2D>(camera).offset.y == doctest::Approx(0.0));
    CHECK_FALSE(scene.has("hit_flash"));
}

TEST_CASE("vfx: damage profiles play an effect where hits land, as hard as they hit") {
    Scene scene;
    physics3d::install(scene.world);
    physics2d::install(scene.world);
    scene.files["sparks.vfx.json"] = R"vfx({"format": 1, "duration": 0.3,
        "parameters": {"strength": 1},
        "layers": [{"name": "burst", "components": {"Emitter3D": {
            "amount": "=round(30 * strength)", "lifetime": 0.2, "one_shot": true}}}]})vfx";
    scene.files["chips.vfx.json"] = R"({"format": 1, "dimension": "2d", "duration": 0.2,
        "layers": [{"name": "burst", "components": {"Emitter2D": {"amount": 6}}}]})";
    scene.files["metal.damage.json"] = R"({"format": 1, "material": "metal", "health": 1000,
        "deform": {"dent": 0, "hole": 0, "carve": 0},
        "effects": {"hit_scale": 20, "hit": {"debris": {"amount": 0}, "dust": {"amount": 0},
                                             "vfx": "sparks.vfx.json"}}})";
    scene.files["wood.damage.json"] = R"({"format": 1, "material": "wood", "health": 1000,
        "deform": {"dent": 0, "hole": 0, "carve": 0},
        "effects": {"hit": {"debris": {"amount": 0}, "dust": {"amount": 0},
                            "vfx": "chips.vfx.json"}}})";
    const entt::entity plate = scene.create("plate", R"({
        "Transform3D": {"position": [0, 0.5, 0]}, "StaticBody3D": {},
        "Collider3D": {"shape": "box", "size": [1, 1, 1]},
        "BoxGeometry": {"size": [1, 1, 1]}, "Model3D": {},
        "Destructible3D": {"profile": "metal.damage.json"}})");
    const entt::entity crate = scene.create("crate", R"({
        "Transform2D": {"position": [300, 0]}, "StaticBody2D": {},
        "Collider2D": {"shape": "rectangle", "size": [64, 64]},
        "Polygon2D": {"polygon": [[-32, -32], [32, -32], [32, 32], [-32, 32]]},
        "Destructible2D": {"profile": "wood.damage.json"}})");
    scene.step(1);
    auto hit = physics3d::damage_body(scene.world, plate, 10.0F, "blunt", Vec3{0, 0.5F, 0.5F});
    REQUIRE(hit.ok());
    REQUIRE(std::ranges::find(hit.value().effects, "plate_vfx") != hit.value().effects.end());
    const auto& ecs = scene.world.ecs();
    const entt::entity effect = scene.world.find("plate_vfx");
    REQUIRE((effect != entt::null));
    const double strength =
        ecs.get<const world::VisualEffect3D>(effect).parameters.find("strength")->as_double();
    CHECK(strength > 0.0);
    CHECK(strength < 1.0);
    CHECK(ecs.get<const world::Transform3D>(effect).position.z == doctest::Approx(0.5));
    scene.step(1);
    const entt::entity burst = world::vfx_layer_entity(scene.world, effect, "burst");
    REQUIRE((burst != entt::null));
    CHECK(ecs.get<const world::Emitter3D>(burst).amount == std::lround(30.0 * strength));
    auto chipped =
        physics2d::damage_body_2d(scene.world, crate, 10.0F, "blunt", Vec2{332.0F, 0.0F});
    REQUIRE(chipped.ok());
    CHECK(scene.has("crate_vfx"));
    CHECK(ecs.all_of<world::VisualEffect2D>(scene.world.find("crate_vfx")));
    scene.step(90);
    CHECK_FALSE(scene.has("plate_vfx"));
    CHECK_FALSE(scene.has("crate_vfx"));
    CHECK(scene.count("vfx_failed") == 0);
}

TEST_CASE("vfx: an effect that can't play says so once") {
    Scene scene;
    scene.files["flat.vfx.json"] = R"({"format": 1, "dimension": "2d",
        "layers": [{"name": "a", "components": {"PointLight2D": {}}}]})";
    scene.create("lost", R"({"Transform3D": {}, "VisualEffect3D": {"recipe": "nope.vfx.json"}})");
    scene.create("wrong", R"({"Transform3D": {}, "VisualEffect3D": {"recipe": "flat.vfx.json"}})");
    scene.create("odd", R"({"Transform2D": {}, "VisualEffect2D": {"recipe": "flat.vfx.json"}})");
    scene.files["odd.vfx.json"] = "";
    scene.step(5);
    CHECK(scene.count("vfx_failed") == 2);
    const auto wrong = std::ranges::find_if(scene.events, [](const world::Event& event) {
        return event.kind == "vfx_failed" && event.id == "wrong";
    });
    REQUIRE(wrong != scene.events.end());
    CHECK(wrong->data.find("error")->as_string().find("2d effect") != std::string::npos);
    CHECK(scene.has("odd_a"));
}

namespace {

struct Project {
    std::string root;
    world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;

    explicit Project(std::string name) : root(std::move(name)) {
        std::filesystem::remove_all(root);
        const std::map<std::string, std::string_view> files{
            {"fx/boom.vfx.json", kBoom},
            {"fx/broken.vfx.json", R"({"format": 1, "duration": 1, "layers": [
                {"name": "late", "start": 2, "components": {"PointLigth3D": {}}},
                {"name": "fine", "detail": 1, "components": {"PointLight3D": {}},
                 "curves": {"SpotLight3D/light_energy": [[0, 1]]}}],
                "lod": [{"distance": 0, "detail": 0.5}]})"},
            {"main.scene.json", R"({"format": 1, "entities": {
                "camera": {"components": {"Transform3D": {"position": [0, 1, 10]},
                                          "Camera3D": {"current": true}}},
                "hero": {"components": {"Transform3D": {"position": [4, 0, 0]}}},
                "torch": {"components": {"Transform3D": {},
                    "VisualEffect3D": {"recipe": "fx/missing.vfx.json"}}}}})"}};
        for (const auto& [file, text] : files) {
            const std::string path = root + "/" + file;
            REQUIRE(slash::platform::create_directories(
                        std::filesystem::path(path).parent_path().string())
                        .ok());
            REQUIRE(slash::platform::write_file(path, text).ok());
        }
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

    json::Value ok(std::string_view name, std::string_view params = "{}") const {
        command::Reply reply = session->call(name, parse(params));
        REQUIRE_MESSAGE(reply.ok, reply.message);
        return std::move(reply.value);
    }

    command::Reply call(std::string_view name, std::string_view params) const {
        return session->call(name, parse(params));
    }
};

}

TEST_CASE("vfx commands: play an effect, read its state, check recipes and preview one") {
    Project project("command_vfx_project");
    const json::Value played =
        project.ok("vfx.play", R"({"recipe": "fx/boom.vfx.json", "at": [0, 0, -2],
                                   "parameters": {"intensity": 0.5}})");
    CHECK(played.find("id")->as_string() == "boom");
    CHECK(played.find("layers")->as_int() == 5);
    CHECK(project
              .ok("vfx.play", R"({"recipe": "fx/boom.vfx.json", "parent": "hero",
                                     "free_on_finish": false})")
              .find("id")
              ->as_string() == "boom_2");
    const auto bad_param = project.call("vfx.play", R"({"recipe": "fx/boom.vfx.json",
                                                        "parameters": {"intensty": 1}})");
    CHECK_FALSE(bad_param.ok);
    CHECK(bad_param.message.find("did you mean \"intensity\"") != std::string::npos);
    CHECK_FALSE(project.call("vfx.play", R"({"recipe": "fx/boom.vfx.json", "at": [1, 2]})").ok);
    CHECK_FALSE(project.call("vfx.play", R"({"recipe": "fx/boom.vfx.json", "bone": "hand"})").ok);
    CHECK_FALSE(project.call("vfx.play", R"({"recipe": "fx/boom.vfx.json", "parent": "heor"})").ok);

    project.ok("vfx.play", R"({"recipe": "fx/boom.vfx.json", "parent": "hero", "id": "burst"})");
    project.ok("step", R"({"ticks": 3})");
    const json::Value state = project.ok("vfx.state", R"({"ids": ["boom"]})");
    const json::Value* boom = state.find("effects")->find("boom");
    REQUIRE(boom != nullptr);
    CHECK(boom->find("playing")->as_bool());
    CHECK(boom->find("detail")->as_double() == doctest::Approx(1.0));
    CHECK(boom->find("layers")->find("flash")->as_string() == "boom_flash");
    CHECK(boom->find("layers")->find("smoke") == nullptr);
    CHECK(state.find("shake_3d") != nullptr);
    CHECK(project.ok("vfx.state").find("effects")->find("torch")->find("error") != nullptr);

    project.ok("step", R"({"ticks": 200})");
    CHECK(project.ok("vfx.state").find("effects")->find("boom") == nullptr);
    CHECK(project.ok("vfx.state").find("effects")->find("burst") == nullptr);
    const world::World& w = project.session->world();
    CHECK(w.ecs().get<const world::Transform3D>(w.find("hero")).children.size() == 1);
    CHECK(project.ok("vfx.state").find("effects")->find("boom_2")->find("finished")->as_bool());

    const json::Value checked = project.ok("vfx.check");
    const json::Value* recipe = checked.find("recipes")->find("fx/boom.vfx.json");
    REQUIRE(recipe != nullptr);
    CHECK(recipe->find("cost")->find("particles")->as_int() == 70);
    CHECK(recipe->find("over_budget")->as_array().front().as_string() == "particles: 70 of 60");
    CHECK(recipe->find("lod")->as_array().size() == 2);
    REQUIRE(checked.find("effects") != nullptr);
    CHECK(checked.find("effects")->as_array().front().find("id")->as_string() == "torch");
    const json::Value broken = project.ok("vfx.check", R"({"recipe": "fx/broken.vfx.json"})");
    const json::Value& warnings =
        *broken.find("recipes")->find("fx/broken.vfx.json")->find("warnings");
    REQUIRE(warnings.as_array().size() == 4);
    CHECK(warnings.as_array()[0].as_string().find("never plays") != std::string::npos);
    CHECK(warnings.as_array()[1].as_string().find("did you mean \"PointLight3D\"") !=
          std::string::npos);
    CHECK(warnings.as_array()[2].as_string().find("more detail") != std::string::npos);
    CHECK(warnings.as_array()[3].as_string().find("SpotLight3D/light_energy") != std::string::npos);

    const json::Value preview =
        project.ok("vfx.preview", R"({"recipe": "fx/boom.vfx.json", "times": [0.1, 0.35, 1.0],
                           "capture": {"at": 0.1, "size": [64, 48]}})");
    const json::Array& samples = preview.find("samples")->as_array();
    REQUIRE(samples.size() == 3);
    CHECK(samples[0].find("layers")->as_array().size() == 4);
    CHECK(samples[0].find("light")->as_double() > 0.0);
    CHECK(samples[0].find("particles")->as_int() > 0);
    CHECK(samples[0].find("shake") != nullptr);
    CHECK(samples[1].find("light") == nullptr);
    CHECK(samples[2].find("layers")->as_array().size() == 2);
    CHECK(preview.find("events")->as_array().front().find("kind")->as_string() == "vfx_started");
    CHECK(preview.find("capture")->find("out")->as_string() == "previews/boom.png");
    CHECK(std::filesystem::exists(project.root + "/previews/boom.png"));
    const json::Value far = project.ok(
        "vfx.preview", R"({"recipe": "fx/boom.vfx.json", "times": [0.3], "distance": 50})");
    const json::Array& layers = far.find("samples")->as_array()[0].find("layers")->as_array();
    CHECK(std::ranges::find(layers, json::Value("smoke")) == layers.end());
}

TEST_CASE("vfx distortion: each mode moves the picture inside its radius and nothing outside") {
    using canvas::Distortion;
    using canvas::DistortionMode;
    const auto one = [](DistortionMode mode) {
        return std::array<Distortion, 1>{Distortion{.center = {100.0F, 100.0F},
                                                    .radius = 50.0F,
                                                    .mode = mode,
                                                    .strength = 8.0F,
                                                    .progress = 0.5F,
                                                    .width = 0.2F,
                                                    .frequency = 3.0F,
                                                    .speed = 1.0F,
                                                    .seed = 7}};
    };
    for (const DistortionMode mode : {DistortionMode::Heat, DistortionMode::Shockwave,
                                      DistortionMode::Ripple, DistortionMode::Lens}) {
        const auto d = one(mode);
        const Vec2f outside = canvas::distortion_offset(d, {160.0F, 100.0F}, 0.3);
        CHECK(outside.x == 0.0F);
        CHECK(outside.y == 0.0F);
        const Vec2f a = canvas::distortion_offset(d, {112.0F, 93.0F}, 1.25);
        const Vec2f b = canvas::distortion_offset(d, {112.0F, 93.0F}, 1.25);
        CHECK(a.x == b.x);
        CHECK(a.y == b.y);
    }
    const auto shock = one(DistortionMode::Shockwave);
    CHECK(canvas::distortion_offset(shock, {128.0F, 100.0F}, 0.0).x < -1.0F);
    CHECK(canvas::distortion_offset(shock, {122.0F, 100.0F}, 0.0).x > 1.0F);
    CHECK(canvas::distortion_offset(shock, {105.0F, 100.0F}, 0.0).x == 0.0F);
    CHECK(std::abs(canvas::distortion_offset(shock, {125.0F, 100.0F}, 0.0).x) < 1e-4F);
    float most = 0.0F;
    for (int i = 0; i < 500; ++i) {
        const float x = 100.0F + (static_cast<float>(i) * 0.1F);
        most = std::max(most, std::abs(canvas::distortion_offset(shock, {x, 100.0F}, 0.0).x));
    }
    CHECK(most <= 8.0F + 1e-3F);
    CHECK(most > 7.5F);
    const auto lens = one(DistortionMode::Lens);
    CHECK(canvas::distortion_offset(lens, {120.0F, 100.0F}, 0.0).x < -1.0F);
    CHECK(canvas::distortion_offset(lens, {100.0F, 120.0F}, 0.0).y < -1.0F);
    CHECK(canvas::distortion_offset(lens, {100.0F, 100.0F}, 0.0).x == 0.0F);
    const auto ripple = one(DistortionMode::Ripple);
    const Vec2f r0 = canvas::distortion_offset(ripple, {120.0F, 100.0F}, 0.0);
    const Vec2f r1 = canvas::distortion_offset(ripple, {120.0F, 100.0F}, 0.1);
    CHECK(r0.y == doctest::Approx(0.0).epsilon(1e-6));
    CHECK(r0.x != r1.x);
    const auto heat = one(DistortionMode::Heat);
    const Vec2f h0 = canvas::distortion_offset(heat, {110.0F, 110.0F}, 0.0);
    const Vec2f h1 = canvas::distortion_offset(heat, {110.0F, 110.0F}, 0.5);
    CHECK((h0.x != h1.x || h0.y != h1.y));
    CHECK(std::abs(h0.x) <= 8.0F);

    const std::vector<slash::render::Vertex2D> mesh =
        canvas::distortion_mesh(shock, {320.0F, 160.0F}, 0.0, 32);
    CHECK(mesh.size() == std::size_t{32} * 16 * 6);
    CHECK(mesh[0].u == 0.0F);
    CHECK(mesh[0].v == 0.0F);
    CHECK(canvas::distortion_mesh({}, {320.0F, 160.0F}, 0.0).empty());
}

TEST_CASE("vfx distortion: a 2D lens bends the world's picture but not the controls over it") {
    Scene scene;
    scene.create("red", R"({"Transform2D": {}, "Polygon2D": {
        "polygon": [[0, 0], [300, 0], [300, 600], [0, 600]], "color": [1, 0, 0, 1]}})");
    scene.create("blue", R"({"Transform2D": {}, "Polygon2D": {
        "polygon": [[300, 0], [1000, 0], [1000, 600], [300, 600]], "color": [0, 0, 1, 1]}})");
    scene.create("panel", R"({"Widget": {"offset_right": 40, "offset_bottom": 40},
        "ColorFill": {"color": [0, 1, 0, 1]}})");
    const auto pixel = [](const slash::render::Image& image, int x, int y) {
        const std::size_t i =
            ((static_cast<std::size_t>(y) * image.width) + static_cast<std::size_t>(x)) * 4;
        return std::array<int, 3>{image.pixels[i], image.pixels[i + 1], image.pixels[i + 2]};
    };
    const auto plain = canvas::capture(scene.world, scene.assets, {});
    REQUIRE(plain.ok());
    CHECK(pixel(plain.value().image, 310, 200)[2] > 200);
    CHECK(pixel(plain.value().image, 290, 200)[0] > 200);

    const entt::entity lens = scene.create("lens", R"({"Transform2D": {"position": [290, 200]},
        "ScreenDistortion2D": {"mode": "lens", "radius": 80, "strength": 30}})");
    const auto bent = canvas::capture(scene.world, scene.assets, {});
    REQUIRE(bent.ok());
    const slash::render::Image& image = bent.value().image;
    CHECK(pixel(image, 315, 200)[0] > 200);
    CHECK(pixel(image, 315, 200)[2] < 50);
    CHECK(pixel(image, 600, 200) == pixel(plain.value().image, 600, 200));
    CHECK(pixel(image, 20, 20)[1] > 200);
    CHECK(pixel(image, 20, 20) == pixel(plain.value().image, 20, 20));

    scene.world.ecs().get<world::ScreenDistortion2D>(lens).enabled = false;
    const auto off = canvas::capture(scene.world, scene.assets, {});
    REQUIRE(off.ok());
    CHECK(pixel(off.value().image, 315, 200) == pixel(plain.value().image, 315, 200));
}

TEST_CASE("vfx distortion: a 3D shockwave is placed and sized through the camera") {
    Scene scene;
    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 10]},
        "Camera3D": {"current": true, "fov": 90}})");
    scene.create("wave", R"({"Transform3D": {"position": [0, 0, 0]},
        "ScreenDistortion3D": {"mode": "shockwave", "radius": 5}})");
    const std::vector<canvas::Distortion> found =
        canvas::distortions(scene.world, {200.0F, 100.0F}, true);
    REQUIRE(found.size() == 1);
    CHECK(found[0].center.x == doctest::Approx(100.0));
    CHECK(found[0].center.y == doctest::Approx(50.0));
    CHECK(found[0].radius == doctest::Approx(25.0).epsilon(0.001));
    CHECK(found[0].mode == canvas::DistortionMode::Shockwave);
    CHECK(canvas::distortions(scene.world, {200.0F, 100.0F}, false).empty());
    scene.world.ecs().get<world::Transform3D>(scene.world.find("wave")).position = {0, 0, 20};
    CHECK(canvas::distortions(scene.world, {200.0F, 100.0F}, true).empty());
}

TEST_CASE("vfx hooks: creatures, characters and vehicles play their recipes' effects") {
    Scene scene;
    scene.files["fx/puff.vfx.json"] = R"({"format": 1, "dimension": "2d", "duration": 0.5,
        "layers": [{"name": "dust", "components": {"Emitter2D": {"amount": 8}}}]})";
    scene.files["fx/exhaust.vfx.json"] = R"({"format": 1, "dimension": "2d", "loop": true,
        "duration": 0.5,
        "layers": [{"name": "smoke", "components": {"Emitter2D": {"amount": 4}}}]})";
    scene.files["deer.creature.json"] = R"({"format": 1, "vfx": {"fled": "fx/puff.vfx.json"}})";
    scene.files["van.vehicle.json"] = R"({"format": 1, "vfx": {"running": "fx/exhaust.vfx.json"}})";
    const entt::entity deer = scene.create("deer", R"({"Transform2D": {"position": [40, 30]},
        "Creature2D": {"recipe": "deer.creature.json", "enabled": false}})");
    REQUIRE(world::vfx_hooks_of(scene.world, deer).size() == 1);

    scene.world.emit("fled", "deer", slash::json::parse(R"({"position": [5, 6]})").value());
    scene.world.emit("fled", "deer", json::Value());
    scene.world.emit("grazed", "deer", json::Value());
    scene.step(2);
    const auto& ecs = scene.world.ecs();
    const entt::entity first = scene.world.find("deer_fled");
    const entt::entity second = scene.world.find("deer_fled_2");
    REQUIRE((first != entt::null));
    REQUIRE((second != entt::null));
    CHECK(ecs.get<const world::VisualEffect2D>(first).recipe == "fx/puff.vfx.json");
    CHECK(ecs.get<const world::VisualEffect2D>(first).free_on_finish);
    CHECK(ecs.get<const world::Transform2D>(first).position.x == doctest::Approx(5.0));
    CHECK(ecs.get<const world::Transform2D>(second).position.x == doctest::Approx(40.0));
    CHECK_FALSE(scene.has("deer_grazed"));
    scene.step(120);
    CHECK_FALSE(scene.has("deer_fled"));

    const entt::entity van = scene.create("van", R"({"Transform2D": {"position": [200, 100]},
        "Vehicle2D": {"recipe": "van.vehicle.json", "controls": {"throttle": 1}}})");
    scene.step(3);
    const entt::entity exhaust = scene.world.find("van_running");
    REQUIRE((exhaust != entt::null));
    CHECK(ecs.get<const world::VisualEffect2D>(exhaust).playing);
    scene.world.ecs().get<world::Transform2D>(van).position.x = 260.0F;
    scene.step(2);
    CHECK(ecs.get<const world::Transform2D>(exhaust).position.x == doctest::Approx(260.0));
    scene.world.ecs().get<world::Vehicle2D>(van).controls.throttle = 0.0F;
    scene.step(2);
    REQUIRE(scene.has("van_running"));
    CHECK_FALSE(ecs.get<const world::VisualEffect2D>(scene.world.find("van_running")).playing);
    scene.step(90);
    CHECK_FALSE(scene.has("van_running"));
}

TEST_CASE("vfx hooks: foliage plays its type's effects where it parts and is harvested") {
    Scene scene;
    scene.files["fx/rustle.vfx.json"] = R"({"format": 1, "dimension": "2d", "duration": 0.3,
        "layers": [{"name": "leaves", "components": {"Emitter2D": {"amount": 3}}}]})";
    scene.files["tuft.foliage.json"] = R"({"format": 1, "space": "2d", "kind": "grass",
        "texture": "tuft.png", "size": [8, 16], "interaction": {"radius": 20, "bend": 0.5},
        "vfx": {"foliage_parted": "fx/rustle.vfx.json",
                "foliage_harvested": "fx/rustle.vfx.json"}})";
    CHECK(world::foliage_vfx_hooks(scene.world, "tuft.foliage.json").size() == 2);
    CHECK(world::foliage_vfx_hooks(scene.world, "nothing.json").empty());
    scene.create("meadow", R"({"Transform2D": {}, "Foliage2D": {"groups": [
        {"type": "tuft.foliage.json", "instances": [100, 100, 0, 1, 300, 100, 0, 1]}]}})");
    scene.create("kid", R"({"Transform2D": {"position": [90, 95]}, "CharacterMover2D": {}})");
    scene.step(3);
    CHECK(scene.count("foliage_parted") == 1);
    const entt::entity rustle = scene.world.find("meadow_foliage_parted");
    REQUIRE((rustle != entt::null));
    CHECK(scene.world.ecs().get<const world::Transform2D>(rustle).position.x ==
          doctest::Approx(100.0));
    scene.step(5);
    CHECK(scene.count("foliage_parted") == 1);
    CHECK_FALSE(scene.has("meadow_foliage_parted_2"));
    scene.world.emit(
        "foliage_harvested", "meadow",
        slash::json::parse(R"({"type": "tuft.foliage.json", "position": [300, 100]})").value());
    scene.step(2);
    const entt::entity cut = scene.world.find("meadow_foliage_harvested");
    REQUIRE((cut != entt::null));
    CHECK(scene.world.ecs().get<const world::Transform2D>(cut).position.x ==
          doctest::Approx(300.0));
}

TEST_CASE("vfx.preview refuses a capture time past 600 seconds") {
    Project project("command_vfx_capture_time_project");
    const command::Reply late = project.call(
        "vfx.preview", R"({"recipe": "fx/boom.vfx.json", "capture": {"at": 601, "size": [8, 8]}})");
    REQUIRE_FALSE(late.ok);
    CHECK(late.message.find("/capture/at") != std::string::npos);
}

TEST_CASE("vfx: 100 expression-driven instances evaluate curves with zero per-tick parsing") {
    constexpr std::string_view kExprFx = R"({"format": 1, "duration": 2.0,
        "parameters": {"base": 4.0, "color": [1.0, 0.5, 0.25, 1.0]},
        "layers": [
            {"name": "flash", "duration": 2.0,
             "components": {"PointLight3D": {"light_color": "=color", "omni_range": 6}},
             "curves": {
                 "PointLight3D/light_energy": [
                     [0.0, "=base * (1.0 + detail) + t * 2.0"],
                     [2.0, "=base * life"]]}}]})";
    Scene scene;
    scene.files["fx/expr.vfx.json"] = std::string(kExprFx);
    scene.create("camera", R"({"Transform3D": {"position": [0, 0, 10]},
                               "Camera3D": {"current": true}})");
    constexpr int kCount = 100;
    std::vector<entt::entity> effects;
    effects.reserve(kCount);
    for (int i = 0; i < kCount; ++i) {
        const std::string id = "fx_" + std::to_string(i);
        const std::string json = R"({"Transform3D": {"position": [)" + std::to_string(i) +
                                 R"(, 0, 0]},
                "VisualEffect3D": {"recipe": "fx/expr.vfx.json",
                                   "parameters": {"base": )" +
                                 std::to_string(2.0 + static_cast<double>(i % 5)) + R"(}}})";
        effects.push_back(scene.create(id, json));
    }

    scene.step(1);
    const std::uint64_t parses_before = world::detail::vfx_expression_parse_count();
    scene.step(10);
    const std::uint64_t parses_after = world::detail::vfx_expression_parse_count();
    CHECK(parses_after == parses_before);

    const float t = 11.0F / 60.0F;
    const float life = t / 2.0F;
    const float w = life;
    const auto& ecs = scene.world.ecs();
    for (std::size_t i = 0; i < static_cast<std::size_t>(kCount); ++i) {
        const entt::entity flash = world::vfx_layer_entity(scene.world, effects[i], "flash");
        REQUIRE((flash != entt::null));
        const double base = 2.0 + static_cast<double>(i % 5);
        const double a = (base * 2.0) + (static_cast<double>(t) * 2.0);
        const double b = base * static_cast<double>(life);
        const double expected = a + ((b - a) * static_cast<double>(w));
        CHECK(ecs.get<const world::PointLight3D>(flash).light_energy ==
              doctest::Approx(expected).epsilon(0.001));
    }
}

TEST_CASE("vfx: recipe lookup deduplicates 100 instances per tick and hot-reloads on edit") {
    constexpr std::string_view kFirst = R"({"format": 1, "duration": 2.0,
        "parameters": {"energy": 5.0},
        "layers": [
            {"name": "flash", "duration": 2.0,
             "components": {"PointLight3D": {"light_energy": 5.0}},
             "curves": {"PointLight3D/light_energy": [[0.0, "=energy"], [2.0, "=energy"]]}}]})";
    constexpr std::string_view kSecond = R"({"format": 1, "duration": 2.0,
        "parameters": {"energy": 12.0},
        "layers": [
            {"name": "flash", "duration": 2.0,
             "components": {"PointLight3D": {"light_energy": 12.0}},
             "curves": {"PointLight3D/light_energy": [[0.0, "=energy"], [2.0, "=energy"]]}}]})";

    struct CountingScene {
        std::map<std::string, std::string, std::less<>> files;
        std::map<std::string, std::int64_t, std::less<>> modified;
        int reads = 0;
        asset::Assets assets{asset::FileSource{
            .read = [this](std::string_view path) -> slash::Result<std::string> {
                ++reads;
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
                const auto mod = modified.find(path);
                return asset::FileStamp{
                    .modified = mod != modified.end() ? mod->second : 1,
                    .size = it->second.size(),
                };
            }}};
        world::ComponentRegistry components;
        world::World world{components};

        CountingScene() {
            world::register_builtin_components(components);
            canvas::install(world, assets);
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
    };

    CountingScene scene;
    scene.files["fx/shared.vfx.json"] = std::string(kFirst);
    scene.modified["fx/shared.vfx.json"] = 1;
    constexpr int kCount = 100;
    std::vector<entt::entity> effects;
    effects.reserve(kCount);
    for (int i = 0; i < kCount; ++i) {
        effects.push_back(scene.create(
            "shared_" + std::to_string(i),
            R"({"Transform3D": {}, "VisualEffect3D": {"recipe": "fx/shared.vfx.json"}})"));
    }

    scene.world.step(1.0 / 60.0);
    CHECK(scene.reads == 1);
    const auto& ecs = scene.world.ecs();
    for (std::size_t i = 0; i < static_cast<std::size_t>(kCount); ++i) {
        const entt::entity flash = world::vfx_layer_entity(scene.world, effects[i], "flash");
        REQUIRE((flash != entt::null));
        CHECK(ecs.get<const world::PointLight3D>(flash).light_energy == doctest::Approx(5.0));
    }

    scene.reads = 0;
    scene.world.step(1.0 / 60.0);
    CHECK(scene.reads == 0);

    scene.files["fx/shared.vfx.json"] = std::string(kSecond);
    scene.modified["fx/shared.vfx.json"] = 2;
    scene.reads = 0;
    scene.world.step(1.0 / 60.0);
    CHECK(scene.reads == 1);
    for (std::size_t i = 0; i < static_cast<std::size_t>(kCount); ++i) {
        const entt::entity flash = world::vfx_layer_entity(scene.world, effects[i], "flash");
        REQUIRE((flash != entt::null));
        CHECK(ecs.get<const world::PointLight3D>(flash).light_energy == doctest::Approx(12.0));
    }
}

TEST_CASE("vfx: directly constructed VfxKey, VfxCurve and VfxLayer still evaluate") {
    world::VfxKey key;
    key.time = 0.0F;
    key.value = json::Value("=2 * intensity");
    world::VfxKey end;
    end.time = 1.0F;
    end.value = json::Value(0.0);
    world::VfxCurve curve;
    curve.path = "PointLight3D/light_energy";
    curve.keys = {key, end};
    const json::Value params = parse(R"({"intensity": 5})");
    auto mid = world::vfx_curve_value(curve, 0.5F, 1.0F, params, 1.0F);
    REQUIRE(mid.ok());
    CHECK(mid.value().as_double() == doctest::Approx(5.0));

    world::VfxLayer layer;
    layer.name = "direct";
    layer.components = parse(R"({"Emitter3D": {"amount": "=10 * intensity"}})");
    auto comps = world::vfx_components(layer, params, 0.5F);
    REQUIRE(comps.ok());
    CHECK(comps.value().find("Emitter3D")->find("amount")->as_int() == 25);
}

namespace vfx_test {

struct CustomTarget {
    float intensity = 0.0F;
    slash::Vec4 tint{0.0F, 0.0F, 0.0F, 1.0F};
};
SLASH_COMPONENT(CustomTarget, intensity, tint)

}

TEST_CASE("vfx: in-memory recipe with modified == 0 hot-reloads on same-size edit") {
    constexpr std::string_view kFirst = R"({"format": 1, "duration": 2.0,
        "layers": [{"name": "flash", "duration": 2.0,
                    "components": {"PointLight3D": {"light_energy": 1.0}},
                    "curves": {"PointLight3D/light_energy": [[0.0, 2.0], [2.0, 2.0]]}}]})";
    constexpr std::string_view kSecond = R"({"format": 1, "duration": 2.0,
        "layers": [{"name": "flash", "duration": 2.0,
                    "components": {"PointLight3D": {"light_energy": 1.0}},
                    "curves": {"PointLight3D/light_energy": [[0.0, 9.0], [2.0, 9.0]]}}]})";
    REQUIRE(kFirst.size() == kSecond.size());

    struct MemoryScene {
        std::string text;
        int reads = 0;
        asset::Assets assets{
            asset::FileSource{.read = [this](std::string_view) -> slash::Result<std::string> {
                                  ++reads;
                                  return text;
                              },
                              .stamp = [this](std::string_view) -> std::optional<asset::FileStamp> {
                                  return asset::FileStamp{.modified = 0, .size = text.size()};
                              }}};
        world::ComponentRegistry components;
        world::World world{components};

        MemoryScene() {
            world::register_builtin_components(components);
            canvas::install(world, assets);
        }
    };

    MemoryScene scene;
    scene.text = std::string(kFirst);
    const entt::entity fx = scene.world.create("mem_fx").value();
    scene.world.ecs().emplace<world::Transform3D>(fx);
    world::VisualEffect3D comp;
    comp.recipe = "fx/mem.vfx.json";
    scene.world.ecs().emplace<world::VisualEffect3D>(fx, comp);

    scene.world.step(1.0 / 60.0);
    const entt::entity flash = world::vfx_layer_entity(scene.world, fx, "flash");
    REQUIRE((flash != entt::null));
    CHECK(scene.world.ecs().get<const world::PointLight3D>(flash).light_energy ==
          doctest::Approx(2.0));

    scene.text = std::string(kSecond);
    scene.reads = 0;
    scene.world.step(1.0 / 60.0);
    CHECK(scene.reads == 1);
    CHECK(scene.world.ecs().get<const world::PointLight3D>(flash).light_energy ==
          doctest::Approx(9.0));
}

TEST_CASE("vfx: built-in hot curve targets and vector channels update with zero reflection") {
    Scene scene;
    scene.files["fx/targets3d.vfx.json"] = R"({"format": 1, "duration": 1.0,
        "layers": [{
            "name": "all",
            "components": {
                "PointLight3D": {"light_energy": 0},
                "SpotLight3D": {"light_energy": 0},
                "SunLight3D": {"light_energy": 0},
                "ColorFill": {"color": [0, 0, 0, 0]},
                "CameraShake": {"strength": 0},
                "ScreenDistortion3D": {"strength": 0},
                "Transform3D": {"position": [0, 0, 0], "scale": [1, 1, 1], "rotation": [0, 0, 0]},
                "Decal": {"albedo_mix": 0},
                "Emitter3D": {"emitting": true},
                "GpuEmitter3D": {"amount_ratio": 1, "emitting": true},
                "SoundPlayer": {"volume_db": 0},
                "SoundPlayer3D": {"volume_db": 0}
            },
            "curves": {
                "PointLight3D/light_energy": [[0, 4.0], [1, 4.0]],
                "SpotLight3D/light_energy": [[0, 5.0], [1, 5.0]],
                "SunLight3D/light_energy": [[0, 6.0], [1, 6.0]],
                "ColorFill/color/r": [[0, 0.25], [1, 0.25]],
                "ColorFill/color/g": [[0, 0.5], [1, 0.5]],
                "ColorFill/color/b": [[0, 0.75], [1, 0.75]],
                "ColorFill/color/a": [[0, 0.8], [1, 0.8]],
                "CameraShake/strength": [[0, 0.3], [1, 0.3]],
                "ScreenDistortion3D/strength": [[0, 0.4], [1, 0.4]],
                "Transform3D/position/x": [[0, 3.0], [1, 3.0]],
                "Transform3D/scale": [[0, [2.0, 3.0, 4.0]], [1, [2.0, 3.0, 4.0]]],
                "Transform3D/rotation": [[0, [0.1, 0.2, 0.3]], [1, [0.1, 0.2, 0.3]]],
                "Decal/albedo_mix": [[0, 0.6], [1, 0.6]],
                "Emitter3D/emitting": [[0, false], [1, false]],
                "GpuEmitter3D/amount_ratio": [[0, 0.35], [1, 0.35]],
                "GpuEmitter3D/emitting": [[0, false], [1, false]],
                "SoundPlayer/volume_db": [[0, -6.0], [1, -6.0]],
                "SoundPlayer3D/volume_db": [[0, -9.0], [1, -9.0]]
            }
        }]})";
    scene.files["fx/targets2d.vfx.json"] = R"({"format": 1, "dimension": "2d", "duration": 1.0,
        "layers": [{
            "name": "all",
            "components": {
                "PointLight2D": {"energy": 0},
                "SunLight2D": {"energy": 0},
                "ColorFill": {"color": [0, 0, 0, 0]},
                "ScreenDistortion2D": {"progress": 0, "strength": 0},
                "Transform2D": {"position": [0, 0], "scale": [1, 1], "rotation": 0},
                "Emitter2D": {"emitting": true},
                "GpuEmitter2D": {"amount_ratio": 1, "emitting": true},
                "SoundPlayer2D": {"volume_db": 0}
            },
            "curves": {
                "PointLight2D/energy": [[0, 2.5], [1, 2.5]],
                "SunLight2D/energy": [[0, 3.5], [1, 3.5]],
                "ColorFill/color/0": [[0, 0.1], [1, 0.1]],
                "ColorFill/color/1": [[0, 0.2], [1, 0.2]],
                "ColorFill/color/2": [[0, 0.3], [1, 0.3]],
                "ColorFill/color/3": [[0, 0.4], [1, 0.4]],
                "ScreenDistortion2D/progress": [[0, 0.55], [1, 0.55]],
                "ScreenDistortion2D/strength": [[0, 12.0], [1, 12.0]],
                "Transform2D/position/x": [[0, 42.0], [1, 42.0]],
                "Transform2D/scale": [[0, [2.0, 5.0]], [1, [2.0, 5.0]]],
                "Transform2D/rotation": [[0, 0.75], [1, 0.75]],
                "Emitter2D/emitting": [[0, false], [1, false]],
                "GpuEmitter2D/amount_ratio": [[0, 0.65], [1, 0.65]],
                "GpuEmitter2D/emitting": [[0, false], [1, false]],
                "SoundPlayer2D/volume_db": [[0, -12.0], [1, -12.0]]
            }
        }]})";
    scene.files["fx/fullvec.vfx.json"] = R"({"format": 1, "duration": 1.0,
        "layers": [{
            "name": "vec",
            "components": {"ColorFill": {"color": [0, 0, 0, 0]}},
            "curves": {"ColorFill/color": [[0, [0.2, 0.4, 0.6, 0.8]], [1, [1.0, 0.8, 0.6, 0.4]]]}
        }]})";

    const entt::entity fx3 = scene.create(
        "fx3", R"({"Transform3D": {}, "VisualEffect3D": {"recipe": "fx/targets3d.vfx.json"}})");
    const entt::entity fx2 = scene.create(
        "fx2", R"({"Transform2D": {}, "VisualEffect2D": {"recipe": "fx/targets2d.vfx.json"}})");
    const entt::entity fv = scene.create(
        "fv", R"({"Transform3D": {}, "VisualEffect3D": {"recipe": "fx/fullvec.vfx.json"}})");

    scene.step(1);
    const std::uint64_t refl_before = world::detail::vfx_json_reflection_count();
    scene.step(5);
    const std::uint64_t refl_after = world::detail::vfx_json_reflection_count();
    CHECK(refl_after == refl_before);

    const auto& ecs = scene.world.ecs();
    const entt::entity p3 = world::vfx_layer_entity(scene.world, fx3, "all");
    REQUIRE((p3 != entt::null));
    CHECK(ecs.get<const world::PointLight3D>(p3).light_energy == doctest::Approx(4.0));
    CHECK(ecs.get<const world::SpotLight3D>(p3).light_energy == doctest::Approx(5.0));
    CHECK(ecs.get<const world::SunLight3D>(p3).light_energy == doctest::Approx(6.0));
    CHECK(ecs.get<const world::ColorFill>(p3).color.x == doctest::Approx(0.25));
    CHECK(ecs.get<const world::ColorFill>(p3).color.y == doctest::Approx(0.5));
    CHECK(ecs.get<const world::ColorFill>(p3).color.z == doctest::Approx(0.75));
    CHECK(ecs.get<const world::ColorFill>(p3).color.w == doctest::Approx(0.8));
    CHECK(ecs.get<const world::CameraShake>(p3).strength == doctest::Approx(0.3));
    CHECK(ecs.get<const world::ScreenDistortion3D>(p3).strength == doctest::Approx(0.4));
    CHECK(ecs.get<const world::Transform3D>(p3).position.x == doctest::Approx(3.0));
    CHECK(ecs.get<const world::Transform3D>(p3).scale.y == doctest::Approx(3.0));
    CHECK(ecs.get<const world::Transform3D>(p3).rotation.z == doctest::Approx(0.3));
    CHECK(ecs.get<const world::Decal>(p3).albedo_mix == doctest::Approx(0.6));
    CHECK_FALSE(ecs.get<const world::Emitter3D>(p3).emitting);
    CHECK(ecs.get<const world::GpuEmitter3D>(p3).amount_ratio == doctest::Approx(0.35));
    CHECK_FALSE(ecs.get<const world::GpuEmitter3D>(p3).emitting);
    CHECK(ecs.get<const world::SoundPlayer>(p3).volume_db == doctest::Approx(-6.0));
    CHECK(ecs.get<const world::SoundPlayer3D>(p3).volume_db == doctest::Approx(-9.0));

    const entt::entity p2 = world::vfx_layer_entity(scene.world, fx2, "all");
    REQUIRE((p2 != entt::null));
    CHECK(ecs.get<const world::PointLight2D>(p2).energy == doctest::Approx(2.5));
    CHECK(ecs.get<const world::SunLight2D>(p2).energy == doctest::Approx(3.5));
    CHECK(ecs.get<const world::ColorFill>(p2).color.x == doctest::Approx(0.1));
    CHECK(ecs.get<const world::ColorFill>(p2).color.y == doctest::Approx(0.2));
    CHECK(ecs.get<const world::ColorFill>(p2).color.z == doctest::Approx(0.3));
    CHECK(ecs.get<const world::ColorFill>(p2).color.w == doctest::Approx(0.4));
    CHECK(ecs.get<const world::ScreenDistortion2D>(p2).progress == doctest::Approx(0.55));
    CHECK(ecs.get<const world::ScreenDistortion2D>(p2).strength == doctest::Approx(12.0));
    CHECK(ecs.get<const world::Transform2D>(p2).position.x == doctest::Approx(42.0));
    CHECK(ecs.get<const world::Transform2D>(p2).scale.y == doctest::Approx(5.0));
    CHECK(ecs.get<const world::Transform2D>(p2).rotation == doctest::Approx(0.75));
    CHECK_FALSE(ecs.get<const world::Emitter2D>(p2).emitting);
    CHECK(ecs.get<const world::GpuEmitter2D>(p2).amount_ratio == doctest::Approx(0.65));
    CHECK_FALSE(ecs.get<const world::GpuEmitter2D>(p2).emitting);
    CHECK(ecs.get<const world::SoundPlayer2D>(p2).volume_db == doctest::Approx(-12.0));

    const entt::entity pv = world::vfx_layer_entity(scene.world, fv, "vec");
    REQUIRE((pv != entt::null));
    const float w = 6.0F / 60.0F;
    CHECK(ecs.get<const world::ColorFill>(pv).color.x == doctest::Approx(0.2 + (0.8 * w)));
    CHECK(ecs.get<const world::ColorFill>(pv).color.w == doctest::Approx(0.8 - (0.4 * w)));
}

TEST_CASE("vfx: 100 concurrent instances step built-in curves with zero JSON reflection") {
    Scene scene;
    scene.files["fx/hot100.vfx.json"] = R"({"format": 1, "duration": 2.0,
        "parameters": {"peak": 10.0},
        "layers": [{
            "name": "flash", "duration": 2.0,
            "components": {
                "PointLight3D": {"light_energy": 0},
                "ColorFill": {"color": [1, 1, 1, 1]},
                "CameraShake": {"strength": 0}
            },
            "curves": {
                "PointLight3D/light_energy": [[0, "=peak"], [2, 0]],
                "ColorFill/color/a": [[0, 1.0], [2, 0.0]],
                "CameraShake/strength": [[0, 0.5], [2, 0.0]]
            }
        }]})";
    constexpr int kCount = 100;
    std::vector<entt::entity> effects;
    effects.reserve(kCount);
    for (int i = 0; i < kCount; ++i) {
        effects.push_back(
            scene.create("hot_" + std::to_string(i),
                         R"({"Transform3D": {}, "VisualEffect3D": {"recipe": "fx/hot100.vfx.json",
                "parameters": {"peak": )" +
                             std::to_string(4.0 + static_cast<double>(i % 5)) + R"(}}})"));
    }

    scene.step(1);
    const std::uint64_t refl_before = world::detail::vfx_json_reflection_count();
    scene.step(10);
    const std::uint64_t refl_after = world::detail::vfx_json_reflection_count();
    CHECK(refl_after == refl_before);

    const float frac = (11.0F / 60.0F) / 2.0F;
    const auto& ecs = scene.world.ecs();
    for (std::size_t i = 0; i < static_cast<std::size_t>(kCount); ++i) {
        const entt::entity flash = world::vfx_layer_entity(scene.world, effects[i], "flash");
        REQUIRE((flash != entt::null));
        const double peak = 4.0 + static_cast<double>(i % 5);
        CHECK(ecs.get<const world::PointLight3D>(flash).light_energy ==
              doctest::Approx(peak * (1.0 - static_cast<double>(frac))).epsilon(0.001));
        CHECK(ecs.get<const world::ColorFill>(flash).color.w ==
              doctest::Approx(1.0 - static_cast<double>(frac)).epsilon(0.001));
        CHECK(ecs.get<const world::CameraShake>(flash).strength ==
              doctest::Approx(0.5 * (1.0 - static_cast<double>(frac))).epsilon(0.001));
    }
}

TEST_CASE("vfx: custom component and uncommon field fall back with error parity") {
    Scene scene;
    scene.components.add<vfx_test::CustomTarget>();
    scene.files["fx/custom.vfx.json"] = R"({"format": 1, "duration": 1.0,
        "layers": [{
            "name": "custom",
            "components": {
                "CustomTarget": {"intensity": 0, "tint": [0, 0, 0, 1]},
                "PointLight3D": {"shadow_bias": 0.1}
            },
            "curves": {
                "CustomTarget/intensity": [[0, 7.0], [1, 7.0]],
                "CustomTarget/tint/g": [[0, 0.75], [1, 0.75]],
                "PointLight3D/shadow_bias": [[0, 0.25], [1, 0.25]]
            }
        }]})";
    scene.files["fx/errors.vfx.json"] = R"({"format": 1, "duration": 1.0,
        "layers": [{
            "name": "bad",
            "components": {
                "PointLight3D": {"light_energy": 1.0},
                "ColorFill": {"color": [1, 1, 1, 1]}
            },
            "curves": {
                "NoSuchComponent/value": [[0, 1.0]],
                "PointLight3D/no_such_field": [[0, 1.0]],
                "ColorFill/color/q": [[0, 1.0]],
                "PointLight3D/light_energy": [[0, "not_a_number"]]
            }
        }]})";

    const entt::entity ok_fx = scene.create(
        "ok_fx", R"({"Transform3D": {}, "VisualEffect3D": {"recipe": "fx/custom.vfx.json"}})");
    const std::uint64_t refl_before = world::detail::vfx_json_reflection_count();
    scene.step(1);
    const std::uint64_t refl_after = world::detail::vfx_json_reflection_count();
    CHECK(refl_after > refl_before);

    const entt::entity part = world::vfx_layer_entity(scene.world, ok_fx, "custom");
    REQUIRE((part != entt::null));
    const auto& ecs = scene.world.ecs();
    CHECK(ecs.get<const vfx_test::CustomTarget>(part).intensity == doctest::Approx(7.0));
    CHECK(ecs.get<const vfx_test::CustomTarget>(part).tint.y == doctest::Approx(0.75));
    CHECK(ecs.get<const world::PointLight3D>(part).shadow_bias == doctest::Approx(0.25));

    scene.create("bad_fx",
                 R"({"Transform3D": {}, "VisualEffect3D": {"recipe": "fx/errors.vfx.json"}})");
    std::vector<std::string> warnings;
    const slash::log::Sink prev_sink = slash::log::sink();
    slash::log::set_sink([&](slash::log::Level level, std::string_view line) {
        if (level == slash::log::Level::Warn) {
            warnings.emplace_back(line);
        }
    });
    scene.step(1);
    slash::log::set_sink(prev_sink);

    const entt::entity bad_part =
        world::vfx_layer_entity(scene.world, scene.world.find("bad_fx"), "bad");
    REQUIRE((bad_part != entt::null));
    CHECK(ecs.get<const world::PointLight3D>(bad_part).light_energy == doctest::Approx(1.0));

    const auto find_warning = [&](std::string_view path) -> std::string {
        const std::string needle = R"("path":")" + std::string(path) + '"';
        for (const std::string& line : warnings) {
            if (line.find(needle) != std::string::npos) {
                return line;
            }
        }
        return {};
    };
    CHECK(find_warning("NoSuchComponent/value").find(R"(no component named \"NoSuchComponent\")") !=
          std::string::npos);
    CHECK(find_warning("ColorFill/color/q")
              .find(R"(\"ColorFill/color/q\" names no part of the field)") != std::string::npos);
    CHECK(find_warning("PointLight3D/light_energy")
              .find("/light_energy: expected number, got string") != std::string::npos);
    CHECK(find_warning("PointLight3D/no_such_field").find("no_such_field") != std::string::npos);
    CHECK_FALSE(world::parse_vfx(parse(R"({"format": 1, "duration": 1.0,
        "layers": [{"name": "badpath", "components": {"PointLight3D": {}},
                    "curves": {"OnlyComponent": [[0, 1.0]]}}]})"))
                    .ok());
}

TEST_CASE("vfx: eval_curve_fast matches vfx_curve_value across eases and shapes") {
    constexpr std::string_view kDoc = R"({"format": 1, "duration": 1.0,
        "parameters": {"scale": 2.0, "label": "hi"},
        "layers": [{
            "name": "all",
            "components": {"PointLight3D": {}},
            "curves": {
                "PointLight3D/light_energy": {"ease": "step", "keys": [[0.0, 1.0], [1.0, 9.0]]},
                "SpotLight3D/light_energy": {"ease": "smooth", "keys": [[0.0, 0.0], [1.0, 10.0]]},
                "SunLight3D/light_energy": {"ease": "linear", "keys": [[0.0, 2], [1.0, 6.0]]},
                "ColorFill/color": {"ease": "linear",
                    "keys": [[0.0, ["=t", "=life * scale", 0.25, 1.0]], [1.0, [2.0, 4.0, 0.75, 0.0]]]},
                "Transform3D/position": {"ease": "linear",
                    "keys": [[0.0, [1.0, 2.0, 3.0]], [1.0, [1.0, 2.0]]]},
                "Decal/tint": {"ease": "linear",
                    "keys": [[0.0, [1.0, "x", 3.0, 4.0]], [1.0, [2.0, 3.0, 4.0, 5.0]]]},
                "Custom/five": {"ease": "smooth",
                    "keys": [[0.0, [1, 2, 3, 4, 5]], [1.0, [2, 4, 6, 8, 10]]]},
                "Custom/expr_nonnum": {"ease": "linear",
                    "keys": [[0.0, ["=t", "=label", 3.0]], [1.0, [1.0, "bye", 5.0]]]},
                "Custom/mixed_types": {"ease": "linear",
                    "keys": [[0.0, 4.0], [1.0, [1.0, 2.0]]]},
                "Emitter3D/amount": {"ease": "linear",
                    "keys": [[0.0, "=4 * scale"], [1.0, "=8 * scale"]]}
            }
        }]})";
    auto parsed = world::parse_vfx(parse(kDoc));
    REQUIRE(parsed.ok());
    const json::Value params = parsed.value().parameters;
    for (const world::VfxCurve& curve : parsed.value().layers[0].curves) {
        for (const float t : {0.0F, 0.25F, 0.5F, 0.75F, 1.0F}) {
            auto fast = world::detail::vfx_eval_curve_fast_json(curve, t, 1.0F, params, 1.0F);
            auto ref = world::vfx_curve_value(curve, t, 1.0F, params, 1.0F);
            CAPTURE(curve.path);
            CAPTURE(t);
            REQUIRE(fast.ok() == ref.ok());
            if (fast.ok()) {
                CHECK(json::write(fast.value()) == json::write(ref.value()));
            }
        }
    }
}

TEST_CASE("vfx: int curve targets accept integral doubles and interpolated integral frames") {
    Scene scene;
    scene.files["fx/amount_double.vfx.json"] = R"({"format": 1, "duration": 1.0,
        "layers": [{
            "name": "emit",
            "components": {"Emitter3D": {"amount": 1}},
            "curves": {"Emitter3D/amount": [[0.0, 10.0], [1.0, 30.0]]}
        }]})";
    scene.files["fx/amount_int.vfx.json"] = R"({"format": 1, "duration": 1.0,
        "layers": [{
            "name": "emit",
            "components": {"Emitter3D": {"amount": 1}},
            "curves": {"Emitter3D/amount": [[0.0, 8], [1.0, 16]]}
        }]})";

    const entt::entity d_fx = scene.create(
        "d_fx",
        R"({"Transform3D": {}, "VisualEffect3D": {"recipe": "fx/amount_double.vfx.json"}})");
    const entt::entity i_fx = scene.create(
        "i_fx", R"({"Transform3D": {}, "VisualEffect3D": {"recipe": "fx/amount_int.vfx.json"}})");

    scene.world.step(0.5);
    const entt::entity d_part = world::vfx_layer_entity(scene.world, d_fx, "emit");
    const entt::entity i_part = world::vfx_layer_entity(scene.world, i_fx, "emit");
    REQUIRE((d_part != entt::null));
    REQUIRE((i_part != entt::null));
    CHECK(scene.world.ecs().get<const world::Emitter3D>(d_part).amount == 20);
    CHECK(scene.world.ecs().get<const world::Emitter3D>(i_part).amount == 12);

    scene.world.step(0.25);
    CHECK(scene.world.ecs().get<const world::Emitter3D>(d_part).amount == 25);
    CHECK(scene.world.ecs().get<const world::Emitter3D>(i_part).amount == 14);
}

TEST_CASE("vfx: missing component default creation, out-of-range channels, revision invalidation, "
          "and TickTrees dirty marking") {
    Scene scene;
    scene.files["fx/missing_and_oob.vfx.json"] =
        R"({"format": 1, "dimension": "2d", "duration": 1.0,
        "layers": [{
            "name": "layer",
            "components": {
                "Transform2D": {"position": [0, 0]},
                "ColorFill": {"color": [1, 1, 1, 1]}
            },
            "curves": {
                "CameraShake/strength": [[0.0, 0.75], [1.0, 0.75]],
                "Transform2D/position/z": [[0.0, 5.0]],
                "ColorFill/color/4": [[0.0, 0.5]]
            }
        }]})";
    scene.files["fx/late_comp.vfx.json"] = R"({"format": 1, "duration": 1.0,
        "layers": [{
            "name": "late",
            "components": {"PointLight3D": {"light_energy": 1.0}},
            "curves": {"CustomTarget/intensity": [[0.0, 11.0], [1.0, 11.0]]}
        }]})";
    scene.files["fx/cam_move3.vfx.json"] = R"({"format": 1, "duration": 2.0,
        "lod": [{"distance": 0, "detail": 1.0}],
        "layers": [{
            "name": "cam",
            "components": {"Camera3D": {"current": true}},
            "curves": {"Transform3D/position/x": [[0.0, 0.0], [0.5, 50.0], [2.0, 50.0]]}
        }]})";
    scene.files["fx/lod_probe3.vfx.json"] = R"({"format": 1, "duration": 2.0,
        "lod": [{"distance": 0, "detail": 1.0}, {"distance": 20, "detail": 0.25}],
        "layers": [{
            "name": "detail_only",
            "start": 0.5,
            "detail": 0.5,
            "components": {"PointLight3D": {"light_energy": 3.0}}
        }]})";
    scene.files["fx/cam_move2.vfx.json"] = R"({"format": 1, "dimension": "2d", "duration": 2.0,
        "lod": [{"distance": 0, "detail": 1.0}],
        "layers": [{
            "name": "cam",
            "components": {"Camera2D": {"enabled": true}},
            "curves": {"Transform2D/position/x": [[0.0, 0.0], [0.5, 100.0], [2.0, 100.0]]}
        }]})";
    scene.files["fx/lod_probe2.vfx.json"] = R"({"format": 1, "dimension": "2d", "duration": 2.0,
        "lod": [{"distance": 0, "detail": 1.0}, {"distance": 50, "detail": 0.25}],
        "layers": [{
            "name": "detail_only",
            "start": 0.5,
            "detail": 0.5,
            "components": {"PointLight2D": {"energy": 3.0}}
        }]})";

    std::vector<std::string> warnings;
    const slash::log::Sink prev_sink = slash::log::sink();
    slash::log::set_sink([&](slash::log::Level level, std::string_view line) {
        if (level == slash::log::Level::Warn) {
            warnings.emplace_back(line);
        }
    });

    const entt::entity missing_fx = scene.create(
        "missing_fx",
        R"({"Transform2D": {}, "VisualEffect2D": {"recipe": "fx/missing_and_oob.vfx.json"}})");
    const entt::entity late_fx = scene.create(
        "late_fx", R"({"Transform3D": {}, "VisualEffect3D": {"recipe": "fx/late_comp.vfx.json"}})");
    scene.step(1);
    slash::log::set_sink(prev_sink);

    const auto& ecs = scene.world.ecs();
    const entt::entity missing_part = world::vfx_layer_entity(scene.world, missing_fx, "layer");
    REQUIRE((missing_part != entt::null));
    REQUIRE(ecs.all_of<world::CameraShake>(missing_part));
    CHECK(ecs.get<const world::CameraShake>(missing_part).strength == doctest::Approx(0.75));
    const auto has_warn = [&](std::string_view needle) {
        return std::ranges::any_of(warnings, [&](const std::string& line) {
            return line.find(needle) != std::string::npos;
        });
    };
    CHECK(has_warn(R"(\"Transform2D/position/z\" names no part of the field)"));
    CHECK(has_warn(R"(\"ColorFill/color/4\" names no part of the field)"));
    CHECK(has_warn(R"(no component named \"CustomTarget\")"));

    scene.components.add<vfx_test::CustomTarget>();
    const entt::entity late_fx_2 = scene.create(
        "late_fx_2",
        R"({"Transform3D": {}, "VisualEffect3D": {"recipe": "fx/late_comp.vfx.json"}})");
    scene.step(1);
    const entt::entity late_part_2 = world::vfx_layer_entity(scene.world, late_fx_2, "late");
    REQUIRE((late_part_2 != entt::null));
    REQUIRE(ecs.all_of<vfx_test::CustomTarget>(late_part_2));
    CHECK(ecs.get<const vfx_test::CustomTarget>(late_part_2).intensity == doctest::Approx(11.0));
    CHECK((world::vfx_layer_entity(scene.world, late_fx, "late") != entt::null));

    Scene tree_scene;
    tree_scene.files = scene.files;
    const entt::entity probe3 =
        tree_scene.create("b_probe3", R"({"Transform3D": {"position": [0, 0, 0]},
                        "VisualEffect3D": {"recipe": "fx/lod_probe3.vfx.json"}})");
    tree_scene.create("a_cam3",
                      R"({"Transform3D": {"position": [0, 0, 0]},
                          "VisualEffect3D": {"recipe": "fx/cam_move3.vfx.json"}})");
    const entt::entity probe2 =
        tree_scene.create("b_probe2", R"({"Transform2D": {"position": [0, 0]},
                        "VisualEffect2D": {"recipe": "fx/lod_probe2.vfx.json"}})");
    tree_scene.create("a_cam2",
                      R"({"Transform2D": {"position": [0, 0]},
                          "VisualEffect2D": {"recipe": "fx/cam_move2.vfx.json"}})");
    tree_scene.world.step(0.125);
    CHECK((world::vfx_layer_entity(tree_scene.world, probe3, "detail_only") == entt::null));
    CHECK((world::vfx_layer_entity(tree_scene.world, probe2, "detail_only") == entt::null));
    tree_scene.world.step(0.375);
    CHECK((world::vfx_layer_entity(tree_scene.world, probe3, "detail_only") == entt::null));
    CHECK((world::vfx_layer_entity(tree_scene.world, probe2, "detail_only") == entt::null));
}

TEST_CASE("vfx: repeated play_vfx bursts recycle pooled entities and leave clean saves") {
    Scene scene;
    scene.files["fx/burst.vfx.json"] = R"({"format": 1, "duration": 0.1,
        "layers": [{
            "name": "flash",
            "components": {"PointLight3D": {"light_energy": 2.0}},
            "curves": {"PointLight3D/light_energy": [[0.0, 2.0], [0.1, 0.0]]}
        }]})";
    const std::size_t baseline = scene.world.size();
    for (int burst = 0; burst < 120; ++burst) {
        const entt::entity fx =
            world::play_vfx(scene.world, "fx/burst.vfx.json", "boom", "hit", {0, 1, 0}, false);
        REQUIRE((fx != entt::null));
        CHECK(scene.world.id_of(fx) == "boom_hit");
        scene.world.step(0.05);
        CHECK((world::vfx_layer_entity(scene.world, fx, "flash") != entt::null));
        scene.world.step(0.1);
        scene.world.step(0.05);
        CHECK_FALSE(scene.world.valid(fx));
        CHECK(scene.world.size() == baseline);
    }
    CHECK(scene.world.pooled_reused_count() > 100);
    CHECK(scene.world.pooled_idle_count() <= 256);
    CHECK(scene.world.ecs().view<const world::VfxPart>().empty());
    CHECK(scene.world.ecs().view<const world::VisualEffect3D>().empty());
    const json::Value saved = world::save_scene(scene.world);
    CHECK(saved.find("entities")->size() == baseline);

    scene.world.reset_state();
    CHECK(scene.world.pooled_idle_count() == 0);
}

TEST_CASE("vfx: freeing a parented effect removes it from parent children cleanly") {
    Scene scene;
    scene.files["fx/child3.vfx.json"] = R"({"format": 1, "duration": 0.1,
        "layers": [{"name": "spark", "components": {"PointLight3D": {"light_energy": 1.0}}}]})";
    scene.files["fx/child2.vfx.json"] = R"({"format": 1, "dimension": "2d", "duration": 0.1,
        "layers": [{"name": "spark", "components": {"PointLight2D": {"energy": 1.0}}}]})";

    const entt::entity parent3 = scene.create("parent3", R"({"Transform3D": {}})");
    const entt::entity fx3 =
        scene.create("fx3",
                     R"({"Transform3D": {}, "VisualEffect3D": {"recipe": "fx/child3.vfx.json",
                                                    "free_on_finish": true}})");
    scene.world.ecs().get<world::Transform3D>(parent3).children.push_back(fx3);

    const entt::entity parent2 = scene.create("parent2", R"({"Transform2D": {}})");
    const entt::entity fx2 =
        scene.create("fx2",
                     R"({"Transform2D": {}, "VisualEffect2D": {"recipe": "fx/child2.vfx.json",
                                                    "free_on_finish": true}})");
    scene.world.ecs().get<world::Transform2D>(parent2).children.push_back(fx2);

    scene.world.step(0.05);
    scene.world.step(0.1);
    scene.world.step(0.05);

    CHECK_FALSE(scene.world.valid(fx3));
    CHECK_FALSE(scene.world.valid(fx2));
    CHECK(scene.world.ecs().get<const world::Transform3D>(parent3).children.empty());
    CHECK(scene.world.ecs().get<const world::Transform2D>(parent2).children.empty());
    CHECK(scene.world.pooled_idle_count() >= 2);
}

TEST_CASE("vfx: concurrent spawns released out of order reuse the lowest free slot id") {
    Scene scene;
    scene.files["fx/short.vfx.json"] = R"({"format": 1, "duration": 0.1,
        "layers": [{"name": "flash", "components": {"PointLight3D": {"light_energy": 1.0}}}]})";
    scene.files["fx/medium.vfx.json"] = R"({"format": 1, "duration": 0.25,
        "layers": [{"name": "flash", "components": {"PointLight3D": {"light_energy": 2.0}}}]})";
    scene.files["fx/long.vfx.json"] = R"({"format": 1, "duration": 1.0,
        "layers": [{"name": "flash", "components": {"PointLight3D": {"light_energy": 3.0}}}]})";

    const entt::entity first =
        world::play_vfx(scene.world, "fx/short.vfx.json", "boom", "hit", {0, 0, 0}, false);
    const entt::entity second =
        world::play_vfx(scene.world, "fx/medium.vfx.json", "boom", "hit", {1, 0, 0}, false);
    const entt::entity third =
        world::play_vfx(scene.world, "fx/long.vfx.json", "boom", "hit", {2, 0, 0}, false);
    REQUIRE((first != entt::null));
    REQUIRE((second != entt::null));
    REQUIRE((third != entt::null));
    CHECK(scene.world.id_of(first) == "boom_hit");
    CHECK(scene.world.id_of(second) == "boom_hit_2");
    CHECK(scene.world.id_of(third) == "boom_hit_3");

    scene.world.step(0.15);
    scene.world.step(0.15);
    scene.world.step(0.05);
    CHECK_FALSE(scene.world.valid(first));
    CHECK_FALSE(scene.world.valid(second));
    CHECK(scene.world.valid(third));

    const entt::entity fourth =
        world::play_vfx(scene.world, "fx/short.vfx.json", "boom", "hit", {3, 0, 0}, false);
    REQUIRE((fourth != entt::null));
    CHECK(scene.world.id_of(fourth) == "boom_hit");
}

TEST_CASE("vfx: recycled VfxPart entities have zero stale components across different recipes") {
    Scene scene;
    scene.files["fx/emitter.vfx.json"] = R"({"format": 1, "duration": 0.1,
        "layers": [{"name": "p", "components": {
            "Emitter3D": {"amount": 8, "lifetime": 0.05, "one_shot": true}}}]})";
    scene.files["fx/light.vfx.json"] = R"({"format": 1, "duration": 0.1,
        "layers": [{"name": "p", "components": {
            "PointLight3D": {"light_energy": 3.0}}}]})";
    scene.files["fx/decal.vfx.json"] = R"({"format": 1, "duration": 0.1,
        "layers": [{"name": "p", "components": {
            "Decal": {"size": [1, 1, 1]}}}]})";

    const entt::entity fx1 =
        world::play_vfx(scene.world, "fx/emitter.vfx.json", "fx", "part", {0, 0, 0}, false);
    scene.world.step(0.05);
    const entt::entity p1 = world::vfx_layer_entity(scene.world, fx1, "p");
    REQUIRE((p1 != entt::null));
    CHECK(scene.world.ecs().all_of<world::Emitter3D>(p1));
    scene.world.step(0.2);
    scene.world.step(0.2);
    CHECK_FALSE(scene.world.valid(fx1));

    const entt::entity fx2 =
        world::play_vfx(scene.world, "fx/light.vfx.json", "fx", "part", {0, 0, 0}, false);
    scene.world.step(0.05);
    const entt::entity p2 = world::vfx_layer_entity(scene.world, fx2, "p");
    REQUIRE((p2 != entt::null));
    CHECK(scene.world.ecs().all_of<world::PointLight3D>(p2));
    CHECK_FALSE(scene.world.ecs().all_of<world::Emitter3D>(p2));
    CHECK_FALSE(scene.world.ecs().all_of<world::Decal>(p2));
    scene.world.step(0.2);
    scene.world.step(0.2);
    CHECK_FALSE(scene.world.valid(fx2));

    const entt::entity fx3 =
        world::play_vfx(scene.world, "fx/decal.vfx.json", "fx", "part", {0, 0, 0}, false);
    scene.world.step(0.05);
    const entt::entity p3 = world::vfx_layer_entity(scene.world, fx3, "p");
    REQUIRE((p3 != entt::null));
    CHECK(scene.world.ecs().all_of<world::Decal>(p3));
    CHECK_FALSE(scene.world.ecs().all_of<world::PointLight3D>(p3));
    CHECK_FALSE(scene.world.ecs().all_of<world::Emitter3D>(p3));
}

TEST_CASE("vfx: keep_running and pooled spawns reset cleanly to slot 1 after World::clear()") {
    Scene scene;
    scene.files["car.vehicle.json"] = R"({"format": 1, "vfx": {"running": "fx/run.vfx.json"}})";
    scene.files["fx/run.vfx.json"] = R"({"format": 1, "dimension": "2d", "duration": 0.2,
        "loop": true,
        "layers": [{"name": "glow", "components": {"PointLight2D": {"energy": 1.0}}}]})";
    scene.files["fx/hit.vfx.json"] = R"({"format": 1, "duration": 0.1,
        "layers": [{"name": "flash", "components": {"PointLight3D": {"light_energy": 2.0}}}]})";

    const auto spawn_car = [&] {
        return scene.create("car", R"({
            "Transform2D": {},
            "Vehicle2D": {"recipe": "car.vehicle.json", "controls": {"throttle": 1}}
        })");
    };
    spawn_car();
    const entt::entity hit1 =
        world::play_vfx(scene.world, "fx/hit.vfx.json", "boom", "hit", {0, 0, 0}, false);
    REQUIRE((hit1 != entt::null));
    CHECK(scene.world.id_of(hit1) == "boom_hit");
    scene.world.step(0.05);
    REQUIRE((scene.world.find("car_running") != entt::null));
    REQUIRE((scene.world.find("car_running_glow") != entt::null));

    scene.world.clear();
    spawn_car();
    const entt::entity hit2 =
        world::play_vfx(scene.world, "fx/hit.vfx.json", "boom", "hit", {0, 0, 0}, false);
    REQUIRE((hit2 != entt::null));
    CHECK(scene.world.id_of(hit2) == "boom_hit");
    scene.world.step(0.05);
    CHECK((scene.world.find("car_running") != entt::null));
    CHECK((scene.world.find("car_running_glow") != entt::null));
    CHECK((scene.world.find("car_running_glow_2") == entt::null));
}
