#include "slash/bench/runtime.hpp"

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/core/math.hpp"
#include "slash/physics3d/physics3d.hpp"
#include "slash/platform/memory.hpp"
#include "slash/platform/platform.hpp"
#include "slash/procedural/foliage.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::bench {
namespace {

using Clock = std::chrono::steady_clock;

constexpr std::array<RuntimeSceneInfo, 5> kScenes{{
    {"entities_10k", "10,000 entities in a multi-level 3D transform hierarchy"},
    {"foliage_50k", "50,000 foliage instances in a Foliage3D grid"},
    {"physics_1k", "1,000 dynamic RigidBody3D boxes over a static floor with raycasts"},
    {"ui_500", "500-control nested UI widget tree"},
    {"tilemap_128", "128x128 TileLayer2D with a procedural atlas and panning camera"},
}};

constexpr std::array<std::string_view, 8> kDrivers = {
    "null", "software", "auto", "vulkan", "metal", "d3d12", "opengl", "opengl_es",
};

constexpr std::string_view kBoxModel = R"({"format": 1,
    "materials": {"body": {"albedo_color": [0.35, 0.6, 0.85, 1.0]}},
    "parts": [{"material": "body", "name": "box", "shape": "box", "size": [0.8, 0.8, 0.8]}]})";

constexpr std::string_view kFloorModel = R"({"format": 1,
    "materials": {"ground": {"albedo_color": [0.45, 0.48, 0.5, 1.0]}},
    "parts": [{"material": "ground", "name": "floor", "shape": "box", "size": [1.0, 1.0, 1.0]}]})";

constexpr std::string_view kBladeModel = R"({"format": 1,
    "materials": {"leaf": {"albedo_color": [0.2, 0.78, 0.25, 1.0], "shading_mode": "unshaded"}},
    "parts": [{"material": "leaf", "name": "blade", "shape": "box", "size": [0.35, 1.0, 0.35],
               "position": [0, 0.5, 0]}]})";

constexpr std::string_view kGrassFoliage = R"({"format": 1, "kind": "grass",
    "mesh": "blade.model.json", "density": 4, "spacing": 0.2, "scale": [0.8, 1.2],
    "cast_shadow": "off"})";

constexpr std::string_view kTilesetJson = R"({"format": 1, "tile_size": [8, 8],
    "sources": {"ground": {"texture": "tiles.png", "tiles": {
        "0,0": {"name": "a"},
        "1,0": {"name": "b"},
        "0,1": {"name": "c"},
        "1,1": {"name": "d"}
    }}}})";

struct MemoryFiles {
    std::map<std::string, std::string, std::less<>> files;

    [[nodiscard]] asset::FileSource source() const {
        return {
            .read = [this](std::string_view path) -> Result<std::string> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return make_error(ErrorCode::NotFound, "no such file: " + std::string(path));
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

struct DeviceContext {
    std::optional<platform::Platform> platform;
    std::unique_ptr<render::RenderDevice> device;
};

Result<DeviceContext> make_device(const RuntimeOptions& options) {
    DeviceContext ctx;
    if (options.driver == "null") {
        ctx.device = render::create_null_device();
        return ctx;
    }
    if (options.driver == "software") {
        ctx.device = render::create_software_device();
        return ctx;
    }

    platform::Config config;
    config.title = "SlashEngine runtime bench";
    config.width = static_cast<int>(options.width);
    config.height = static_cast<int>(options.height);
    config.hidden = true;
    config.opengl = render::uses_opengl(options.driver);
    config.opengl_es = options.driver == "opengl_es";
    if (options.driver == "auto") {
        config.choose_opengl = [] { return false; };
    }

    auto created_platform = platform::Platform::create(config);
    if (created_platform) {
        ctx.platform.emplace(std::move(created_platform).value());
        auto created_device = render::create_device(
            {.window = ctx.platform->window(), .driver = options.driver, .debug = false});
        if (created_device) {
            ctx.device = std::move(created_device).value();
            return ctx;
        }
        if (options.driver != "auto") {
            return created_device.error();
        }
        ctx.platform.reset();
    } else if (options.driver != "auto") {
        return created_platform.error();
    }

    auto headless = render::create_device({.window = nullptr, .driver = "auto", .debug = false});
    if (headless) {
        ctx.device = std::move(headless).value();
        return ctx;
    }
    ctx.device = render::create_software_device();
    return ctx;
}

Result<void> validate_options(const RuntimeOptions& options) {
    if (!std::isfinite(options.scale) || options.scale <= 0.0 || options.scale > 1.0) {
        return make_error(ErrorCode::InvalidArgument, "scale must be finite and in (0, 1]");
    }
    if (options.frames == 0) {
        return make_error(ErrorCode::InvalidArgument, "frames must be greater than 0");
    }
    if (options.width == 0 || options.height == 0) {
        return make_error(ErrorCode::InvalidArgument, "width and height must be greater than 0");
    }
    if (!std::isfinite(options.tick_seconds) || options.tick_seconds <= 0.0) {
        return make_error(ErrorCode::InvalidArgument, "tick_seconds must be finite and positive");
    }
    if (std::ranges::find(kDrivers, options.driver) == kDrivers.end()) {
        return make_error(ErrorCode::InvalidArgument, "unknown render driver: " + options.driver);
    }
    for (const std::string& name : options.scenes) {
        if (std::ranges::find(kScenes, name, &RuntimeSceneInfo::name) == kScenes.end()) {
            return make_error(ErrorCode::InvalidArgument, "unknown runtime scene: " + name);
        }
    }
    return {};
}

double elapsed_ms(Clock::time_point start, Clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

json::Value timing_summary(std::vector<double> samples) {
    std::ranges::sort(samples);
    const std::size_t n = samples.size();
    const double sum = std::accumulate(samples.begin(), samples.end(), 0.0);
    const double mean = sum / static_cast<double>(n);
    const double median =
        (n % 2 == 1) ? samples[n / 2] : (samples[(n / 2) - 1] + samples[n / 2]) * 0.5;
    const std::size_t rank = std::clamp<std::size_t>(
        static_cast<std::size_t>(std::ceil(0.95 * static_cast<double>(n))), 1, n);
    json::Value out;
    out["mean"] = mean;
    out["median"] = median;
    out["p95"] = samples[rank - 1];
    out["min"] = samples.front();
    out["max"] = samples.back();
    return out;
}

Result<std::string> make_tiles_png() {
    render::Image image;
    image.width = 16;
    image.height = 16;
    image.pixels.resize(std::size_t{16} * 16 * 4);
    constexpr std::array<std::array<std::uint8_t, 4>, 4> kPalette{{
        {68, 160, 74, 255},
        {52, 130, 62, 255},
        {70, 130, 190, 255},
        {170, 150, 95, 255},
    }};
    for (std::uint32_t y = 0; y < 16; ++y) {
        for (std::uint32_t x = 0; x < 16; ++x) {
            const std::size_t tile = ((y / 8) * 2) + (x / 8);
            const std::size_t at = ((std::size_t{y} * 16) + x) * 4;
            for (std::size_t c = 0; c < 4; ++c) {
                image.pixels[at + c] = kPalette[tile][c];
            }
        }
    }
    return render::encode_png(image);
}

struct BuiltScene {
    std::function<void(std::uint32_t frame_index)> before_step;
    std::function<void(std::uint32_t frame_index)> after_step;
};

Result<BuiltScene> build_entities_10k(world::World& world, asset::Assets& assets,
                                      MemoryFiles& files, const RuntimeOptions& options) {
    files.files.emplace("box.model.json", std::string(kBoxModel));
    canvas::install(world, assets);
    ui::set_settings(
        world, {.viewport = {static_cast<float>(options.width), static_cast<float>(options.height)},
                .theme = "",
                .allow_system_fallback = false});

    const int count = std::max(16, static_cast<int>(std::lround(10000.0 * options.scale)));
    const int cols =
        std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count)))));
    const int rows = (count + cols - 1) / cols;
    const double spacing = 1.5;
    const double half_x = (static_cast<double>(cols - 1) * spacing) * 0.5;
    const double half_z = (static_cast<double>(rows - 1) * spacing) * 0.5;
    const double span = static_cast<double>(std::max(cols, rows)) * spacing;
    const double cam_y = std::max(4.0, span * 0.6);
    const double cam_z = std::max(6.0, span * 0.9);

    auto cam_res = world.create("camera");
    if (!cam_res) {
        return cam_res.error();
    }
    auto& cam_t = world.ecs().emplace<world::Transform3D>(cam_res.value());
    cam_t.position = {static_cast<real_t>(0.0), static_cast<real_t>(cam_y),
                      static_cast<real_t>(cam_z)};
    cam_t.rotation = {static_cast<real_t>(-std::atan2(cam_y, cam_z)), static_cast<real_t>(0.0),
                      static_cast<real_t>(0.0)};
    auto& cam = world.ecs().emplace<world::Camera3D>(cam_res.value());
    cam.current = true;

    auto sun_res = world.create("sun");
    if (!sun_res) {
        return sun_res.error();
    }
    auto& sun_t = world.ecs().emplace<world::Transform3D>(sun_res.value());
    sun_t.rotation = {static_cast<real_t>(-0.8), static_cast<real_t>(0.6),
                      static_cast<real_t>(0.0)};
    world.ecs().emplace<world::SunLight3D>(sun_res.value());

    std::vector<entt::entity> roots;
    const int roots_target = std::max(1, (rows + 3) / 4);
    roots.reserve(static_cast<std::size_t>(roots_target));
    for (int r = 0; r < roots_target; ++r) {
        auto root_res = world.create("root_" + std::to_string(r));
        if (!root_res) {
            return root_res.error();
        }
        world::Transform3D t;
        t.position = {static_cast<real_t>(0.0), static_cast<real_t>(0.0), static_cast<real_t>(0.0)};
        world.ecs().emplace<world::Transform3D>(root_res.value(), std::move(t));
        roots.push_back(root_res.value());
    }

    int made = 0;
    for (int row = 0; row < rows && made < count; ++row) {
        auto mid_res = world.create("row_" + std::to_string(row));
        if (!mid_res) {
            return mid_res.error();
        }
        const entt::entity mid = mid_res.value();
        world::Transform3D mid_t;
        mid_t.position = {static_cast<real_t>(0.0), static_cast<real_t>(0.0),
                          static_cast<real_t>((static_cast<double>(row) * spacing) - half_z)};
        world.ecs().emplace<world::Transform3D>(mid, std::move(mid_t));
        world.ecs()
            .get<world::Transform3D>(roots[static_cast<std::size_t>(row / 4)])
            .children.push_back(mid);

        auto& mid_children = world.ecs().get<world::Transform3D>(mid).children;
        for (int col = 0; col < cols && made < count; ++col, ++made) {
            auto leaf_res = world.create("e_" + std::to_string(made));
            if (!leaf_res) {
                return leaf_res.error();
            }
            const entt::entity leaf = leaf_res.value();
            world::Transform3D leaf_t;
            leaf_t.position = {static_cast<real_t>((static_cast<double>(col) * spacing) - half_x),
                               static_cast<real_t>(0.0), static_cast<real_t>(0.0)};
            world.ecs().emplace<world::Transform3D>(leaf, std::move(leaf_t));
            world::Model3D model;
            model.mesh = "box.model.json";
            model.cast_shadow = "off";
            world.ecs().emplace<world::Model3D>(leaf, std::move(model));
            mid_children.push_back(leaf);
        }
    }

    BuiltScene scene;
    scene.before_step = [&world, roots = std::move(roots)](std::uint32_t frame_index) {
        const float angle = static_cast<float>(frame_index) * 0.01F;
        for (std::size_t i = 0; i < roots.size(); ++i) {
            const float sign = (i % 2 == 0) ? 1.0F : -1.0F;
            world.ecs().get<world::Transform3D>(roots[i]).rotation.y =
                static_cast<real_t>(angle * sign);
        }
    };
    return scene;
}

Result<BuiltScene> build_foliage_50k(world::World& world, asset::Assets& assets, MemoryFiles& files,
                                     const RuntimeOptions& options) {
    files.files.emplace("blade.model.json", std::string(kBladeModel));
    files.files.emplace("grass.foliage.json", std::string(kGrassFoliage));
    world.set_file_reader(files.source().read);
    canvas::install(world, assets);
    procedural::install_foliage(world);
    ui::set_settings(
        world, {.viewport = {static_cast<float>(options.width), static_cast<float>(options.height)},
                .theme = "",
                .allow_system_fallback = false});

    const int count = std::max(32, static_cast<int>(std::lround(50000.0 * options.scale)));
    const int cols =
        std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count)))));
    const int rows = (count + cols - 1) / cols;
    const double spacing = 0.6;
    const double half_x = (static_cast<double>(cols - 1) * spacing) * 0.5;
    const double half_z = (static_cast<double>(rows - 1) * spacing) * 0.5;
    const double span = static_cast<double>(std::max(cols, rows)) * spacing;
    const double cam_y = std::max(3.5, span * 0.55);
    const double cam_dist = std::max(5.0, span * 0.85);

    auto cam_res = world.create("camera");
    if (!cam_res) {
        return cam_res.error();
    }
    const entt::entity camera = cam_res.value();
    auto& cam_t = world.ecs().emplace<world::Transform3D>(camera);
    cam_t.position = {static_cast<real_t>(0.0), static_cast<real_t>(cam_y),
                      static_cast<real_t>(cam_dist)};
    cam_t.rotation = {static_cast<real_t>(-std::atan2(cam_y - 0.5, cam_dist)),
                      static_cast<real_t>(0.0), static_cast<real_t>(0.0)};
    world.ecs().emplace<world::Camera3D>(camera).current = true;

    auto sun_res = world.create("sun");
    if (!sun_res) {
        return sun_res.error();
    }
    world.ecs().emplace<world::Transform3D>(sun_res.value()).rotation = {
        static_cast<real_t>(-0.8), static_cast<real_t>(0.4), static_cast<real_t>(0.0)};
    world.ecs().emplace<world::SunLight3D>(sun_res.value());

    auto flora_res = world.create("flora");
    if (!flora_res) {
        return flora_res.error();
    }
    world.ecs().emplace<world::Transform3D>(flora_res.value());
    world::FoliageGroup3D group;
    group.type = "grass.foliage.json";
    group.instances.reserve(static_cast<std::size_t>(count) * procedural::kFoliageFloats3D);
    int placed = 0;
    for (int r = 0; r < rows && placed < count; ++r) {
        for (int c = 0; c < cols && placed < count; ++c, ++placed) {
            procedural::FoliagePlace3D place;
            place.position = {static_cast<real_t>((static_cast<double>(c) * spacing) - half_x),
                              static_cast<real_t>(0.0),
                              static_cast<real_t>((static_cast<double>(r) * spacing) - half_z)};
            place.rotation = {
                static_cast<real_t>(0.0),
                static_cast<real_t>((static_cast<double>(placed % 16) / 16.0) * 6.283),
                static_cast<real_t>(0.0)};
            place.scale = 0.85F + (static_cast<float>(placed % 7) * 0.05F);
            procedural::add_foliage(group, place);
        }
    }
    world::Foliage3D foliage;
    foliage.groups.push_back(std::move(group));
    world.ecs().emplace<world::Foliage3D>(flora_res.value(), std::move(foliage));

    BuiltScene scene;
    scene.before_step = [&world, camera, cam_y, cam_dist](std::uint32_t frame_index) {
        const double yaw = static_cast<double>(frame_index) * 0.015;
        auto& transform = world.ecs().get<world::Transform3D>(camera);
        transform.position = {static_cast<real_t>(std::sin(yaw) * cam_dist),
                              static_cast<real_t>(cam_y),
                              static_cast<real_t>(std::cos(yaw) * cam_dist)};
        transform.rotation = {static_cast<real_t>(-std::atan2(cam_y - 0.5, cam_dist)),
                              static_cast<real_t>(yaw), static_cast<real_t>(0.0)};
    };
    return scene;
}

Result<BuiltScene> build_physics_1k(world::World& world, asset::Assets& assets, MemoryFiles& files,
                                    const RuntimeOptions& options) {
    files.files.emplace("box.model.json", std::string(kBoxModel));
    files.files.emplace("floor.model.json", std::string(kFloorModel));
    canvas::install(world, assets);
    ui::set_settings(
        world, {.viewport = {static_cast<float>(options.width), static_cast<float>(options.height)},
                .theme = "",
                .allow_system_fallback = false});

    const int count = std::max(10, static_cast<int>(std::lround(1000.0 * options.scale)));
    const int rays = std::max(4, static_cast<int>(std::lround(100.0 * options.scale)));

    physics3d::Settings settings;
    settings.max_bodies = std::max(10240, count + 64);
    physics3d::install(world, settings);

    const int per_layer = std::max(4, std::min(100, count));
    const int cols =
        std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(per_layer)))));
    const int rows = (per_layer + cols - 1) / cols;
    const int layers = (count + per_layer - 1) / per_layer;
    const double spacing = 1.6;
    const double half_x = (static_cast<double>(cols - 1) * spacing) * 0.5;
    const double half_z = (static_cast<double>(rows - 1) * spacing) * 0.5;
    const double floor_span = (static_cast<double>(std::max(cols, rows)) * spacing) + 12.0;

    auto floor_res = world.create("floor");
    if (!floor_res) {
        return floor_res.error();
    }
    const entt::entity floor = floor_res.value();
    auto& floor_t = world.ecs().emplace<world::Transform3D>(floor);
    floor_t.position = {static_cast<real_t>(0.0), static_cast<real_t>(-0.5),
                        static_cast<real_t>(0.0)};
    floor_t.scale = {static_cast<real_t>(floor_span), static_cast<real_t>(1.0),
                     static_cast<real_t>(floor_span)};
    world.ecs().emplace<world::StaticBody3D>(floor);
    world::Collider3D floor_shape;
    floor_shape.size = {static_cast<real_t>(floor_span), static_cast<real_t>(1.0),
                        static_cast<real_t>(floor_span)};
    world.ecs().emplace<world::Collider3D>(floor, std::move(floor_shape));
    world::Model3D floor_model;
    floor_model.mesh = "floor.model.json";
    floor_model.cast_shadow = "off";
    world.ecs().emplace<world::Model3D>(floor, std::move(floor_model));

    for (int i = 0; i < count; ++i) {
        const int layer = i / per_layer;
        const int slot = i % per_layer;
        const int row = slot / cols;
        const int col = slot % cols;
        auto body_res = world.create("b_" + std::to_string(i));
        if (!body_res) {
            return body_res.error();
        }
        const entt::entity body = body_res.value();
        auto& t = world.ecs().emplace<world::Transform3D>(body);
        t.position = {static_cast<real_t>((static_cast<double>(col) * spacing) - half_x),
                      static_cast<real_t>(2.0 + (static_cast<double>(layer) * 1.6)),
                      static_cast<real_t>((static_cast<double>(row) * spacing) - half_z)};
        world.ecs().emplace<world::RigidBody3D>(body);
        world::Collider3D shape;
        shape.size = {static_cast<real_t>(0.8), static_cast<real_t>(0.8), static_cast<real_t>(0.8)};
        world.ecs().emplace<world::Collider3D>(body, std::move(shape));
        world::Model3D model;
        model.mesh = "box.model.json";
        model.cast_shadow = "off";
        world.ecs().emplace<world::Model3D>(body, std::move(model));
    }

    const double mid_y = 2.0 + (static_cast<double>(layers - 1) * 0.8);
    const double cam_dist = std::max(8.0, floor_span * 0.65);
    const double cam_y = mid_y + (cam_dist * 0.45);
    auto cam_res = world.create("camera");
    if (!cam_res) {
        return cam_res.error();
    }
    auto& cam_t = world.ecs().emplace<world::Transform3D>(cam_res.value());
    cam_t.position = {static_cast<real_t>(0.0), static_cast<real_t>(cam_y),
                      static_cast<real_t>(cam_dist)};
    cam_t.rotation = {static_cast<real_t>(-std::atan2(cam_y - mid_y, cam_dist)),
                      static_cast<real_t>(0.0), static_cast<real_t>(0.0)};
    world.ecs().emplace<world::Camera3D>(cam_res.value()).current = true;

    auto sun_res = world.create("sun");
    if (!sun_res) {
        return sun_res.error();
    }
    world.ecs().emplace<world::Transform3D>(sun_res.value()).rotation = {
        static_cast<real_t>(-0.9), static_cast<real_t>(0.5), static_cast<real_t>(0.0)};
    world.ecs().emplace<world::SunLight3D>(sun_res.value());

    BuiltScene scene;
    scene.after_step = [&world, rays, half_x, half_z, layers](std::uint32_t frame_index) {
        const double top_y = 4.0 + (static_cast<double>(layers) * 2.0);
        const double wobble = static_cast<double>(frame_index % 16) * 0.05;
        std::size_t hits = 0;
        for (int i = 0; i < rays; ++i) {
            const double t =
                (rays > 1) ? static_cast<double>(i) / static_cast<double>(rays - 1) : 0.5;
            const double x = -half_x + (t * 2.0 * half_x) + wobble;
            const double z = -half_z + (static_cast<double>((i * 7) % std::max(1, rays)) /
                                        static_cast<double>(std::max(1, rays))) *
                                           2.0 * half_z;
            const Vec3 from{static_cast<real_t>(x), static_cast<real_t>(top_y),
                            static_cast<real_t>(z)};
            const Vec3 to{static_cast<real_t>(x), static_cast<real_t>(-2.0),
                          static_cast<real_t>(z)};
            if (physics3d::raycast(world, from, to).has_value()) {
                ++hits;
            }
        }
        (void)hits;
    };
    return scene;
}

Result<BuiltScene> build_ui_500(world::World& world, asset::Assets& assets,
                                const RuntimeOptions& options) {
    canvas::install(world, assets);
    ui::set_settings(
        world, {.viewport = {static_cast<float>(options.width), static_cast<float>(options.height)},
                .theme = "",
                .allow_system_fallback = false});

    const int count = std::max(16, static_cast<int>(std::lround(500.0 * options.scale)));
    int made = 0;

    auto root_res = world.create("ui_root");
    if (!root_res) {
        return root_res.error();
    }
    const entt::entity root = root_res.value();
    auto& root_w = world.ecs().emplace<world::Widget>(root);
    root_w.anchor_right = 1.0F;
    root_w.anchor_bottom = 1.0F;
    world.ecs().emplace<world::PanelBox>(root);
    ++made;

    auto stack_res = world.create("ui_stack");
    if (!stack_res) {
        return stack_res.error();
    }
    const entt::entity stack = stack_res.value();
    auto& stack_w = world.ecs().emplace<world::Widget>(stack);
    stack_w.anchor_right = 1.0F;
    stack_w.anchor_bottom = 1.0F;
    world::StackBox stack_box;
    stack_box.vertical = true;
    world.ecs().emplace<world::StackBox>(stack, std::move(stack_box));
    world.ecs().get<world::Widget>(root).children.push_back(stack);
    ++made;

    std::vector<entt::entity> dynamic_labels;
    int row_index = 0;
    while (made < count) {
        auto grid_res = world.create("grid_" + std::to_string(row_index++));
        if (!grid_res) {
            return grid_res.error();
        }
        const entt::entity grid = grid_res.value();
        auto& grid_w = world.ecs().emplace<world::Widget>(grid);
        grid_w.sizing_horizontal = "expand_fill";
        world::GridBox grid_box;
        grid_box.columns = 4;
        world.ecs().emplace<world::GridBox>(grid, grid_box);
        world.ecs().get<world::Widget>(stack).children.push_back(grid);
        ++made;

        for (int col = 0; col < 8 && made < count; ++col, ++made) {
            auto item_res = world.create("ctrl_" + std::to_string(made));
            if (!item_res) {
                return item_res.error();
            }
            const entt::entity item = item_res.value();
            auto& w = world.ecs().emplace<world::Widget>(item);
            w.min_size = {static_cast<real_t>(12.0), static_cast<real_t>(10.0)};
            w.sizing_horizontal = "expand_fill";
            const int kind = made % 3;
            if (kind == 0) {
                world.ecs().emplace<world::PanelBox>(item);
            } else if (kind == 1) {
                world::Label label;
                label.text = "Item " + std::to_string(made);
                world.ecs().emplace<world::Label>(item, std::move(label));
                if (dynamic_labels.size() < 8) {
                    dynamic_labels.push_back(item);
                }
            } else {
                world::Button button;
                button.text = "B" + std::to_string(made);
                world.ecs().emplace<world::Button>(item, std::move(button));
            }
            world.ecs().get<world::Widget>(grid).children.push_back(item);
        }
    }

    BuiltScene scene;
    scene.before_step = [&world, labels = std::move(dynamic_labels)](std::uint32_t frame_index) {
        for (std::size_t i = 0; i < labels.size(); ++i) {
            world.ecs().get<world::Label>(labels[i]).text =
                "Item " + std::to_string(i) + ":" + std::to_string(frame_index);
        }
    };
    return scene;
}

Result<BuiltScene> build_tilemap_128(world::World& world, asset::Assets& assets, MemoryFiles& files,
                                     const RuntimeOptions& options) {
    auto png = make_tiles_png();
    if (!png) {
        return png.error();
    }
    files.files.emplace("tiles.png", std::move(png).value());
    files.files.emplace("ground.tileset.json", std::string(kTilesetJson));
    canvas::install(world, assets);
    ui::set_settings(
        world, {.viewport = {static_cast<float>(options.width), static_cast<float>(options.height)},
                .theme = "",
                .allow_system_fallback = false});

    const int side = std::max(8, static_cast<int>(std::lround(128.0 * options.scale)));
    auto map_res = world.create("map");
    if (!map_res) {
        return map_res.error();
    }
    world.ecs().emplace<world::Transform2D>(map_res.value());
    world::TileLayer2D layer;
    layer.tile_set = "ground.tileset.json";
    layer.legend = {{"a", "a"}, {"b", "b"}, {"c", "c"}, {"d", "d"}};
    layer.collision_enabled = false;
    layer.occlusion_enabled = false;
    layer.navigation_enabled = false;
    layer.rows.reserve(static_cast<std::size_t>(side));
    constexpr std::array<char, 4> kChars{'a', 'b', 'c', 'd'};
    for (int r = 0; r < side; ++r) {
        std::string row;
        row.reserve(static_cast<std::size_t>(side));
        for (int c = 0; c < side; ++c) {
            row.push_back(kChars[static_cast<std::size_t>(((r % 2) * 2) + (c % 2))]);
        }
        layer.rows.push_back(std::move(row));
    }
    world.ecs().emplace<world::TileLayer2D>(map_res.value(), std::move(layer));

    const double center = static_cast<double>(side) * 4.0;
    auto cam_res = world.create("camera");
    if (!cam_res) {
        return cam_res.error();
    }
    const entt::entity camera = cam_res.value();
    auto& cam_t = world.ecs().emplace<world::Transform2D>(camera);
    cam_t.position = {static_cast<real_t>(center), static_cast<real_t>(center)};
    world.ecs().emplace<world::Camera2D>(camera).enabled = true;

    BuiltScene scene;
    scene.before_step = [&world, camera, center](std::uint32_t frame_index) {
        const double t = static_cast<double>(frame_index) * 0.1;
        world.ecs().get<world::Transform2D>(camera).position = {
            static_cast<real_t>(center + (std::sin(t) * 16.0)),
            static_cast<real_t>(center + (std::cos(t) * 16.0))};
    };
    return scene;
}

Result<BuiltScene> build_scene(std::string_view name, world::World& world, asset::Assets& assets,
                               MemoryFiles& files, const RuntimeOptions& options) {
    if (name == "entities_10k") {
        return build_entities_10k(world, assets, files, options);
    }
    if (name == "foliage_50k") {
        return build_foliage_50k(world, assets, files, options);
    }
    if (name == "physics_1k") {
        return build_physics_1k(world, assets, files, options);
    }
    if (name == "ui_500") {
        return build_ui_500(world, assets, options);
    }
    if (name == "tilemap_128") {
        return build_tilemap_128(world, assets, files, options);
    }
    return make_error(ErrorCode::InvalidArgument, "unknown runtime scene: " + std::string(name));
}

Result<json::Value> run_scene(std::string_view name, render::RenderDevice& device,
                              render::TextureId target, const RuntimeOptions& options) {
    const Clock::time_point load_start = Clock::now();
    MemoryFiles files;
    asset::Assets assets(files.source());
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    world::World world(components);

    auto built = build_scene(name, world, assets, files, options);
    if (!built) {
        return built.error();
    }

    canvas::CanvasRenderer renderer(device, assets);
    canvas::CanvasOptions draw_opts;
    draw_opts.target = target;
    draw_opts.width = static_cast<float>(options.width);
    draw_opts.height = static_cast<float>(options.height);
    draw_opts.pixel_width = options.width;
    draw_opts.pixel_height = options.height;

    const double load_ms = elapsed_ms(load_start, Clock::now());

    std::uint32_t frame_index = 0;
    for (std::uint32_t i = 0; i < options.warmup_frames; ++i, ++frame_index) {
        if (built.value().before_step) {
            built.value().before_step(frame_index);
        }
        renderer.before_tick(world);
        world.step(options.tick_seconds);
        if (built.value().after_step) {
            built.value().after_step(frame_index);
        }
        draw_opts.time = static_cast<double>(frame_index + 1) * options.tick_seconds;
        if (i == 0) {
            canvas::FrameContents contents;
            draw_opts.contents = &contents;
            auto drawn = renderer.draw(world, draw_opts);
            draw_opts.contents = nullptr;
            if (!drawn) {
                return drawn.error();
            }
            if (!contents.problems.empty()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "scene " + std::string(name) + " frame problem at " +
                                      contents.problems.front().path + ": " +
                                      contents.problems.front().message);
            }
        } else if (auto drawn = renderer.draw(world, draw_opts); !drawn) {
            return drawn.error();
        }
    }

    std::vector<double> tick_samples;
    std::vector<double> draw_samples;
    std::vector<double> frame_samples;
    tick_samples.reserve(options.frames);
    draw_samples.reserve(options.frames);
    frame_samples.reserve(options.frames);

    std::uint64_t draws = 0;
    std::uint64_t triangles = 0;
    std::uint64_t meshes_culled = 0;
    for (std::uint32_t i = 0; i < options.frames; ++i, ++frame_index) {
        if (built.value().before_step) {
            built.value().before_step(frame_index);
        }
        const Clock::time_point tick_start = Clock::now();
        renderer.before_tick(world);
        world.step(options.tick_seconds);
        if (built.value().after_step) {
            built.value().after_step(frame_index);
        }
        const Clock::time_point tick_end = Clock::now();
        const double tick_ms = elapsed_ms(tick_start, tick_end);

        draw_opts.time = static_cast<double>(frame_index + 1) * options.tick_seconds;
        const render::Stats before = device.stats();
        const Clock::time_point draw_start = Clock::now();
        if (auto drawn = renderer.draw(world, draw_opts); !drawn) {
            return drawn.error();
        }
        const Clock::time_point draw_end = Clock::now();
        const render::Stats after = device.stats();

        const double draw_ms = elapsed_ms(draw_start, draw_end);
        tick_samples.push_back(tick_ms);
        draw_samples.push_back(draw_ms);
        frame_samples.push_back(tick_ms + draw_ms);

        draws = after.draws - before.draws;
        triangles = after.triangles - before.triangles;
        meshes_culled = after.meshes_culled - before.meshes_culled;
    }

    const render::Stats final_stats = device.stats();
    const platform::ProcessMemory mem = platform::process_memory();

    json::Value out;
    out["entities"] = static_cast<std::uint64_t>(world.size());
    out["load_ms"] = load_ms;
    out["tick_ms"] = timing_summary(std::move(tick_samples));
    out["draw_ms"] = timing_summary(std::move(draw_samples));
    out["frame_ms"] = timing_summary(std::move(frame_samples));
    out["draws"] = draws;
    out["triangles"] = triangles;
    out["meshes_culled"] = meshes_culled;
    out["vram_bytes"] = final_stats.texture_bytes;
    out["transient_bytes"] = final_stats.transient_allocated_bytes;
    out["rss_bytes"] = mem.resident;
    out["peak_rss_bytes"] = mem.peak;
    return out;
}

std::optional<double> as_number(const json::Value* value) {
    if (value == nullptr || !value->is_number()) {
        return std::nullopt;
    }
    return value->as_double();
}

json::Value make_regression(std::string what, const json::Value& baseline, const json::Value& now) {
    json::Value out;
    out["what"] = std::move(what);
    out["baseline"] = baseline;
    out["now"] = now;
    return out;
}

void check_metric(json::Array& out, std::string_view scene, std::string_view metric,
                  const json::Value* base_val, const json::Value* now_val, double tolerance) {
    const auto base = as_number(base_val);
    const auto now = as_number(now_val);
    if (!base.has_value() || !now.has_value() || *base <= 0.0) {
        return;
    }
    if (*now > *base * (1.0 + tolerance)) {
        out.push_back(
            make_regression(std::string(scene) + "/" + std::string(metric), *base_val, *now_val));
    }
}

}

std::span<const RuntimeSceneInfo> runtime_scenes() noexcept {
    return kScenes;
}

Result<json::Value> run_runtime(const RuntimeOptions& options) {
    if (auto valid = validate_options(options); !valid) {
        return valid.error();
    }

    auto ctx = make_device(options);
    if (!ctx) {
        return ctx.error();
    }

    const render::TextureDesc desc{
        .width = options.width,
        .height = options.height,
        .filter = render::Filter::Linear,
        .render_target = true,
        .format = render::TextureFormat::Rgba8,
    };
    auto target = ctx.value().device->create_texture(desc);
    if (!target) {
        return target.error();
    }

    std::vector<std::string_view> selected;
    if (options.scenes.empty()) {
        selected.reserve(kScenes.size());
        for (const RuntimeSceneInfo& info : kScenes) {
            selected.push_back(info.name);
        }
    } else {
        selected.reserve(options.scenes.size());
        for (const std::string& name : options.scenes) {
            selected.push_back(name);
        }
    }

    json::Value scenes_json = json::Object{};
    for (const std::string_view name : selected) {
        auto result = run_scene(name, *ctx.value().device, target.value(), options);
        if (!result) {
            ctx.value().device->destroy_texture(target.value());
            return result.error();
        }
        scenes_json[name] = std::move(result).value();
    }

    ctx.value().device->destroy_texture(target.value());

    json::Value report;
    report["format"] = 1;
    report["driver"] = std::string(render::backend_name(ctx.value().device->backend()));
    report["width"] = options.width;
    report["height"] = options.height;
    report["warmup_frames"] = options.warmup_frames;
    report["frames"] = options.frames;
    report["scale"] = options.scale;
    report["scenes"] = std::move(scenes_json);
    return report;
}

json::Array runtime_regressions(const json::Value& report, const json::Value& baseline,
                                double tolerance) {
    json::Array out;
    const json::Value* scenes = report.find("scenes");
    if (scenes == nullptr || !scenes->is_object()) {
        return out;
    }
    const json::Value* base_scenes = baseline.find("scenes");
    for (const auto& [name, now] : scenes->as_object()) {
        const json::Value* base = (base_scenes != nullptr && base_scenes->is_object())
                                      ? base_scenes->find(name)
                                      : nullptr;
        if (base == nullptr || !base->is_object()) {
            out.push_back(make_regression(name, json::Value(), "new"));
            continue;
        }
        const json::Value* now_frame = now.find("frame_ms");
        const json::Value* base_frame = base->find("frame_ms");
        check_metric(out, name, "frame_ms/median",
                     base_frame != nullptr ? base_frame->find("median") : nullptr,
                     now_frame != nullptr ? now_frame->find("median") : nullptr, tolerance);
        for (const std::string_view metric : {"load_ms", "draws", "vram_bytes", "peak_rss_bytes"}) {
            check_metric(out, name, metric, base->find(metric), now.find(metric), tolerance);
        }
    }
    return out;
}

}
