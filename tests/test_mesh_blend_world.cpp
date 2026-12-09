#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/core/json.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/pipeline.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace {

namespace asset = slash::asset;
namespace canvas = slash::canvas;
namespace json = slash::json;
namespace render = slash::render;
namespace scene3d = slash::scene3d;
namespace world = slash::world;

// A red box sunk into a green floor, both unshaded, seen from above and in front.
struct Crossing {
    asset::Assets assets{asset::FileSource{
        .read = [](std::string_view) -> slash::Result<std::string> {
            return slash::make_error(slash::ErrorCode::NotFound, "no files");
        },
        .stamp = [](std::string_view) -> std::optional<asset::FileStamp> { return std::nullopt; }}};
    world::ComponentRegistry components;
    world::World world{components};
    entt::entity floor = entt::null;
    entt::entity box = entt::null;

    Crossing() {
        world::register_builtin_components(components);
        canvas::install(world, assets);
        slash::ui::Settings ui;
        ui.viewport = {48.0F, 48.0F};
        slash::ui::set_settings(world, ui);
        create("camera", R"({"Transform3D": {"position": [0, 2, 2.5], "rotation": [-0.6747, 0, 0]},
                             "Camera3D": {"far": 50}})");
        floor = create("floor", R"({"Transform3D": {"position": [0, -0.1, 0]}, "Model3D": {},
                                    "BoxGeometry": {"size": [4, 0.2, 4]},
                                    "Surface3D": {"shading": "unshaded",
                                                  "albedo_color": [0.1, 0.6, 0.2, 1]}})");
        box = create("box", R"({"Transform3D": {"position": [0, 0.3, 0]}, "Model3D": {},
                                "BoxGeometry": {},
                                "Surface3D": {"shading": "unshaded",
                                              "albedo_color": [0.9, 0.15, 0.1, 1]}})");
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

    void blend(entt::entity entity, const world::MeshBlend3D& blend) {
        world.ecs().emplace_or_replace<world::MeshBlend3D>(entity, blend);
    }

    render::Image capture() {
        auto captured = canvas::capture(world, assets);
        REQUIRE(captured.ok());
        return std::move(captured).value().image;
    }
};

// How many pixels of a and b differ in a channel by more than 2.
std::size_t differing(const render::Image& a, const render::Image& b) {
    std::size_t count = 0;
    for (std::size_t i = 0; i + 3 < a.pixels.size(); i += 4) {
        for (std::size_t c = 0; c < 3; ++c) {
            if (std::abs(a.pixels[i + c] - b.pixels[i + c]) > 2) {
                ++count;
                break;
            }
        }
    }
    return count;
}

} // namespace

TEST_CASE("MeshBlend3D blends an entity's meshes into the blending meshes they cross") {
    Crossing crossing;
    const render::Image plain = crossing.capture();
    // One blending entity has nothing to blend with.
    crossing.blend(crossing.floor, {});
    CHECK(differing(crossing.capture(), plain) == 0);
    crossing.blend(crossing.box, {.profile = "large"});
    const render::Image blended = crossing.capture();
    CHECK(differing(blended, plain) > 20);
    // A wider blend reaches further.
    crossing.blend(crossing.box, {.profile = "large", .size = 0.4F});
    crossing.blend(crossing.floor, {.size = 0.4F});
    const render::Image wide = crossing.capture();
    CHECK(differing(wide, plain) > differing(blended, plain));

    // In one group, or on layers the other doesn't blend with, they don't blend.
    crossing.blend(crossing.floor, {.group = 3});
    crossing.blend(crossing.box, {.group = 3});
    CHECK(differing(crossing.capture(), plain) == 0);
    crossing.blend(crossing.floor, {.blend_layers = 2});
    crossing.blend(crossing.box, {.blend_mask = 1});
    CHECK(differing(crossing.capture(), plain) == 0);
    // Disabled, without strength or with a profile the project doesn't have, nor does one.
    crossing.blend(crossing.floor, {});
    crossing.blend(crossing.box, {.enabled = false});
    CHECK(differing(crossing.capture(), plain) == 0);
    crossing.blend(crossing.box, {.strength = 0.0F});
    CHECK(differing(crossing.capture(), plain) == 0);
    crossing.blend(crossing.box, {.profile = "huge"});
    CHECK(differing(crossing.capture(), plain) == 0);

    // The project's settings turn it off, and add profiles.
    crossing.blend(crossing.box, {.profile = "moss"});
    canvas::Settings settings = canvas::settings(crossing.world);
    settings.mesh_blend.profiles.push_back({.name = "moss", .size = 0.2F});
    canvas::set_settings(crossing.world, settings);
    CHECK(differing(crossing.capture(), plain) > 20);
    settings.mesh_blend.quality = render::MeshBlendQuality::Disabled;
    canvas::set_settings(crossing.world, settings);
    CHECK(differing(crossing.capture(), plain) == 0);
}

TEST_CASE("a pipeline file turns mesh blending off") {
    render::Scene3D scene;
    CHECK(scene.mesh_blend.quality == render::MeshBlendQuality::Medium);
    scene3d::apply_pipeline_passes({{"mesh_blend", true}}, scene);
    CHECK(scene.mesh_blend.quality == render::MeshBlendQuality::Medium);
    scene3d::apply_pipeline_passes({{"mesh_blend", false}}, scene);
    CHECK(scene.mesh_blend.quality == render::MeshBlendQuality::Disabled);
}
