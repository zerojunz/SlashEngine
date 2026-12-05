#include "../engine/render/src/mesh_shading.hpp"

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/terrain.hpp"
#include "slash/scene3d/virtual_texture.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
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
namespace json = slash::json;
namespace render = slash::render;
namespace scene3d = slash::scene3d;
namespace world = slash::world;
using slash::Vec2;
using slash::Vec3;
using Rgba = std::array<std::uint8_t, 4>;

render::Image filled(std::uint32_t size, Rgba fill) {
    render::Image image;
    image.width = size;
    image.height = size;
    for (std::uint32_t i = 0; i < size * size; ++i) {
        image.pixels.insert(image.pixels.end(), fill.begin(), fill.end());
    }
    return image;
}

Rgba pixel(const render::Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = ((std::size_t{y} * image.width) + x) * 4;
    return {image.pixels[at], image.pixels[at + 1], image.pixels[at + 2], image.pixels[at + 3]};
}

// A world with the built-in components and files in memory.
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
        world.set_file_reader([this](std::string_view path) -> slash::Result<std::string> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no such file");
            }
            return it->second;
        });
        canvas::install(world, assets);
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

} // namespace

TEST_CASE("a virtual texture's tiles nest in a quad tree over its area") {
    world::VirtualTexture3D settings;
    settings.size = {256.0F, 256.0F};
    settings.resolution = 1024;
    settings.tile_size = 128;
    auto made = scene3d::virtual_texture_layout(settings, {0.0F, 5.0F, 0.0F});
    REQUIRE(made.ok());
    const scene3d::VirtualTextureLayout& layout = made.value();
    // 128, 256, 512 and 1024 texels across.
    CHECK(layout.levels == 4);
    CHECK(layout.min.x == doctest::Approx(-128.0));
    CHECK(layout.extent(3).x == doctest::Approx(32.0));

    // A box 32 meters across gets a tile of level 3; one across a tile's edge a coarser one.
    CHECK(scene3d::virtual_level_for(layout, 32.0F) == 3);
    CHECK(scene3d::virtual_level_for(layout, 300.0F) == 0);
    CHECK(scene3d::virtual_level_for(layout, 1.0F) == 3);
    const auto inside = scene3d::virtual_tile_for(layout, {0.0F, 0.0F}, {32.0F, 32.0F}, 3);
    REQUIRE(inside.has_value());
    CHECK(*inside == scene3d::VirtualTile{.level = 3, .x = 4, .z = 4});
    const auto across = scene3d::virtual_tile_for(layout, {-10.0F, -10.0F}, {10.0F, 10.0F}, 3);
    REQUIRE(across.has_value());
    CHECK(*across == scene3d::VirtualTile{});
    CHECK_FALSE(scene3d::virtual_tile_for(layout, {100.0F, 0.0F}, {140.0F, 10.0F}, 3).has_value());

    settings.resolution = 1000;
    CHECK_FALSE(scene3d::virtual_texture_layout(settings, {}).ok());
    settings.resolution = 1024;
    settings.tile_size = 100;
    CHECK_FALSE(scene3d::virtual_texture_layout(settings, {}).ok());
}

TEST_CASE("tiles bake the terrain's blended layers with decals drawn over them") {
    scene3d::TerrainData data;
    data.resolution = 65;
    data.heights.assign(65 * 65, 0.0F);
    scene3d::update_ranges(data);
    data.colormap = std::make_shared<const render::Image>(filled(65, {255, 0, 0, 255}));
    world::Terrain3D terrain;
    terrain.resolution = 65;
    world::VirtualTexture3D settings;
    settings.size = {64.0F, 64.0F};
    settings.resolution = 256;
    settings.tile_size = 64;
    const auto layout = scene3d::virtual_texture_layout(settings, {32.0F, 0.0F, 32.0F}).value();

    scene3d::VirtualGround ground;
    ground.data = &data;
    ground.terrain = &terrain;
    // Cell (0, 0) at the world's origin, a meter a cell.
    scene3d::VirtualDecal road;
    road.place.origin = {32.0F, 0.0F, 32.0F};
    road.decal.size = {8.0F, 4.0F, 8.0F};
    road.decal.upper_fade = 0.0F;
    road.decal.lower_fade = 0.0F;
    road.albedo = std::make_shared<const render::Image>(filled(4, {0, 0, 255, 255}));
    ground.decals.push_back(road);

    const scene3d::VirtualTileImages root = scene3d::bake_virtual_tile(layout, {}, ground);
    REQUIRE(root.albedo.width == 64);
    // Red, as the color map tints the white first layer, with full roughness; blue under the
    // decal in the middle.
    CHECK(pixel(root.albedo, 2, 2) == Rgba{255, 0, 0, 255});
    CHECK(pixel(root.albedo, 32, 32) == Rgba{0, 0, 255, 255});
    // A flat ground normal: up.
    CHECK(pixel(root.normal, 2, 2) == Rgba{128, 128, 255, 255});
    // A finer tile in the corner holds only red.
    const scene3d::VirtualTileImages corner =
        scene3d::bake_virtual_tile(layout, {.level = 2, .x = 0, .z = 0}, ground);
    CHECK(pixel(corner.albedo, 63, 63) == Rgba{255, 0, 0, 255});
}

TEST_CASE("terrains on a VirtualTexture3D's layers draw from its tiles, decals under it baked in") {
    Scene scene;
    scene.files.emplace("road.png", render::encode_png(filled(4, {0, 0, 255, 255})).value());
    scene.create("camera",
                 R"({"Transform3D": {"position": [32, 30, 32], "rotation": [-1.5707963, 0, 0]},
                     "Camera3D": {"projection": "orthogonal", "size": 40}})");
    scene.create("sun", R"({"Transform3D": {"rotation": [-1.5707963, 0, 0]}, "SunLight3D": {}})");
    scene.create("land", R"({"Transform3D": {},
        "Terrain3D": {"resolution": 65, "chunk_size": 16}})");
    // Without a virtual texture, a decal draws in the clustered renderer only; the ground is
    // white.
    const entt::entity vt = scene.create("ground", R"({"Transform3D": {"position": [32, 0, 32]},
        "VirtualTexture3D": {"size": [64, 64], "resolution": 256, "tile_size": 64,
                             "tiles_per_frame": 1}})");
    const entt::entity road = scene.create("road", R"({"Transform3D": {},
        "Decal": {"size": [8, 4, 8], "texture_albedo": "road.png", "upper_fade": 0,
                  "lower_fade": 0}})");
    scene.world.ecs().get<world::Transform3D>(vt).children.push_back(road);

    // One tile a frame: the root first, finer ones as frames go by.
    canvas::Capture captured = scene.capture();
    const std::size_t first = captured.virtual_tiles;
    CHECK(first == 1);
    for (int i = 0; i < 8; ++i) {
        captured = scene.capture();
    }
    CHECK(captured.virtual_tiles > first);
    // The road is drawn into the ground, blue in the middle; the rest is white.
    const render::Image& image = captured.image;
    const Rgba middle = pixel(image, image.width / 2, image.height / 2);
    CHECK(middle[2] > middle[0] + 40);
    const Rgba edge = pixel(image, image.width / 8, image.height / 2);
    CHECK(edge[0] > edge[2] - 10);

    // Off its layers, the terrain blends its layers again.
    scene.world.ecs().get<world::VirtualTexture3D>(vt).layers = 2;
    captured = scene.capture();
    CHECK(captured.virtual_tiles == 0);
}

TEST_CASE("devices whose mesh shader leaves virtual ground out draw a tile's terrain from layers") {
    render::Material3D material;
    material.terrain.enabled = true;
    material.terrain.layers[0].albedo_bump.texture = static_cast<render::TextureId>(7);
    material.terrain.virtual_ground.texture = static_cast<render::TextureId>(8);
    material.terrain.virtual_normal.texture = static_cast<render::TextureId>(9);
    material.terrain.virtual_rect = {0.5F, 0.5F, 0.25F, 0.25F};
    namespace detail = slash::render::detail;
    const std::uint32_t tiled = detail::mesh_surface_uniforms(material, 1).options[3];
    CHECK((tiled & detail::kMeshTerrainVirtual) != 0);
    CHECK(detail::mesh_texture_slots(material)[3].texture == static_cast<render::TextureId>(8));

    // The OpenGL devices' GLSL ES has no virtual ground: the same draw blends the layers.
    const render::Material3D layered = detail::without_virtual_ground(material);
    const std::uint32_t blended = detail::mesh_surface_uniforms(layered, 1).options[3];
    CHECK((blended & detail::kMeshTerrain) != 0);
    CHECK((blended & detail::kMeshTerrainVirtual) == 0);
    CHECK(detail::mesh_texture_slots(layered)[3].texture == static_cast<render::TextureId>(7));
    CHECK(layered.terrain.virtual_rect == render::TerrainShading{}.virtual_rect);
    // Anything but terrain shading's tile stays.
    CHECK(detail::without_virtual_ground(layered) == layered);
}
