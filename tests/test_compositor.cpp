
#include "devices.hpp"

#include "slash/asset/assets.hpp"
#include "slash/canvas/canvas.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/text.hpp"
#include "slash/render/compositor.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/pipeline_order.hpp"
#include "slash/render/shader.hpp"
#include "slash/scene3d/pipeline.hpp"
#include "slash/scene3d/scene3d.hpp"
#include "slash/shader_compiler/shader_compiler.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace asset = slash::asset;
namespace canvas = slash::canvas;
namespace json = slash::json;
namespace render = slash::render;
namespace scene3d = slash::scene3d;
namespace shader_compiler = slash::shader_compiler;
namespace world = slash::world;

namespace {

using Float3 = std::array<float, 3>;
using Mat4 = std::array<float, 16>;

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? "" : parsed.error().message));
    return std::move(parsed).value();
}

render::CompiledShader compiled(const render::ShaderSource& source) {
    static std::vector<std::pair<render::ShaderSource, render::CompiledShader>> made;
    for (const auto& [from, shader] : made) {
        if (from == source) {
            return shader;
        }
    }
    auto result = shader_compiler::compile(source);
    REQUIRE_MESSAGE(result.ok(), (result.ok() ? "" : result.error().message));
    made.emplace_back(source, std::move(result).value());
    return made.back().second;
}

std::vector<render::Vertex3D> quad(const Float3& center, const Float3& u, const Float3& up,
                                   const Float3& normal, float size) {
    const auto corner = [&](float s, float t) {
        render::Vertex3D vertex{};
        for (std::size_t i = 0; i < 3; ++i) {
            vertex.position.at(i) =
                center.at(i) + (u.at(i) * s * size * 0.5F) + (up.at(i) * t * size * 0.5F);
        }
        vertex.normal = normal;
        vertex.tangent = {u[0], u[1], u[2], 1.0F};
        vertex.uv = {(s + 1.0F) * 0.5F, (1.0F - t) * 0.5F};
        return vertex;
    };
    return {corner(-1, 1), corner(1, 1),  corner(1, -1),
            corner(-1, 1), corner(1, -1), corner(-1, -1)};
}

std::vector<render::Vertex3D> cube() {
    struct Face {
        Float3 normal;
        Float3 u;
        Float3 up;
    };
    const std::array<Face, 6> faces{{
        {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
        {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
        {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}},
        {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
        {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},
        {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}},
    }};
    std::vector<render::Vertex3D> out;
    for (const Face& face : faces) {
        const Float3 center{face.normal[0] * 0.5F, face.normal[1] * 0.5F, face.normal[2] * 0.5F};
        const std::vector<render::Vertex3D> side = quad(center, face.u, face.up, face.normal, 1.0F);
        out.insert(out.end(), side.begin(), side.end());
    }
    return out;
}

Mat4 placed(float degrees, float x, float y, float z) {
    const slash::Vec2 turn = slash::cos_sin(degrees * std::numbers::pi_v<float> / 180.0F);
    return {static_cast<float>(turn.x), 0, static_cast<float>(-turn.y), 0, 0, 1, 0, 0,
            static_cast<float>(turn.y), 0, static_cast<float>(turn.x),  0, x, y, z, 1};
}

render::Scene3D lit_scene(render::RenderMethod method) {
    render::Scene3D scene;
    scene.method = method;
    scene.camera = render::look_at({2.0F, 1.6F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 100.0F);
    scene.ambient = {0.3F, 0.3F, 0.35F};
    scene.ambient_energy = 0.6F;
    scene.lights = {{.type = render::LightType::Directional,
                     .color = {1.0F, 0.95F, 0.9F},
                     .direction = {-0.4F, -0.8F, -0.45F}}};
    return scene;
}

render::ShaderSource tint() {
    return {.path = "shaders/tint.hlsl",
            .code = R"(void fragment() {
    COLOR.rgb = COLOR.rgb * shade.rgb + float3(0.0, 0.0, 0.2) * SCREEN_UV.y;
}
)",
            .type = render::ShaderType::Compositor,
            .params = {{.name = "shade", .components = 4, .slot = 0}}};
}

render::ShaderSource outline() {
    return {.path = "shaders/outline.hlsl",
            .code = R"(void fragment() {
    float d = depth_texture(SCREEN_UV);
    float right = depth_texture(SCREEN_UV + float2(SCREEN_PIXEL_SIZE.x, 0.0));
    float below = depth_texture(SCREEN_UV + float2(0.0, SCREEN_PIXEL_SIZE.y));
    float edge = saturate((abs(d - right) + abs(d - below)) * 20.0);
    float4 nr = normal_roughness_texture(SCREEN_UV);
    COLOR.rgb = lerp(COLOR.rgb, nr.xyz * 0.5 + 0.5, 0.25) * (1.0 - 0.8 * edge);
}
)",
            .type = render::ShaderType::Compositor,
            .params = {}};
}

render::ShaderSource vignette() {
    return {.path = "shaders/vignette.hlsl",
            .code = R"(void fragment() {
    float2 step = SCREEN_PIXEL_SIZE;
    float3 blur = (screen_texture(SCREEN_UV + step * 0.5) +
                   screen_texture(SCREEN_UV - step * 0.5)).rgb * 0.5;
    float fade = 1.0 - strength * dot(SCREEN_UV - 0.5, SCREEN_UV - 0.5);
    COLOR.rgb = blur * fade * texture(paper, SCREEN_UV).rgb;
}
)",
            .type = render::ShaderType::Compositor,
            .params = {{.name = "strength", .components = 1, .slot = 0},
                       {.name = "paper", .components = 0, .slot = 0}}};
}

struct DeviceEffects {
    render::RenderDevice* device;
    std::array<render::ShaderId, 3> shaders{};
    render::TextureId paper{};

    explicit DeviceEffects(render::RenderDevice& on) : device(&on) {
        const std::array<render::ShaderSource, 3> sources{tint(), outline(), vignette()};
        for (std::size_t i = 0; i < sources.size(); ++i) {
            auto made = on.create_shader(compiled(sources.at(i)));
            REQUIRE_MESSAGE(made.ok(), (made.ok() ? "" : made.error().message));
            shaders.at(i) = made.value();
        }
        std::vector<std::uint8_t> texels;
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                texels.insert(texels.end(), {static_cast<std::uint8_t>(200 + (x * 15)),
                                             static_cast<std::uint8_t>(240 - (y * 10)), 220, 255});
            }
        }
        auto texture = on.create_texture({.width = 4, .height = 4}, texels);
        REQUIRE(texture.ok());
        paper = texture.value();
    }
    ~DeviceEffects() {
        for (const render::ShaderId id : shaders) {
            device->destroy_shader(id);
        }
        device->destroy_texture(paper);
    }
    DeviceEffects(const DeviceEffects&) = delete;
    DeviceEffects& operator=(const DeviceEffects&) = delete;
    DeviceEffects(DeviceEffects&&) = delete;
    DeviceEffects& operator=(DeviceEffects&&) = delete;

    [[nodiscard]] std::vector<render::CompositorEffect3D>
    effects(std::array<render::EffectCallback, 3> points) const {
        std::vector<render::CompositorEffect3D> out(3);
        out[0] = {.shader = shaders[0], .callback = points[0]};
        out[0].constants[0] = {0.7F, 0.85F, 1.1F, 1.0F};
        out[1] = {.shader = shaders[1], .callback = points[1], .normal_roughness = true};
        out[2] = {.shader = shaders[2], .callback = points[2]};
        out[2].constants[0] = {1.6F, 0.0F, 0.0F, 0.0F};
        out[2].textures[0] = paper;
        return out;
    }
};

render::Image draw(render::RenderDevice& device, const render::Scene3D& scene, bool meshes = true) {
    auto target = device.create_texture({.width = 64, .height = 64, .render_target = true});
    auto box = device.create_mesh(cube(), {});
    auto card = device.create_mesh(quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0F), {});
    REQUIRE(target.ok());
    REQUIRE(box.ok());
    REQUIRE(card.ok());
    render::Material3D solid;
    solid.albedo = {0.9F, 0.6F, 0.4F, 1.0F};
    render::Material3D sheet;
    sheet.albedo = {0.2F, 0.5F, 0.9F, 0.5F};
    sheet.cull = render::CullMode::Disabled;
    sheet.transparency = render::Transparency::Alpha;
    REQUIRE(device
                .begin_frame(
                    {.target = target.value(), .clear = {0.2F, 0.3F, 0.5F, 1.0F}, .scene = scene})
                .ok());
    if (meshes) {
        CHECK(device.draw_mesh(box.value(), placed(30, -0.5F, 0, -0.6F), solid).ok());
        CHECK(device.draw_mesh(card.value(), placed(-20, 0.4F, 0.1F, 0.8F), sheet).ok());
    }
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target.value());
    REQUIRE_MESSAGE(image.ok(), (image.ok() ? "" : image.error().message));
    device.destroy_mesh(box.value());
    device.destroy_mesh(card.value());
    device.destroy_texture(target.value());
    return image.value();
}

std::pair<int, std::string> differences(const render::Image& got, const render::Image& want,
                                        int tolerance = 2) {
    REQUIRE(got.width == want.width);
    REQUIRE(got.height == want.height);
    int count = 0;
    std::string first;
    for (std::uint32_t y = 0; y < got.height; ++y) {
        for (std::uint32_t x = 0; x < got.width; ++x) {
            const std::size_t at = ((std::size_t{y} * got.width) + x) * 4;
            for (std::size_t c = 0; c < 4; ++c) {
                if (std::abs(int{got.pixels[at + c]} - int{want.pixels[at + c]}) > tolerance) {
                    if (count == 0) {
                        first = "(" + std::to_string(x) + ", " + std::to_string(y) + ")";
                    }
                    ++count;
                    break;
                }
            }
        }
    }
    return {count, first};
}

std::array<int, 3> pixel(const render::Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t i = ((std::size_t{y} * image.width) + x) * 4;
    return {image.pixels[i], image.pixels[i + 1], image.pixels[i + 2]};
}

using render::EffectCallback;

std::vector<std::pair<std::string, render::Scene3D>> scenes(const DeviceEffects& effects) {
    std::vector<std::pair<std::string, render::Scene3D>> out;
    const auto with = [&](std::string name, std::array<EffectCallback, 3> points,
                          render::RenderMethod method = render::RenderMethod::ForwardPlus) {
        render::Scene3D scene = lit_scene(method);
        scene.effects = effects.effects(points);
        out.emplace_back(std::move(name), std::move(scene));
    };
    with("pre_opaque, post_opaque, post_transparent",
         {EffectCallback::PreOpaque, EffectCallback::PostOpaque, EffectCallback::PostTransparent});
    with("post_sky, pre_transparent, pre_transparent",
         {EffectCallback::PostSky, EffectCallback::PreTransparent, EffectCallback::PreTransparent});
    with("compatibility",
         {EffectCallback::PreOpaque, EffectCallback::PostOpaque, EffectCallback::PostTransparent},
         render::RenderMethod::Compatibility);
    return out;
}

}

TEST_CASE("a compositor shader compiles into a screen pass and its CPU twin") {
    const render::CompiledShader shader = compiled(vignette());
    CHECK(shader.type == render::ShaderType::Compositor);
    CHECK_FALSE(shader.spirv_fragment.empty());
    CHECK_FALSE(shader.cpu_fragment.empty());
    CHECK_FALSE(shader.wgsl_fragment.empty());
    render::ShaderSource taken = tint();
    taken.params[0].name = "COLOR";
    CHECK_FALSE(shader_compiler::compile(taken).ok());
}

TEST_CASE("compositor effects change the frame at their points on the software device") {
    const auto software = render::create_software_device();
    const DeviceEffects effects(*software);
    const render::Image plain = draw(*software, lit_scene(render::RenderMethod::ForwardPlus));
    render::Scene3D tinted = lit_scene(render::RenderMethod::ForwardPlus);
    tinted.effects = {effects.effects(
        {EffectCallback::PreOpaque, EffectCallback::PreOpaque, EffectCallback::PreOpaque})[0]};
    const render::Image sky_only = draw(*software, tinted);
    CHECK(pixel(sky_only, 2, 2) != pixel(plain, 2, 2));
    CHECK(pixel(sky_only, 30, 28) == pixel(plain, 30, 28));
    tinted.effects[0].callback = EffectCallback::PostTransparent;
    const render::Image over_all = draw(*software, tinted);
    CHECK(pixel(over_all, 30, 28) != pixel(plain, 30, 28));
    render::Scene3D compatibility = lit_scene(render::RenderMethod::Compatibility);
    const render::Image compatible = draw(*software, compatibility);
    compatibility.effects = tinted.effects;
    compatibility.effects[0].callback = EffectCallback::PreOpaque;
    const render::Image compat_sky_only = draw(*software, compatibility);
    CHECK(pixel(compat_sky_only, 2, 2) != pixel(compatible, 2, 2));
    CHECK(pixel(compat_sky_only, 30, 28) == pixel(compatible, 30, 28));
    compatibility.effects[0].callback = EffectCallback::PostTransparent;
    const render::Image compat_over_all = draw(*software, compatibility);
    CHECK(pixel(compat_over_all, 30, 28) != pixel(compatible, 30, 28));
    tinted.effects[0].callback = EffectCallback::PostOpaque;
    CHECK(pixel(draw(*software, tinted, false), 30, 30) !=
          pixel(draw(*software, lit_scene(render::RenderMethod::ForwardPlus), false), 30, 30));
    compatibility.effects[0].callback = EffectCallback::PostOpaque;
    CHECK(pixel(draw(*software, compatibility, false), 30, 30) !=
          pixel(draw(*software, lit_scene(render::RenderMethod::Compatibility), false), 30, 30));
}

TEST_CASE("a device refuses effects whose shader or textures it doesn't have") {
    const auto software = render::create_software_device();
    const DeviceEffects effects(*software);
    auto target = software->create_texture({.width = 8, .height = 8, .render_target = true});
    REQUIRE(target.ok());
    render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
    scene.effects = effects.effects(
        {EffectCallback::PreOpaque, EffectCallback::PreOpaque, EffectCallback::PreOpaque});
    scene.effects[2].textures[1] = static_cast<render::TextureId>(9999);
    auto begun = software->begin_frame({.target = target.value(), .clear = {}, .scene = scene});
    REQUIRE_FALSE(begun.ok());
    CHECK(begun.error().message == "compositor effect 2 names no texture 9999");
    const render::CompositorEffect3D first = scene.effects[0];
    scene.effects.assign(render::kMaxCompositorEffects + 1, first);
    begun = software->begin_frame({.target = target.value(), .clear = {}, .scene = scene});
    REQUIRE_FALSE(begun.ok());
    CHECK(begun.error().message.starts_with("a scene takes up to 16 compositor effects"));
    software->destroy_texture(target.value());
}

TEST_CASE("every device draws compositor effects as the software device does") {
    const auto software = render::create_software_device();
    std::vector<render::Image> expected;
    std::vector<render::Image> compat_expected;
    {
        const DeviceEffects effects(*software);
        const auto list = scenes(effects);
        for (const auto& [name, scene] : list) {
            expected.push_back(draw(*software, scene));
            render::Scene3D compat = scene;
            compat.method = render::RenderMethod::Compatibility;
            compat_expected.push_back(draw(*software, compat));
        }
        CHECK(
            differences(expected[0], draw(*software, lit_scene(render::RenderMethod::ForwardPlus)))
                .first > 1000);
    }
    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const DeviceEffects effects(*device);
        const bool opengl = device->backend() == render::Backend::OpenGl ||
                            device->backend() == render::Backend::OpenGlEs;
        const auto list = scenes(effects);
        for (std::size_t i = 0; i < list.size(); ++i) {
            CAPTURE(list.at(i).first);
            const render::Image& want = opengl ? compat_expected.at(i) : expected.at(i);
            const render::Image image = draw(*device, list.at(i).second);
            const auto [count, first] = differences(image, want);
            CAPTURE(first);
            CHECK(count <= 12);
            if (count > 12) {
                auto drawn = render::encode_png(image);
                auto wanted = render::encode_png(want);
                REQUIRE(drawn.ok());
                REQUIRE(wanted.ok());
                MESSAGE("drawn, as a base64 PNG: " << slash::base64_encode(drawn.value()));
                MESSAGE("expected, as a base64 PNG: " << slash::base64_encode(wanted.value()));
            }
        }
    }
}

TEST_CASE("pipeline files are checked and read") {
    const json::Value good = parse(R"({
        "passes": {"ssao": false, "glow": true},
        "effects": [
            {"name": "outline", "material": "fx/outline.material.json",
             "effect_callback_type": "post_opaque", "needs_normal_roughness": true,
             "material_params": {"width": 2}, "code": "pulse"},
            {"name": "grade", "material": "fx/grade.material.json", "enabled": false}
        ]})");
    CHECK(scene3d::validate_pipeline(good).empty());
    auto file = scene3d::parse_pipeline(good);
    REQUIRE(file.ok());
    CHECK(file.value().passes == std::map<std::string, bool>{{"glow", true}, {"ssao", false}});
    REQUIRE(file.value().effects.size() == 2);
    const scene3d::PipelineEffect& outline = file.value().effects[0];
    CHECK(outline.callback == EffectCallback::PostOpaque);
    CHECK(outline.needs_normal_roughness);
    CHECK(outline.code == "pulse");
    CHECK(outline.material_params.at("width").as_double() == 2.0);
    CHECK(file.value().effects[1].callback == EffectCallback::PostTransparent);
    CHECK_FALSE(file.value().effects[1].enabled);

    const auto first_error = [](std::string_view text) {
        const auto errors = scene3d::validate_pipeline(parse(text));
        REQUIRE_FALSE(errors.empty());
        return errors.front();
    };
    CHECK(first_error(R"({"passes": {"bloom": false}})").path == "/passes/bloom");
    CHECK(first_error(R"({"effects": [{"name": "a", "material": "a.png"}]})").path ==
          "/effects/0/material");
    CHECK(first_error(R"({"effects": [{"name": "a", "material": "a.material.json",
                          "effect_callback_type": "post_sky_x"}]})")
              .path == "/effects/0/effect_callback_type");
    const json::ValidationError twice = first_error(
        R"({"effects": [{"name": "a", "material": "a.material.json"},
                        {"name": "a", "material": "b.material.json"}]})");
    CHECK(twice.path == "/effects/1/name");
    CHECK(twice.message == "another effect is named \"a\"");
    CHECK(scene3d::effect_callback_name(EffectCallback::PreTransparent) == "pre_transparent");
    CHECK(scene3d::effect_callback_name(EffectCallback::PostUpscale) == "post_upscale");
    CHECK(scene3d::effect_callback_name(EffectCallback::PostTonemap) == "post_tonemap");
    CHECK(scene3d::effect_callback_named("post_upscale") == EffectCallback::PostUpscale);
    CHECK(scene3d::effect_callback_named("post_tonemap") == EffectCallback::PostTonemap);
    const json::Value later = parse(R"({
        "effects": [
            {"name": "after_scale", "material": "fx/scale.material.json",
             "effect_callback_type": "post_upscale"},
            {"name": "after_tone", "material": "fx/tone.material.json",
             "effect_callback_type": "post_tonemap"}
        ]})");
    CHECK(scene3d::validate_pipeline(later).empty());
    auto later_file = scene3d::parse_pipeline(later);
    REQUIRE(later_file.ok());
    REQUIRE(later_file.value().effects.size() == 2);
    CHECK(later_file.value().effects[0].callback == EffectCallback::PostUpscale);
    CHECK(later_file.value().effects[1].callback == EffectCallback::PostTonemap);
    CHECK(scene3d::is_pipeline_path("render/look.pipeline.json"));
}

namespace {

std::vector<std::string_view> stage_names(const render::PipelineOrder& order) {
    std::vector<std::string_view> out;
    out.reserve(order.stages.size());
    for (const render::PipelineStage stage : order.stages) {
        out.push_back(render::pipeline_stage_name(stage));
    }
    return out;
}

bool contains_text(std::string_view haystack, std::string_view needle) {
    return haystack.find(needle) != std::string_view::npos;
}

struct OrderScene {
    std::map<std::string, std::string, std::less<>> files;
    std::map<std::string, std::int64_t, std::less<>> stamps;
    asset::Assets assets{source()};
    world::ComponentRegistry components;
    world::World world{components};

    OrderScene() {
        world::register_builtin_components(components);
        asset::attach(world.ecs(), assets);
        world.set_file_reader([this](std::string_view path) -> slash::Result<std::string> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no such file");
            }
            return it->second;
        });
    }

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
                const auto stamp_it = stamps.find(path);
                const std::int64_t modified = stamp_it != stamps.end() ? stamp_it->second : 1;
                return asset::FileStamp{.modified = modified, .size = it->second.size()};
            },
        };
    }

    void write(const std::string& path, std::string text) {
        files[path] = std::move(text);
        stamps[path] += 1;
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

}

TEST_CASE("pipeline stage table and compact default order stay consistent") {
    CHECK(sizeof(render::PipelineOrder) == render::kPipelineStageCount);
    const render::Scene3D direct_scene;
    CHECK(direct_scene.pipeline_order == render::default_pipeline_order());
    const scene3d::PipelineFile default_file;
    CHECK(default_file.order == render::default_pipeline_order());
    CHECK(scene3d::parse_pipeline(parse("{}")).value().order == render::default_pipeline_order());
    CHECK(scene3d::parse_pipeline(parse(R"({"order": []})")).value().order ==
          render::default_pipeline_order());

    const json::Value schema = scene3d::pipeline_schema();
    const json::Value* order_schema = schema.find("properties")->find("order");
    REQUIRE(order_schema != nullptr);
    const json::Array& enum_values = order_schema->find("items")->find("enum")->as_array();
    REQUIRE(enum_values.size() == render::kPipelineStageCount);
    for (std::size_t i = 0; i < render::kPipelineStageCount; ++i) {
        CHECK(enum_values[i].as_string() == render::kPipelineStages.at(i).name);
        CHECK(render::pipeline_stage_named(enum_values[i].as_string()) ==
              render::kPipelineStages.at(i).stage);
        CHECK(render::default_pipeline_order().position(render::kPipelineStages.at(i).stage) == i);
    }

    std::size_t scheduled_switches = 0;
    std::size_t non_independent_switches = 0;
    for (const std::string_view pass : scene3d::kPipelinePasses) {
        if (render::pipeline_stage_named(pass).has_value()) {
            ++scheduled_switches;
        } else {
            CHECK((pass == "decals" || pass == "fog" || pass == "adjustments" || pass == "probes"));
            ++non_independent_switches;
        }
    }
    CHECK(scheduled_switches == 15);
    CHECK(non_independent_switches == 4);
    CHECK(scheduled_switches + non_independent_switches == scene3d::kPipelinePasses.size());
}

TEST_CASE("pipeline order validates duplicates, unknowns, and non-independent switches at exact "
          "JSON pointers") {
    const auto first_error = [](std::string_view text) {
        const auto errors = scene3d::validate_pipeline(parse(text));
        REQUIRE_FALSE(errors.empty());
        return errors.front();
    };

    const std::vector<std::string_view> literal_default{
        "shadows", "volumetric_fog", "prepass",       "ssao", "ray_tracing", "sdfgi", "ssr",
        "opaque",  "subsurface",     "mesh_blend",    "sky",  "transparent", "taa",   "scaling",
        "dof",     "motion_blur",    "auto_exposure", "glow", "tonemap",
    };
    CHECK(stage_names(render::default_pipeline_order()) == literal_default);
    const std::string_view full_default_json =
        R"({"order": ["shadows", "volumetric_fog", "prepass", "ssao", "ray_tracing", "sdfgi", "ssr", "opaque", "subsurface", "mesh_blend", "sky", "transparent", "taa", "scaling", "dof", "motion_blur", "auto_exposure", "glow", "tonemap"]})";
    CHECK(scene3d::validate_pipeline(parse(full_default_json)).empty());
    CHECK(stage_names(scene3d::parse_pipeline(parse(full_default_json)).value().order) ==
          literal_default);

    const std::vector<std::string_view> literal_nondefault{
        "prepass", "shadows", "volumetric_fog", "sdfgi",      "ssao",          "ray_tracing",
        "ssr",     "opaque",  "mesh_blend",     "subsurface", "sky",           "transparent",
        "taa",     "scaling", "motion_blur",    "dof",        "auto_exposure", "glow",
        "tonemap",
    };
    const std::string_view full_nondefault_json =
        R"({"order": ["prepass", "shadows", "volumetric_fog", "sdfgi", "ssao", "ray_tracing", "ssr", "opaque", "mesh_blend", "subsurface", "sky", "transparent", "taa", "scaling", "motion_blur", "dof", "auto_exposure", "glow", "tonemap"]})";
    CHECK(scene3d::validate_pipeline(parse(full_nondefault_json)).empty());
    const auto parsed_nondefault = scene3d::parse_pipeline(parse(full_nondefault_json));
    REQUIRE_MESSAGE(parsed_nondefault.ok(),
                    (parsed_nondefault.ok() ? "" : parsed_nondefault.error().message));
    CHECK(stage_names(parsed_nondefault.value().order) == literal_nondefault);
    CHECK(parsed_nondefault.value().order != render::default_pipeline_order());

    CHECK(first_error(R"({"order": "dof"})").path == "/order");
    CHECK(first_error(R"({"order": [123]})").path == "/order/0");

    const json::ValidationError dup = first_error(R"({"order": ["shadows", "shadows"]})");
    CHECK(dup.path == "/order/1");
    CHECK(contains_text(dup.message, "duplicate"));
    CHECK(contains_text(dup.message, "shadows"));

    std::string full_dup = R"({"order": [)";
    for (std::size_t i = 0; i < render::kPipelineStageCount; ++i) {
        full_dup += "\"" + std::string(render::kPipelineStages.at(i).name) + "\", ";
    }
    full_dup += R"("tonemap"]})";
    const json::ValidationError trailing_dup = first_error(full_dup);
    CHECK(trailing_dup.path == "/order/19");
    CHECK(contains_text(trailing_dup.message, "tonemap"));

    const json::ValidationError unknown = first_error(R"({"order": ["shadows", "bloom"]})");
    CHECK(unknown.path == "/order/1");
    CHECK(contains_text(unknown.message, "unknown"));
    CHECK(contains_text(unknown.message, "bloom"));

    for (const std::string_view pass : {"decals", "fog", "adjustments", "probes"}) {
        const json::ValidationError rejected =
            first_error(R"({"order": ["prepass", ")" + std::string(pass) + R"("]})");
        CHECK(rejected.path == "/order/1");
        CHECK(contains_text(rejected.message, pass));
        CHECK_FALSE(contains_text(rejected.message, "unknown pipeline stage"));
    }
}

TEST_CASE("pipeline order resolves partial reorders with default stability and rejects cycles "
          "through omitted nodes") {
    const auto resolved_names = [](std::string_view text) {
        const auto parsed = scene3d::parse_pipeline(parse(text));
        REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? "" : parsed.error().message));
        return stage_names(parsed.value().order);
    };
    const auto pos = [](const std::vector<std::string_view>& names, std::string_view target) {
        const auto it = std::ranges::find(names, target);
        REQUIRE(it != names.end());
        return static_cast<std::size_t>(it - names.begin());
    };

    const auto blur_before_dof = resolved_names(R"({"order": ["motion_blur", "dof"]})");
    auto expected_blur_before_dof = stage_names(render::default_pipeline_order());
    std::swap(expected_blur_before_dof[pos(expected_blur_before_dof, "dof")],
              expected_blur_before_dof[pos(expected_blur_before_dof, "motion_blur")]);
    CHECK(blur_before_dof == expected_blur_before_dof);

    const auto blend_before_sss = resolved_names(R"({"order": ["mesh_blend", "subsurface"]})");
    auto expected_blend_before_sss = stage_names(render::default_pipeline_order());
    std::swap(expected_blend_before_sss[pos(expected_blend_before_sss, "subsurface")],
              expected_blend_before_sss[pos(expected_blend_before_sss, "mesh_blend")]);
    CHECK(blend_before_sss == expected_blend_before_sss);

    const auto exposure_before_dof = resolved_names(R"({"order": ["auto_exposure", "dof"]})");
    CHECK(pos(exposure_before_dof, "motion_blur") < pos(exposure_before_dof, "auto_exposure"));
    CHECK(pos(exposure_before_dof, "auto_exposure") < pos(exposure_before_dof, "dof"));
    CHECK(pos(exposure_before_dof, "dof") < pos(exposure_before_dof, "glow"));

    const auto sdfgi_before_ssao = resolved_names(R"({"order": ["sdfgi", "ssao"]})");
    CHECK(pos(sdfgi_before_ssao, "ray_tracing") < pos(sdfgi_before_ssao, "sdfgi"));
    CHECK(pos(sdfgi_before_ssao, "sdfgi") < pos(sdfgi_before_ssao, "ssao"));
    CHECK(pos(sdfgi_before_ssao, "ssao") < pos(sdfgi_before_ssao, "ssr"));

    const auto prepass_before_shadows = resolved_names(R"({"order": ["prepass", "shadows"]})");
    CHECK(pos(prepass_before_shadows, "prepass") < pos(prepass_before_shadows, "shadows"));
    CHECK(pos(prepass_before_shadows, "shadows") < pos(prepass_before_shadows, "volumetric_fog"));
    CHECK(pos(prepass_before_shadows, "volumetric_fog") < pos(prepass_before_shadows, "opaque"));

    struct CycleCase {
        const char* json;
        const char* path;
        const char* first;
        const char* second;
        const char* witness;
    };
    const std::array<CycleCase, 20> cycles{{
        {R"({"order": ["opaque", "ssao"]})", "/order/1", "opaque", "ssao", "ssao -> opaque"},
        {R"({"order": ["opaque", "prepass"]})", "/order/1", "opaque", "prepass",
         "prepass -> ssao -> opaque"},
        {R"({"order": ["dof", "transparent"]})", "/order/1", "dof", "transparent",
         "transparent -> scaling -> dof"},
        {R"({"order": ["motion_blur", "taa"]})", "/order/1", "motion_blur", "taa",
         "taa -> scaling -> motion_blur"},
        {R"({"order": ["dof", "scaling"]})", "/order/1", "dof", "scaling", "scaling -> dof"},
        {R"({"order": ["tonemap", "glow"]})", "/order/1", "tonemap", "glow", "glow -> tonemap"},
        {R"({"order": ["glow", "auto_exposure"]})", "/order/1", "glow", "auto_exposure",
         "auto_exposure -> glow"},
        {R"({"order": ["transparent", "subsurface"]})", "/order/1", "transparent", "subsurface",
         "subsurface -> transparent"},
        {R"({"order": ["sky", "subsurface"]})", "/order/1", "sky", "subsurface",
         "subsurface -> sky"},
        {R"({"order": ["sky", "mesh_blend"]})", "/order/1", "sky", "mesh_blend",
         "mesh_blend -> sky"},
        {R"({"order": ["volumetric_fog", "shadows"]})", "/order/1", "volumetric_fog", "shadows",
         "shadows -> volumetric_fog"},
        {R"({"order": ["opaque", "shadows"]})", "/order/1", "opaque", "shadows",
         "shadows -> opaque"},
        {R"({"order": ["sky", "volumetric_fog"]})", "/order/1", "sky", "volumetric_fog",
         "volumetric_fog -> sky"},
        {R"({"order": ["ssr", "ssao"]})", "/order/1", "ssr", "ssao", "ssao -> ssr"},
        {R"({"order": ["ssr", "ray_tracing"]})", "/order/1", "ssr", "ray_tracing",
         "ray_tracing -> ssr"},
        {R"({"order": ["ssr", "sdfgi"]})", "/order/1", "ssr", "sdfgi", "sdfgi -> ssr"},
        {R"({"order": ["ssr", "volumetric_fog"]})", "/order/1", "ssr", "volumetric_fog",
         "volumetric_fog -> ssr"},
        {R"({"order": ["ssr", "shadows"]})", "/order/1", "ssr", "shadows", "shadows -> ssr"},
        {R"({"order": ["ssr", "prepass"]})", "/order/1", "ssr", "prepass", "prepass -> ssr"},
        {R"({"order": ["sky", "shadows"]})", "/order/1", "sky", "shadows",
         "shadows -> volumetric_fog -> sky"},
    }};
    for (const CycleCase& cycle : cycles) {
        const std::string_view json_text = cycle.json;
        CAPTURE(json_text);
        const auto errors = scene3d::validate_pipeline(parse(cycle.json));
        REQUIRE(errors.size() == 1);
        CHECK(errors.front().path == cycle.path);
        CHECK(contains_text(errors.front().message, cycle.first));
        CHECK(contains_text(errors.front().message, cycle.second));
        CHECK(contains_text(errors.front().message, cycle.witness));
        const auto parsed = scene3d::parse_pipeline(parse(cycle.json));
        REQUIRE_FALSE(parsed.ok());
        CHECK(parsed.error().message.starts_with(std::string(cycle.path) + ": "));
    }

    const auto transitive =
        scene3d::validate_pipeline(parse(R"({"order": ["glow", "motion_blur", "auto_exposure"]})"));
    REQUIRE(transitive.size() == 1);
    CHECK(transitive.front().path == "/order/2");
    CHECK(contains_text(transitive.front().message, "motion_blur"));
    CHECK(contains_text(transitive.front().message, "auto_exposure"));
    CHECK(contains_text(transitive.front().message, "auto_exposure -> glow -> [requested] "
                                                    "motion_blur"));

    const auto multi =
        scene3d::validate_pipeline(parse(R"({"order": ["opaque", "ssao", "ssao"]})"));
    REQUIRE(multi.size() == 2);
    CHECK(multi[0].path == "/order/1");
    CHECK(multi[1].path == "/order/2");

    const auto double_cycle =
        scene3d::validate_pipeline(parse(R"({"order": ["opaque", "ssao", "prepass"]})"));
    REQUIRE(double_cycle.size() == 2);
    CHECK(double_cycle[0].path == "/order/1");
    CHECK(contains_text(double_cycle[0].message, "ssao -> opaque"));
    CHECK(double_cycle[1].path == "/order/2");
    CHECK(contains_text(double_cycle[1].message, "prepass -> ssao -> opaque"));
}

TEST_CASE("pipeline order keeps disabled passes in validation and never turns them on") {
    const json::Value valid_doc = parse(R"({
        "passes": {"dof": false, "motion_blur": false, "scaling": false,
                   "subsurface": false, "mesh_blend": false, "ssao": false},
        "order": ["mesh_blend", "subsurface", "motion_blur", "dof"]
    })");
    const auto parsed = scene3d::parse_pipeline(valid_doc);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? "" : parsed.error().message));
    CHECK(parsed.value().order.position(render::PipelineStage::MeshBlend) <
          parsed.value().order.position(render::PipelineStage::Subsurface));
    CHECK(parsed.value().order.position(render::PipelineStage::MotionBlur) <
          parsed.value().order.position(render::PipelineStage::Dof));

    render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
    scene.post.dof_far = true;
    scene.post.motion_blur = 0.5F;
    scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F};
    scene.subsurface.quality = render::SubsurfaceQuality::Medium;
    scene.mesh_blend.quality = render::MeshBlendQuality::Medium;
    scene.ssao.enabled = true;
    scene3d::apply_pipeline_passes(parsed.value().passes, scene);
    CHECK_FALSE(scene.post.dof_far);
    CHECK(scene.post.motion_blur == 0.0F);
    CHECK_FALSE(scene.fsr2.has_value());
    CHECK(scene.subsurface.quality == render::SubsurfaceQuality::Disabled);
    CHECK(scene.mesh_blend.quality == render::MeshBlendQuality::Disabled);
    CHECK_FALSE(scene.ssao.enabled);

    const auto disabled_cycle = scene3d::validate_pipeline(parse(R"({
        "passes": {"scaling": false, "dof": false, "ssao": false},
        "order": ["dof", "scaling"]
    })"));
    REQUIRE(disabled_cycle.size() == 1);
    CHECK(disabled_cycle.front().path == "/order/1");
    CHECK(contains_text(disabled_cycle.front().message, "scaling -> dof"));

    struct DisabledCycleCase {
        const char* json;
        const char* path;
        const char* witness;
    };
    const std::array<DisabledCycleCase, 8> disabled_ssr_cycles{{
        {R"({"passes": {"ssr": false, "ssao": false}, "order": ["ssr", "ssao"]})", "/order/1",
         "ssao -> ssr"},
        {R"({"passes": {"ssr": false, "ray_tracing": false}, "order": ["ssr", "ray_tracing"]})",
         "/order/1", "ray_tracing -> ssr"},
        {R"({"passes": {"ssr": false, "sdfgi": false}, "order": ["ssr", "sdfgi"]})", "/order/1",
         "sdfgi -> ssr"},
        {R"({"passes": {"ssr": false, "volumetric_fog": false}, "order": ["ssr", "volumetric_fog"]})",
         "/order/1", "volumetric_fog -> ssr"},
        {R"({"passes": {"ssr": false, "shadows": false}, "order": ["ssr", "shadows"]})", "/order/1",
         "shadows -> ssr"},
        {R"({"passes": {"ssr": false}, "order": ["ssr", "prepass"]})", "/order/1",
         "prepass -> ssr"},
        {R"({"passes": {"sky": false, "volumetric_fog": false, "shadows": false}, "order": ["sky", "shadows"]})",
         "/order/1", "shadows -> volumetric_fog -> sky"},
        {R"({"passes": {"volumetric_fog": false, "subsurface": false, "shadows": false}, "order": ["volumetric_fog", "subsurface", "shadows"]})",
         "/order/2", "shadows -> volumetric_fog -> [requested] subsurface"},
    }};
    for (const DisabledCycleCase& cycle : disabled_ssr_cycles) {
        const std::string_view json_text = cycle.json;
        CAPTURE(json_text);
        const auto errors = scene3d::validate_pipeline(parse(cycle.json));
        REQUIRE(errors.size() == 1);
        CHECK(errors.front().path == cycle.path);
        CHECK(contains_text(errors.front().message, cycle.witness));
    }
}

TEST_CASE("pipeline order propagates through scene3d with hot reload and camera over environment "
          "precedence") {
    OrderScene scene;
    scene.write("env.pipeline.json", R"({"order": ["mesh_blend", "subsurface"]})");
    scene.write("cam.pipeline.json", R"({"order": ["motion_blur", "dof"]})");
    const entt::entity camera =
        scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    const entt::entity environment =
        scene.create("environment", R"({"Environment3D": {"background_mode": "color",
                                             "background_color": [0.3, 0.3, 0.3, 1]}})");
    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr);
    const auto prepare = [&] {
        auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
        REQUIRE(frame.has_value());
        return std::move(*frame);
    };

    CHECK(prepare().scene.pipeline_order == render::default_pipeline_order());
    CHECK(renderer.problems().empty());

    auto& env = scene.world.ecs().get<world::Environment3D>(environment);
    env.compositor = "env.pipeline.json";
    const scene3d::Frame3D env_frame = prepare();
    CHECK(env_frame.scene.pipeline_order.position(render::PipelineStage::MeshBlend) <
          env_frame.scene.pipeline_order.position(render::PipelineStage::Subsurface));
    CHECK(env_frame.scene.pipeline_order.position(render::PipelineStage::Dof) <
          env_frame.scene.pipeline_order.position(render::PipelineStage::MotionBlur));

    auto& lens = scene.world.ecs().get<world::Camera3D>(camera);
    lens.compositor = "cam.pipeline.json";
    const scene3d::Frame3D cam_frame = prepare();
    CHECK(cam_frame.scene.pipeline_order.position(render::PipelineStage::MotionBlur) <
          cam_frame.scene.pipeline_order.position(render::PipelineStage::Dof));
    CHECK(cam_frame.scene.pipeline_order.position(render::PipelineStage::Subsurface) <
          cam_frame.scene.pipeline_order.position(render::PipelineStage::MeshBlend));

    scene.write("cam.pipeline.json", R"({"order": ["auto_exposure", "dof"]})");
    REQUIRE_FALSE(scene.assets.poll().empty());
    const scene3d::Frame3D reloaded = prepare();
    CHECK(reloaded.scene.pipeline_order.position(render::PipelineStage::AutoExposure) <
          reloaded.scene.pipeline_order.position(render::PipelineStage::Dof));
    CHECK(reloaded.scene.pipeline_order.position(render::PipelineStage::MotionBlur) <
          reloaded.scene.pipeline_order.position(render::PipelineStage::AutoExposure));
    CHECK(renderer.problems().empty());

    scene.write("cam.pipeline.json", R"({"order": ["opaque", "ssao"]})");
    REQUIRE_FALSE(scene.assets.poll().empty());
    const scene3d::Frame3D broken = prepare();
    CHECK(broken.scene.pipeline_order == render::default_pipeline_order());
    REQUIRE(renderer.problems().size() == 1);
    CHECK(renderer.problems().front().path == "/components/Camera3D/compositor");
    CHECK(contains_text(renderer.problems().front().message, "/order/1"));

    const scene3d::Frame3D still_broken = prepare();
    CHECK(still_broken.scene.pipeline_order == render::default_pipeline_order());
    REQUIRE(renderer.problems().size() == 1);
    CHECK(renderer.problems().front().path == "/components/Camera3D/compositor");
    CHECK(contains_text(renderer.problems().front().message, "/order/1"));

    scene.write("cam.pipeline.json", R"({"order": ["sdfgi", "ssao"]})");
    REQUIRE_FALSE(scene.assets.poll().empty());
    const scene3d::Frame3D fixed = prepare();
    CHECK(fixed.scene.pipeline_order.position(render::PipelineStage::Sdfgi) <
          fixed.scene.pipeline_order.position(render::PipelineStage::Ssao));
    CHECK(renderer.problems().empty());

    std::map<std::string, std::string, std::less<>> other_files{
        {"cam.pipeline.json", R"({"order": ["motion_blur", "dof"]})"},
    };
    asset::Assets other_assets{{
        .read = [&](std::string_view path) -> slash::Result<std::string> {
            const auto it = other_files.find(path);
            if (it == other_files.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no such file");
            }
            return it->second;
        },
        .stamp = [&](std::string_view path) -> std::optional<asset::FileStamp> {
            const auto it = other_files.find(path);
            if (it == other_files.end()) {
                return std::nullopt;
            }
            return asset::FileStamp{.modified = 1, .size = it->second.size()};
        },
    }};
    asset::attach(scene.world.ecs(), other_assets);
    const scene3d::Frame3D other_frame = prepare();
    CHECK(other_frame.scene.pipeline_order.position(render::PipelineStage::MotionBlur) <
          other_frame.scene.pipeline_order.position(render::PipelineStage::Dof));
    CHECK(other_frame.scene.pipeline_order.position(render::PipelineStage::Ssao) <
          other_frame.scene.pipeline_order.position(render::PipelineStage::Sdfgi));
    CHECK(renderer.problems().empty());

    std::map<std::string, std::string, std::less<>> third_files{
        {"cam.pipeline.json", R"({"order": ["mesh_blend", "subsurface"]})"},
    };
    asset::Assets third_assets{{
        .read = [&](std::string_view path) -> slash::Result<std::string> {
            const auto it = third_files.find(path);
            if (it == third_files.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no such file");
            }
            return it->second;
        },
        .stamp = [&](std::string_view path) -> std::optional<asset::FileStamp> {
            const auto it = third_files.find(path);
            if (it == third_files.end()) {
                return std::nullopt;
            }
            return asset::FileStamp{.modified = 1, .size = it->second.size()};
        },
    }};
    asset::attach(scene.world.ecs(), third_assets);
    const scene3d::Frame3D third_frame = prepare();
    CHECK(third_frame.scene.pipeline_order.position(render::PipelineStage::MeshBlend) <
          third_frame.scene.pipeline_order.position(render::PipelineStage::Subsurface));
    CHECK(third_frame.scene.pipeline_order.position(render::PipelineStage::Dof) <
          third_frame.scene.pipeline_order.position(render::PipelineStage::MotionBlur));
    CHECK(renderer.problems().empty());

    asset::attach(scene.world.ecs(), scene.assets);
    lens.compositor.clear();
    const scene3d::Frame3D back_to_env = prepare();
    CHECK(back_to_env.scene.pipeline_order.position(render::PipelineStage::MeshBlend) <
          back_to_env.scene.pipeline_order.position(render::PipelineStage::Subsurface));

    world::World reader_world(scene.components);
    reader_world.set_file_reader([&](std::string_view path) -> slash::Result<std::string> {
        const auto it = scene.files.find(path);
        if (it == scene.files.end()) {
            return slash::make_error(slash::ErrorCode::NotFound, "no such file");
        }
        return it->second;
    });
    const entt::entity reader_cam = reader_world.create("camera").value();
    auto& reader_transform = reader_world.ecs().emplace<world::Transform3D>(reader_cam);
    reader_transform.position = {0, 0, 3};
    reader_world.ecs().emplace<world::Camera3D>(reader_cam);
    const entt::entity reader_env = reader_world.create("environment").value();
    auto& reader_environment = reader_world.ecs().emplace<world::Environment3D>(reader_env);
    reader_environment.compositor = "env.pipeline.json";
    scene3d::Renderer reader_renderer(*device, nullptr);
    const auto reader_frame = reader_renderer.prepare(reader_world, 64.0F, 64.0F, 1.0, {});
    REQUIRE(reader_frame.has_value());
    CHECK(reader_frame->scene.pipeline_order.position(render::PipelineStage::MeshBlend) <
          reader_frame->scene.pipeline_order.position(render::PipelineStage::Subsurface));
}

TEST_CASE("a pipeline file turns passes off over the environment's") {
    render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
    scene.ssao.enabled = true;
    scene.ssr.enabled = true;
    scene.post.glow = true;
    scene.fog.enabled = true;
    scene.use_taa = true;
    scene3d::apply_pipeline_passes({{"ssao", false}, {"glow", true}, {"taa", false}}, scene);
    CHECK_FALSE(scene.ssao.enabled);
    CHECK(scene.ssr.enabled);
    CHECK(scene.post.glow);
    CHECK(scene.fog.enabled);
    CHECK_FALSE(scene.use_taa);
}

namespace {

struct Scene {
    std::map<std::string, std::string, std::less<>> files;
    asset::Assets assets{source()};
    world::ComponentRegistry components;
    world::World world{components};

    Scene() {
        world::register_builtin_components(components);
        canvas::install(world, assets);
        world.set_file_reader([this](std::string_view path) -> slash::Result<std::string> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return slash::make_error(slash::ErrorCode::NotFound, "no such file");
            }
            return it->second;
        });
    }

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

}

TEST_CASE("a Environment3D's or a Camera3D's compositor draws its pipeline file's effects") {
    Scene scene;
    scene.files["shaders/grade.hlsl"] = "void fragment() {\n    COLOR.rgb *= tint.rgb;\n}\n";
    scene.files["fx/grade.material.json"] = R"({"format": 1, "params": {
        "tint": {"type": "color", "value": [1, 1, 1]}},
        "shader": "shaders/grade.hlsl", "shader_type": "compositor"})";
    scene.files["fx/flat.material.json"] = R"({"format": 1, "color": [1, 0, 0, 1]})";
    scene.files["look.pipeline.json"] = R"({"effects": [
        {"name": "grade", "material": "fx/grade.material.json",
         "material_params": {"tint": [0.2, 1, 0.2]}}]})";
    scene.files["night.pipeline.json"] = R"({"effects": [
        {"name": "grade", "material": "fx/grade.material.json", "code": "night"}]})";
    const entt::entity camera =
        scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    scene.create("sun", R"({"Transform3D": {"rotation": [-0.6, 0.3, 0]},
                            "SunLight3D": {}})");
    scene.create("box", R"({"Transform3D": {}, "Model3D": {}, "BoxGeometry": {}})");
    const entt::entity environment =
        scene.create("environment", R"({"Environment3D": {"background_mode": "color",
                           "background_color": [0.6, 0.6, 0.6, 1]}})");
    const auto center = [&] {
        auto captured = canvas::capture(scene.world, scene.assets, {.scale = 0.125F});
        REQUIRE_MESSAGE(captured.ok(), (captured.ok() ? "" : captured.error().message));
        return pixel(captured.value().image, captured.value().image.width / 2,
                     captured.value().image.height / 2);
    };
    const std::array<int, 3> plain = center();
    CHECK(plain[0] == plain[1]);
    auto& env = scene.world.ecs().get<world::Environment3D>(environment);
    env.compositor = "look.pipeline.json";
    const std::array<int, 3> graded = center();
    CHECK(graded[1] > graded[0] + 40);
    scene3d::add_compositor_code("night", [](const world::World&, scene3d::PipelineEffect& effect) {
        effect.material_params["tint"] = json::Value(json::Array{0.2, 0.2, 1.0});
    });
    auto& lens = scene.world.ecs().get<world::Camera3D>(camera);
    lens.compositor = "night.pipeline.json";
    const std::array<int, 3> night = center();
    CHECK(night[2] > night[1] + 40);
    scene3d::add_compositor_code("night", {});
    CHECK(center() == plain);

    scene.files["bad.pipeline.json"] = R"({"effects": [
        {"name": "flat", "material": "fx/flat.material.json"}]})";
    lens.compositor = "bad.pipeline.json";
    auto captured = canvas::capture(scene.world, scene.assets, {.scale = 0.125F});
    REQUIRE(captured.ok());
    CHECK(pixel(captured.value().image, captured.value().image.width / 2,
                captured.value().image.height / 2) == plain);
}

namespace {

class PreviousDevice final : public render::RenderDevice {
public:
    using Id = render::TextureId;

    std::size_t draws = 0;
    std::size_t moved = 0;
    bool saw_path_trace = false;
    bool saw_fsr2 = false;
    bool saw_frame_generation = false;
    bool saw_taa = false;
    bool saw_motion_blur = false;

    [[nodiscard]] render::Backend backend() const override { return inner_->backend(); }
    [[nodiscard]] bool supports(render::TextureFormat format) const override {
        return inner_->supports(format);
    }
    slash::Result<Id> create_texture(const render::TextureDesc& desc,
                                     std::span<const std::uint8_t> texels) override {
        return inner_->create_texture(desc, texels);
    }
    slash::Result<void> update_texture(Id texture, std::span<const std::uint8_t> texels) override {
        return inner_->update_texture(texture, texels);
    }
    slash::Result<void> update_texture_region(Id texture, std::uint32_t x, std::uint32_t y,
                                              std::uint32_t width, std::uint32_t height,
                                              std::span<const std::uint8_t> texels) override {
        return inner_->update_texture_region(texture, x, y, width, height, texels);
    }
    void destroy_texture(Id texture) override { inner_->destroy_texture(texture); }
    slash::Result<render::ShaderId> create_shader(const render::CompiledShader& shader) override {
        return inner_->create_shader(shader);
    }
    void destroy_shader(render::ShaderId shader) override { inner_->destroy_shader(shader); }
    slash::Result<render::ParticlesId> create_particles(std::uint32_t amount,
                                                        std::uint32_t trail) override {
        return inner_->create_particles(amount, trail);
    }
    void destroy_particles(render::ParticlesId particles) override {
        inner_->destroy_particles(particles);
    }
    slash::Result<void>
    process_particle_chain(std::span<const render::ParticleRun> chain) override {
        return inner_->process_particle_chain(chain);
    }
    slash::Result<void> draw_particles(render::ParticlesId particles, Id texture,
                                       const render::ParticleDraw& look,
                                       const render::Material& material) override {
        return inner_->draw_particles(particles, texture, look, material);
    }
    slash::Result<std::vector<render::Particle>>
    read_particles(render::ParticlesId particles) override {
        return inner_->read_particles(particles);
    }
    slash::Result<render::MeshId> create_mesh(std::span<const render::Vertex3D> vertices,
                                              std::span<const std::uint32_t> indices,
                                              std::span<const std::span<const std::uint32_t>> lods,
                                              std::span<const float> lod_distances) override {
        return inner_->create_mesh(vertices, indices, lods, lod_distances);
    }
    slash::Result<void> update_mesh(render::MeshId mesh,
                                    std::span<const render::Vertex3D> vertices) override {
        return inner_->update_mesh(mesh, vertices);
    }
    slash::Result<void> update_mesh_indices(render::MeshId mesh,
                                            std::span<const std::uint32_t> indices) override {
        return inner_->update_mesh_indices(mesh, indices);
    }
    void destroy_mesh(render::MeshId mesh) override { inner_->destroy_mesh(mesh); }
    slash::Result<bool> begin_frame(const render::Frame& frame) override {
        if (frame.scene.has_value()) {
            saw_path_trace = saw_path_trace || frame.scene->path_trace.has_value();
            saw_fsr2 = saw_fsr2 || frame.scene->fsr2.has_value();
            saw_frame_generation = saw_frame_generation || frame.scene->frame_generation;
            saw_taa = saw_taa || frame.scene->use_taa;
            saw_motion_blur = saw_motion_blur || frame.scene->post.motion_blur > 0.0F;
        }
        return inner_->begin_frame(frame);
    }
    slash::Result<void> draw(Id texture, std::span<const render::Vertex2D> vertices,
                             const render::Material& material) override {
        return inner_->draw(texture, vertices, material);
    }
    slash::Result<void> draw_mesh(render::MeshId mesh, const render::Mat4& transform,
                                  const render::Material3D& material, std::uint32_t layers,
                                  render::ShadowCasting shadows,
                                  const std::optional<render::Mat4>& previous, std::uint32_t lod,
                                  float lod_bias) override {
        ++draws;
        moved += previous.has_value() ? 1U : 0U;
        return inner_->draw_mesh(mesh, transform, material, layers, shadows, previous, lod,
                                 lod_bias);
    }
    slash::Result<void> end_frame() override { return inner_->end_frame(); }
    slash::Result<render::Image> read_texture(Id texture) override {
        return inner_->read_texture(texture);
    }
    render::VsyncMode set_vsync(render::VsyncMode mode) override { return inner_->set_vsync(mode); }
    [[nodiscard]] render::VsyncMode vsync() const override { return inner_->vsync(); }
    [[nodiscard]] render::Stats stats() const override { return inner_->stats(); }
    [[nodiscard]] bool generates_frames() const override { return inner_->generates_frames(); }
    [[nodiscard]] slash::Result<void> generate_frame(Id target, Id into) override {
        return inner_->generate_frame(target, into);
    }
    [[nodiscard]] slash::Result<void> generate_frames(Id target, std::span<const Id> into,
                                                      std::string_view generator) override {
        return inner_->generate_frames(target, into, generator);
    }

private:
    std::unique_ptr<render::RenderDevice> inner_ = render::create_software_device();
};

}

TEST_CASE("a pipeline file's passes are off before the renderer gathers what they use") {
    Scene scene;
    scene.files["off.pipeline.json"] =
        R"({"passes": {"decals": false, "volumetric_fog": false, "taa": false}})";
    scene.files["on.pipeline.json"] = R"({"passes": {"decals": true}})";
    const entt::entity camera =
        scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    scene.create("sun", R"({"Transform3D": {"rotation": [-0.6, 0.3, 0]}, "SunLight3D": {}})");
    const entt::entity box =
        scene.create("box", R"({"Transform3D": {}, "Model3D": {}, "BoxGeometry": {}})");
    scene.create("env", R"({"Environment3D": {"volumetric_fog_enabled": true}})");
    scene.create("decal", R"({"Transform3D": {"position": [0, 0, 0]}, "Decal": {}})");
    scene.create("fog", R"({"Transform3D": {}, "FogVolume": {}})");
    auto& lens = scene.world.ecs().get<world::Camera3D>(camera);

    const auto device = render::create_null_device();
    scene3d::Renderer renderer(*device, nullptr);
    const auto gathered = [&] {
        auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
        REQUIRE(frame.has_value());
        return std::pair{frame->scene.decals.decals.size(),
                         frame->scene.volumetric_fog.volumes.size()};
    };
    CHECK(gathered() == std::pair<std::size_t, std::size_t>{1, 1});
    lens.compositor = "on.pipeline.json";
    CHECK(gathered() == std::pair<std::size_t, std::size_t>{1, 1});
    lens.compositor = "off.pipeline.json";
    CHECK(gathered() == std::pair<std::size_t, std::size_t>{0, 0});

    const auto draw_twice = [&](PreviousDevice& recorder) {
        canvas::Settings settings = canvas::settings(scene.world);
        settings.use_taa = true;
        canvas::set_settings(scene.world, settings);
        canvas::CanvasRenderer canvas_renderer(recorder, scene.assets);
        for (const float x : {0.0F, 0.5F}) {
            scene.world.ecs().get<world::Transform3D>(box).position = {x, 0.0F, 0.0F};
            auto target =
                recorder.create_texture({.width = 32, .height = 32, .render_target = true}, {});
            REQUIRE(target.ok());
            canvas::CanvasOptions options;
            options.target = target.value();
            options.width = 32.0F;
            options.height = 32.0F;
            options.pixel_width = 32;
            options.pixel_height = 32;
            options.interpolation = 1.0;
            REQUIRE(canvas_renderer.draw(scene.world, options).ok());
            recorder.destroy_texture(target.value());
        }
    };
    PreviousDevice off;
    draw_twice(off);
    CHECK(off.draws > 0);
    CHECK_FALSE(off.saw_taa);
    CHECK_FALSE(off.saw_motion_blur);
    CHECK(off.moved > 0);
    lens.compositor = "";
    PreviousDevice on;
    draw_twice(on);
    CHECK(on.saw_taa);
    CHECK(on.moved > 0);
    scene.world.ecs().emplace<world::CameraLens>(camera).motion_blur = 0.5F;
    lens.compositor = "off.pipeline.json";
    PreviousDevice blurred;
    draw_twice(blurred);
    CHECK_FALSE(blurred.saw_taa);
    CHECK(blurred.saw_motion_blur);
    CHECK(blurred.moved > 0);
}

TEST_CASE("a pipeline file that turns decals, fog volumes and TAA off draws as a world without "
          "them, its effects still reading the frame's time") {
    const std::string passes_off = R"("passes": {"decals": false, "volumetric_fog": false,
                                                 "taa": false})";
    const std::string effect = R"("effects": [{"name": "t", "material": "fx/time.material.json"}])";
    struct Look {
        bool extras;
        const char* pipeline;
        double time;
        std::size_t frames = 3;
    };
    const auto look = [&](const Look& how) {
        Scene scene;
        scene.files["shaders/time.hlsl"] =
            "void fragment() {\n    COLOR.rgb += float3(TIME * 0.2, 0.0, 0.0);\n}\n";
        scene.files["fx/time.material.json"] = R"({"format": 1, "shader": "shaders/time.hlsl",
                                                   "shader_type": "compositor"})";
        scene.files["off.pipeline.json"] = "{" + passes_off + ", " + effect + "}";
        scene.files["effects.pipeline.json"] = "{" + effect + "}";
        scene.files["decal.texture.json"] = R"({"format": 1, "type": "gradient_1d", "width": 4})";
        scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
        scene.create("sun", R"({"Transform3D": {"rotation": [-0.6, 0.3, 0]}, "SunLight3D": {}})");
        const entt::entity box =
            scene.create("box", R"({"Transform3D": {}, "Model3D": {}, "BoxGeometry": {}})");
        scene.create("env", std::string(R"({"Environment3D": {"background_mode": "color",
                           "background_color": [0.3, 0.3, 0.3, 1], "volumetric_fog_enabled": )") +
                                (how.extras ? "true" : "false") + "}}");
        if (how.extras) {
            scene.create("decal", R"({"Transform3D": {"rotation": [1.5708, 0, 0]},
                "Decal": {"size": [4, 4, 4], "texture_albedo": "decal.texture.json",
                          "tint": [1, 0, 0, 1], "emission_energy": 4,
                          "texture_emission": "decal.texture.json"}})");
            scene.create("fog", R"({"Transform3D": {}, "FogVolume": {"size": [6, 6, 6]},
                                   "FogVolumeLook": {"density": 4}})");
        }
        scene.world.ecs().get<world::Camera3D>(scene.world.find("camera")).compositor =
            how.pipeline;
        canvas::Settings settings = canvas::settings(scene.world);
        settings.use_taa = how.extras;
        canvas::set_settings(scene.world, settings);
        std::vector<std::uint8_t> last;
        for (std::size_t frame = 0; frame < how.frames; ++frame) {
            const float x = 0.2F * static_cast<float>(frame);
            scene.world.ecs().get<world::Transform3D>(box).position = {x, 0.0F, 0.0F};
            auto captured =
                canvas::capture(scene.world, scene.assets, {.scale = 0.125F, .time = how.time});
            REQUIRE_MESSAGE(captured.ok(), (captured.ok() ? "" : captured.error().message));
            last = std::move(captured).value().image.pixels;
        }
        return last;
    };
    const auto plain = look({.extras = false, .pipeline = "effects.pipeline.json", .time = 2.0});
    CHECK(look({.extras = true, .pipeline = "effects.pipeline.json", .time = 2.0}) != plain);
    CHECK(look({.extras = true, .pipeline = "off.pipeline.json", .time = 2.0}) == plain);
    CHECK(look({.extras = false, .pipeline = "effects.pipeline.json", .time = 0.0}) != plain);
    CHECK(look({.extras = false, .pipeline = "effects.pipeline.json", .time = 2.0, .frames = 1}) !=
          look({.extras = false, .pipeline = "effects.pipeline.json", .time = 0.0, .frames = 1}));
}

TEST_CASE("pipeline schema accepts all 19 passes and turns the six new ones off") {
    REQUIRE(scene3d::kPipelinePasses.size() == 19);
    std::string passes = "{";
    for (std::size_t i = 0; i < scene3d::kPipelinePasses.size(); ++i) {
        if (i > 0) {
            passes += ", ";
        }
        passes += "\"" + std::string(scene3d::kPipelinePasses.at(i)) + "\": false";
    }
    passes += "}";
    const json::Value doc = parse(R"({"passes": )" + passes + "}");
    CHECK(scene3d::validate_pipeline(doc).empty());
    auto parsed = scene3d::parse_pipeline(doc);
    REQUIRE(parsed.ok());
    CHECK(parsed.value().passes.size() == 19);
    for (const std::string_view name :
         {"shadows", "sky", "probes", "ray_tracing", "motion_blur", "scaling"}) {
        CHECK(scene3d::pipeline_pass_off(parsed.value().passes, name));
    }

    render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
    scene.lights[0].shadow = true;
    scene.sky.kind = render::SkyKind::Color;
    scene.sky.color = {0.1F, 0.8F, 0.2F};
    scene.reflections.atlas = static_cast<render::TextureId>(1);
    scene.reflections.probes.resize(1);
    scene.ray_tracing.shadows = true;
    scene.ray_tracing.reflections = true;
    scene.path_trace = render::PathTrace3D{.samples = 4, .bounces = 2};
    scene.post.motion_blur = 0.75F;
    scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .sharpness = 0.2F};
    scene.frame_generation = true;
    scene.frame_generator = "fsr3";
    scene3d::apply_pipeline_passes(parsed.value().passes, scene);
    CHECK_FALSE(scene.lights[0].shadow);
    CHECK(scene.sky.kind == render::SkyKind::None);
    CHECK(scene.reflections.probes.empty());
    CHECK(scene.reflections.atlas == render::TextureId::None);
    CHECK(scene.ray_tracing == render::RayTracing3D{});
    CHECK_FALSE(scene.path_trace.has_value());
    CHECK(scene.post.motion_blur == 0.0F);
    CHECK_FALSE(scene.fsr2.has_value());
    CHECK_FALSE(scene.frame_generation);
    CHECK(scene.frame_generator.empty());
}

TEST_CASE("post_opaque sees the cleared background before the sky while post_sky sees the sky") {
    const render::ShaderSource sample_bg{.path = "shaders/sample_bg.hlsl",
                                         .code = R"(void fragment() {
    COLOR.rgb = screen_texture(float2(0.03, 0.03)).rgb;
}
)",
                                         .type = render::ShaderType::Compositor,
                                         .params = {}};
    const auto sky_scene = [&] {
        render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
        scene.sky.kind = render::SkyKind::Color;
        scene.sky.color = {0.0F, 1.0F, 0.0F};
        scene.post.tonemapper = render::Tonemapper::Linear;
        return scene;
    };
    const auto run_on = [&](render::RenderDevice& device) {
        auto shader = device.create_shader(compiled(sample_bg));
        REQUIRE_MESSAGE(shader.ok(), (shader.ok() ? "" : shader.error().message));
        render::Scene3D before = sky_scene();
        before.effects = {{.shader = shader.value(), .callback = EffectCallback::PostOpaque}};
        render::Scene3D after = sky_scene();
        after.effects = {{.shader = shader.value(), .callback = EffectCallback::PostSky}};
        render::Scene3D plain = sky_scene();
        const render::Image plain_img = draw(device, plain);
        const render::Image before_img = draw(device, before);
        const render::Image after_img = draw(device, after);
        device.destroy_shader(shader.value());
        return std::array{plain_img, before_img, after_img};
    };

    const auto software = render::create_software_device();
    const auto sw = run_on(*software);
    CHECK(pixel(sw[1], 2, 2) == pixel(sw[0], 2, 2));
    CHECK(pixel(sw[2], 2, 2) == pixel(sw[0], 2, 2));
    CHECK(pixel(sw[1], 30, 28)[2] > pixel(sw[1], 30, 28)[1] + 20);
    CHECK(pixel(sw[2], 30, 28)[1] > pixel(sw[2], 30, 28)[2] + 150);

    for (auto& device : slash::test::hardware_devices()) {
        if (device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(render::backend_name(device->backend()));
        const auto hw = run_on(*device);
        CHECK(differences(hw[0], sw[0]).first <= 12);
        CHECK(differences(hw[1], sw[1]).first <= 12);
        CHECK(differences(hw[2], sw[2]).first <= 12);
    }
}

TEST_CASE("shadows and sky pipeline passes match unshadowed and no-sky frames") {
    const auto render_shadow = [](render::RenderDevice& device, bool shadows_on,
                                  const std::map<std::string, bool>& passes) {
        auto target = device.create_texture({.width = 64, .height = 64, .render_target = true});
        auto floor_mesh = device.create_mesh(
            quad({0.0F, -0.5F, 0.0F}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}, 6.0F), {});
        auto box_mesh = device.create_mesh(cube(), {});
        REQUIRE(target.ok());
        REQUIRE(floor_mesh.ok());
        REQUIRE(box_mesh.ok());
        render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
        scene.camera = render::look_at({0.0F, 3.0F, 4.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.lights[0].shadow = shadows_on;
        scene.lights[0].direction = {-0.5F, -1.0F, -0.3F};
        scene.sky.kind = render::SkyKind::Color;
        scene.sky.color = {0.1F, 0.7F, 0.9F};
        scene.post.tonemapper = render::Tonemapper::Linear;
        scene3d::apply_pipeline_passes(passes, scene);
        render::Material3D floor_mat;
        floor_mat.albedo = {0.8F, 0.8F, 0.8F, 1.0F};
        render::Material3D box_mat;
        box_mat.albedo = {0.9F, 0.3F, 0.2F, 1.0F};
        REQUIRE(
            device
                .begin_frame(
                    {.target = target.value(), .clear = {0.1F, 0.1F, 0.1F, 1.0F}, .scene = scene})
                .ok());
        CHECK(device.draw_mesh(floor_mesh.value(), placed(0, 0, 0, 0), floor_mat).ok());
        CHECK(device.draw_mesh(box_mesh.value(), placed(0, 0, 0.2F, 0), box_mat).ok());
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_mesh(floor_mesh.value());
        device.destroy_mesh(box_mesh.value());
        device.destroy_texture(target.value());
        return image.value();
    };

    const auto software = render::create_software_device();
    const render::Image sw_lit = render_shadow(*software, true, {});
    const render::Image sw_no_shadow_ref = render_shadow(*software, false, {});
    const render::Image sw_no_shadow = render_shadow(*software, true, {{"shadows", false}});
    CHECK(differences(sw_lit, sw_no_shadow_ref).first > 20);
    CHECK(differences(sw_no_shadow, sw_no_shadow_ref).first == 0);

    const render::Image sw_no_sky = render_shadow(*software, true, {{"sky", false}});
    CHECK(differences(sw_no_sky, sw_lit).first > 200);
    CHECK(pixel(sw_no_sky, 2, 2)[2] < pixel(sw_lit, 2, 2)[2] - 80);

    for (auto& device : slash::test::hardware_devices()) {
        if (device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(render::backend_name(device->backend()));
        const render::Image hw_no_shadow = render_shadow(*device, true, {{"shadows", false}});
        const render::Image hw_no_sky = render_shadow(*device, true, {{"sky", false}});
        CHECK(differences(hw_no_shadow, sw_no_shadow).first <= 12);
        CHECK(differences(hw_no_sky, sw_no_sky).first <= 12);
    }
}

TEST_CASE("prepare and CanvasRenderer skip shadows, sky, probes, ray_tracing, motion_blur and "
          "scaling when turned off") {
    Scene scene;
    scene.files["all_off.pipeline.json"] = R"({"passes": {
        "shadows": false,
        "sky": false,
        "probes": false,
        "ray_tracing": false,
        "motion_blur": false,
        "scaling": false
    }})";
    const entt::entity camera =
        scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    scene.world.ecs().emplace<world::CameraLens>(camera).motion_blur = 0.6F;
    scene.create("sun",
                 R"({"Transform3D": {"rotation": [-0.6, 0.3, 0]},
                     "SunLight3D": {"shadow_enabled": true}})");
    const entt::entity box =
        scene.create("box", R"({"Transform3D": {}, "Model3D": {}, "BoxGeometry": {}})");
    scene.create("env", R"({"Environment3D": {"background_mode": "sky"}})");
    scene.create("probe", R"({"Transform3D": {}, "ReflectionProbe": {}})");
    auto& lens = scene.world.ecs().get<world::Camera3D>(camera);

    const auto null_device = render::create_null_device();
    scene3d::Renderer renderer(*null_device, nullptr);
    render::RayTracing3D rt;
    rt.shadows = true;
    rt.reflections = true;
    const render::Fsr2Scaling fsr{.scale = 0.5F, .sharpness = 0.2F};
    const auto prepare_now = [&] {
        return renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, {}, {}, {},
                                render::RenderMethod::ForwardPlus, false, false, fsr,
                                render::DecalFilter::LinearMipmaps, {}, 1.0F, {}, rt, true);
    };

    renderer.set_frame_generation(true);
    renderer.set_frame_generator("fsr3");
    const auto on = prepare_now();
    REQUIRE(on.has_value());
    REQUIRE_FALSE(on->scene.lights.empty());
    CHECK(on->scene.lights[0].shadow);
    CHECK(on->scene.sky.kind != render::SkyKind::None);
    CHECK_FALSE(on->scene.reflections.probes.empty());
    CHECK(on->scene.ray_tracing.shadows);
    CHECK(on->scene.post.motion_blur > 0.0F);
    CHECK(on->scene.fsr2.has_value());
    CHECK(on->scene.frame_generation);
    CHECK_FALSE(on->scene.frame_generator.empty());

    lens.compositor = "all_off.pipeline.json";
    const auto off = prepare_now();
    REQUIRE(off.has_value());
    REQUIRE_FALSE(off->scene.lights.empty());
    CHECK_FALSE(off->scene.lights[0].shadow);
    CHECK(off->scene.sky.kind == render::SkyKind::None);
    CHECK(off->scene.radiance.kind != render::SkyKind::None);
    CHECK(off->scene.reflections.probes.empty());
    CHECK(off->scene.reflections.atlas == render::TextureId::None);
    CHECK(off->scene.ray_tracing == render::RayTracing3D{});
    CHECK(off->scene.post.motion_blur == 0.0F);
    CHECK_FALSE(off->scene.fsr2.has_value());
    CHECK_FALSE(off->scene.frame_generation);
    CHECK(off->scene.frame_generator.empty());

    PreviousDevice recorder;
    canvas::Settings settings = canvas::settings(scene.world);
    settings.scaling.mode = std::string(render::kFsr);
    settings.scaling.scale = 0.5F;
    canvas::set_settings(scene.world, settings);
    canvas::CanvasRenderer canvas_renderer(recorder, scene.assets);
    for (const float x : {0.0F, 0.5F}) {
        scene.world.ecs().get<world::Transform3D>(box).position = {x, 0.0F, 0.0F};
        auto target =
            recorder.create_texture({.width = 32, .height = 32, .render_target = true}, {});
        REQUIRE(target.ok());
        canvas::CanvasOptions options;
        options.target = target.value();
        options.width = 32.0F;
        options.height = 32.0F;
        options.pixel_width = 32;
        options.pixel_height = 32;
        options.interpolation = 1.0;
        options.path_trace = render::PathTrace3D{.samples = 2, .bounces = 2};
        REQUIRE(canvas_renderer.draw(scene.world, options).ok());
        recorder.destroy_texture(target.value());
    }
    CHECK(recorder.draws > 0);
    CHECK_FALSE(recorder.saw_taa);
    CHECK_FALSE(recorder.saw_motion_blur);
    CHECK(recorder.moved > 0);
    CHECK_FALSE(recorder.saw_path_trace);
    CHECK(canvas_renderer.scaled().upscaler.empty());
}

TEST_CASE("ray_tracing false suppresses path tracing without disabling Forward+ features") {
    Scene scene;
    scene.files["no_rt.pipeline.json"] = R"({"passes": {"ray_tracing": false}})";
    const entt::entity camera =
        scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]}, "Camera3D": {}})");
    scene.create("sun", R"({"Transform3D": {"rotation": [-0.6, 0.3, 0]}, "SunLight3D": {}})");
    const entt::entity box =
        scene.create("box", R"({"Transform3D": {}, "Model3D": {}, "BoxGeometry": {}})");
    scene.create("env", R"({"Environment3D": {"background_mode": "color"}})");
    scene.world.ecs().get<world::Camera3D>(camera).compositor = "no_rt.pipeline.json";

    PreviousDevice recorder;
    canvas::Settings settings = canvas::settings(scene.world);
    settings.use_taa = true;
    settings.scaling.mode = std::string(render::kFsr2);
    settings.scaling.scale = 0.5F;
    settings.frame_generation = true;
    canvas::set_settings(scene.world, settings);
    canvas::CanvasRenderer canvas_renderer(recorder, scene.assets);
    for (const float x : {0.0F, 0.5F}) {
        scene.world.ecs().get<world::Transform3D>(box).position = {x, 0.0F, 0.0F};
        auto target =
            recorder.create_texture({.width = 32, .height = 32, .render_target = true}, {});
        REQUIRE(target.ok());
        canvas::CanvasOptions options;
        options.target = target.value();
        options.width = 32.0F;
        options.height = 32.0F;
        options.pixel_width = 32;
        options.pixel_height = 32;
        options.interpolation = 1.0;
        options.generate = true;
        options.path_trace = render::PathTrace3D{.samples = 2, .bounces = 2};
        REQUIRE(canvas_renderer.draw(scene.world, options).ok());
        recorder.destroy_texture(target.value());
    }
    CHECK(recorder.draws > 0);
    CHECK_FALSE(recorder.saw_path_trace);
    CHECK(recorder.moved > 0);
    CHECK(recorder.saw_fsr2);
    CHECK(recorder.saw_frame_generation);
}

TEST_CASE("a sky-only Forward+ frame after a mesh frame keeps the full sky without holes") {
    const auto render_pair = [](render::RenderDevice& device) {
        auto target = device.create_texture({.width = 64, .height = 64, .render_target = true});
        auto mesh = device.create_mesh(cube(), {});
        REQUIRE(target.ok());
        REQUIRE(mesh.ok());

        render::Scene3D first = lit_scene(render::RenderMethod::ForwardPlus);
        first.camera = render::look_at({0.0F, 0.0F, 2.5F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        first.post.tonemapper = render::Tonemapper::Linear;
        first.post.dof_far = true;
        first.post.dof_amount = 0.5F;
        render::Material3D mat;
        mat.albedo = {0.8F, 0.2F, 0.2F, 1.0F};
        REQUIRE(
            device
                .begin_frame(
                    {.target = target.value(), .clear = {1.0F, 0.0F, 0.0F, 1.0F}, .scene = first})
                .ok());
        CHECK(device.draw_mesh(mesh.value(), placed(0, 0, 0, 0), mat).ok());
        REQUIRE(device.end_frame().ok());

        render::Scene3D sky_only = lit_scene(render::RenderMethod::ForwardPlus);
        sky_only.camera = first.camera;
        sky_only.sky.kind = render::SkyKind::Color;
        sky_only.sky.color = {0.0F, 1.0F, 0.0F};
        sky_only.post.tonemapper = render::Tonemapper::Linear;
        REQUIRE(device
                    .begin_frame({.target = target.value(),
                                  .clear = {1.0F, 0.0F, 0.0F, 1.0F},
                                  .scene = sky_only})
                    .ok());
        REQUIRE(device.end_frame().ok());
        auto image = device.read_texture(target.value());
        REQUIRE(image.ok());
        device.destroy_mesh(mesh.value());
        device.destroy_texture(target.value());
        return image.value();
    };

    const auto software = render::create_software_device();
    const render::Image sw = render_pair(*software);
    CHECK(pixel(sw, 32, 32)[1] > pixel(sw, 32, 32)[0] + 150);

    for (auto& device : slash::test::hardware_devices()) {
        if (device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(render::backend_name(device->backend()));
        const render::Image hw = render_pair(*device);
        CHECK(pixel(hw, 32, 32)[1] > pixel(hw, 32, 32)[0] + 150);
        CHECK(differences(hw, sw).first == 0);
    }
}

TEST_CASE("volumetric fog over the sky draws between post_opaque and post_sky") {
    const render::ShaderSource sample_bg{.path = "shaders/sample_fog_sky.hlsl",
                                         .code = R"(void fragment() {
    COLOR.rgb = screen_texture(float2(0.03, 0.03)).rgb;
}
)",
                                         .type = render::ShaderType::Compositor,
                                         .params = {}};
    const auto fog_scene = [&](bool fog_on) {
        render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
        scene.sky.kind = render::SkyKind::Color;
        scene.sky.color = {0.0F, 0.0F, 1.0F};
        scene.post.tonemapper = render::Tonemapper::Linear;
        if (fog_on) {
            scene.volumetric_fog.enabled = true;
            scene.volumetric_fog.density = 1.0F;
            scene.volumetric_fog.emission = {1.0F, 0.0F, 0.0F};
            scene.volumetric_fog.emission_energy = 2.0F;
            scene.volumetric_fog.sky_affect = 1.0F;
            scene.volumetric_fog.temporal_reprojection = false;
        }
        return scene;
    };
    const auto run_on = [&](render::RenderDevice& device) {
        auto shader = device.create_shader(compiled(sample_bg));
        REQUIRE_MESSAGE(shader.ok(), (shader.ok() ? "" : shader.error().message));
        render::Scene3D unfogged = fog_scene(false);
        unfogged.effects = {{.shader = shader.value(), .callback = EffectCallback::PostSky}};
        render::Scene3D before = fog_scene(true);
        before.effects = {{.shader = shader.value(), .callback = EffectCallback::PostOpaque}};
        render::Scene3D after = fog_scene(true);
        after.effects = {{.shader = shader.value(), .callback = EffectCallback::PostSky}};
        const render::Image unfogged_img = draw(device, unfogged);
        const render::Image before_img = draw(device, before);
        const render::Image after_img = draw(device, after);
        device.destroy_shader(shader.value());
        return std::array{unfogged_img, before_img, after_img};
    };

    const auto software = render::create_software_device();
    const auto sw = run_on(*software);
    CHECK(pixel(sw[1], 30, 28)[0] < pixel(sw[2], 30, 28)[0]);
    CHECK(pixel(sw[2], 30, 28)[0] > pixel(sw[0], 30, 28)[0] + 50);

    for (auto& device : slash::test::hardware_devices()) {
        if (device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(render::backend_name(device->backend()));
        const auto hw = run_on(*device);
        CHECK(differences(hw[0], sw[0]).first <= 12);
        CHECK(differences(hw[1], sw[1]).first <= 12);
        CHECK(differences(hw[2], sw[2]).first <= 12);
    }
}

TEST_CASE("post_upscale and post_tonemap run at display size with fallback depth and normals") {
    const render::ShaderSource hdr_probe{.path = "shaders/hdr_probe.hlsl",
                                         .code = R"(void fragment() {
    float d = depth_texture(SCREEN_UV);
    float4 nr = normal_roughness_texture(SCREEN_UV);
    bool flat_normal = abs(nr.x) < 0.01 && abs(nr.y) < 0.01 && nr.z > 0.99 && nr.w > 0.99;
    if (d != 0.0 || !flat_normal) {
        COLOR.rgb = float3(1.0, 0.0, 0.0);
    } else if (COLOR.r > 1.0) {
        COLOR.rgb = float3(0.0, 0.75, 0.0);
    } else {
        COLOR.rgb = float3(0.0, 0.0, 0.75);
    }
}
)",
                                         .type = render::ShaderType::Compositor,
                                         .params = {}};
    const render::ShaderSource display_coords{.path = "shaders/display_coords.hlsl",
                                              .code = R"(void fragment() {
    float d = depth_texture(SCREEN_UV);
    float scale_check = 0.5 * (1.0 / 64.0) / SCREEN_PIXEL_SIZE.x;
    COLOR.rgb = float3(saturate(scale_check), SCREEN_UV.x, d);
}
)",
                                              .type = render::ShaderType::Compositor,
                                              .params = {}};
    const render::ShaderSource add_tint{.path = "shaders/add_tint.hlsl",
                                        .code = R"(void fragment() {
    COLOR.rgb = saturate(COLOR.rgb + amount.rgb);
}
)",
                                        .type = render::ShaderType::Compositor,
                                        .params = {{.name = "amount", .components = 4, .slot = 0}}};
    const render::ShaderSource half_discard{.path = "shaders/half_discard.hlsl",
                                            .code = R"(void fragment() {
    if (SCREEN_UV.x < 0.5) {
        discard;
    }
    COLOR.rgb = float3(1.0 - COLOR.r, COLOR.g, COLOR.b);
}
)",
                                            .type = render::ShaderType::Compositor,
                                            .params = {}};

    const auto hdr_scene = [](bool use_fsr2, bool include_sky = true) {
        render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
        scene.post.tonemapper = render::Tonemapper::Reinhard;
        if (include_sky) {
            scene.sky.kind = render::SkyKind::Color;
            scene.sky.color = {2.0F, 0.0F, 0.0F};
        }
        if (use_fsr2) {
            scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .sharpness = 0.0F};
        }
        return scene;
    };

    const auto run_suite = [&](render::RenderDevice& device) {
        auto probe = device.create_shader(compiled(hdr_probe));
        auto coords = device.create_shader(compiled(display_coords));
        auto tint_shader = device.create_shader(compiled(add_tint));
        auto discard_shader = device.create_shader(compiled(half_discard));
        REQUIRE_MESSAGE(probe.ok(), (probe.ok() ? "" : probe.error().message));
        REQUIRE_MESSAGE(coords.ok(), (coords.ok() ? "" : coords.error().message));
        REQUIRE_MESSAGE(tint_shader.ok(), (tint_shader.ok() ? "" : tint_shader.error().message));
        REQUIRE_MESSAGE(discard_shader.ok(),
                        (discard_shader.ok() ? "" : discard_shader.error().message));

        std::vector<std::pair<std::string, render::Image>> out;

        render::Scene3D at_upscale = hdr_scene(false);
        at_upscale.effects = {{.shader = probe.value(),
                               .callback = EffectCallback::PostUpscale,
                               .normal_roughness = true}};
        out.emplace_back("post_upscale hdr", draw(device, at_upscale));

        render::Scene3D at_tonemap = hdr_scene(false);
        at_tonemap.effects = {{.shader = probe.value(),
                               .callback = EffectCallback::PostTonemap,
                               .normal_roughness = true}};
        out.emplace_back("post_tonemap ldr", draw(device, at_tonemap));

        render::Scene3D fsr2_upscale = hdr_scene(true);
        fsr2_upscale.effects = {
            {.shader = coords.value(), .callback = EffectCallback::PostUpscale}};
        out.emplace_back("post_upscale fsr2 display coords", draw(device, fsr2_upscale));

        render::CompositorEffect3D pre_add{.shader = tint_shader.value(),
                                           .callback = EffectCallback::PostTransparent};
        pre_add.constants[0] = {0.1F, 0.0F, 0.0F, 0.0F};
        render::CompositorEffect3D up_add1{.shader = tint_shader.value(),
                                           .callback = EffectCallback::PostUpscale};
        up_add1.constants[0] = {0.0F, 0.1F, 0.0F, 0.0F};
        render::CompositorEffect3D up_add2{.shader = tint_shader.value(),
                                           .callback = EffectCallback::PostUpscale};
        up_add2.constants[0] = {0.0F, 0.0F, 0.1F, 0.0F};
        render::CompositorEffect3D tm_add1{.shader = tint_shader.value(),
                                           .callback = EffectCallback::PostTonemap};
        tm_add1.constants[0] = {0.05F, 0.0F, 0.0F, 0.0F};
        const render::CompositorEffect3D tm_add2{.shader = discard_shader.value(),
                                                 .callback = EffectCallback::PostTonemap};
        render::Scene3D chained = hdr_scene(false);
        chained.effects = {pre_add, up_add1, up_add2, tm_add1, tm_add2};
        out.emplace_back("chained with discard", draw(device, chained));

        render::Scene3D empty_world = hdr_scene(false, false);
        render::CompositorEffect3D empty_pre{.shader = tint_shader.value(),
                                             .callback = EffectCallback::PostOpaque};
        empty_pre.constants[0] = {0.0F, 0.4F, 0.0F, 0.0F};
        render::CompositorEffect3D empty_up{.shader = tint_shader.value(),
                                            .callback = EffectCallback::PostUpscale};
        empty_up.constants[0] = {0.2F, 0.0F, 0.0F, 0.0F};
        render::CompositorEffect3D empty_tm{.shader = tint_shader.value(),
                                            .callback = EffectCallback::PostTonemap};
        empty_tm.constants[0] = {0.0F, 0.0F, 0.2F, 0.0F};
        empty_world.effects = {empty_pre, empty_up, empty_tm};
        out.emplace_back("empty world chained", draw(device, empty_world, false));

        render::Scene3D mixed_prepass = hdr_scene(false);
        mixed_prepass.effects = {
            pre_add,
            {.shader = probe.value(),
             .callback = EffectCallback::PostUpscale,
             .normal_roughness = true},
        };
        mixed_prepass.effects[0].normal_roughness = true;
        out.emplace_back("mixed prepass and post_upscale", draw(device, mixed_prepass));

        render::Scene3D empty_fsr2 = hdr_scene(true, false);
        empty_fsr2.effects = {{.shader = coords.value(), .callback = EffectCallback::PostUpscale},
                              empty_tm};
        out.emplace_back("empty world fsr2", draw(device, empty_fsr2, false));

        {
            auto target = device.create_texture({.width = 64,
                                                 .height = 64,
                                                 .filter = render::Filter::Nearest,
                                                 .render_target = true});
            REQUIRE(target.ok());
            const std::array<std::uint8_t, 4> white_px{255, 255, 255, 255};
            auto white = device.create_texture(
                {.width = 1, .height = 1, .filter = render::Filter::Nearest}, white_px);
            REQUIRE(white.ok());
            render::Scene3D overlay_scene = hdr_scene(false, false);
            overlay_scene.effects = {tm_add1};
            REQUIRE(device
                        .begin_frame({.target = target.value(),
                                      .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                                      .scene = overlay_scene})
                        .ok());
            const std::array<render::Vertex2D, 6> quad{{
                {.x = 16.0F, .y = 16.0F, .u = 0.0F, .v = 0.0F, .rgba = {0, 255, 0, 255}},
                {.x = 48.0F, .y = 16.0F, .u = 1.0F, .v = 0.0F, .rgba = {0, 255, 0, 255}},
                {.x = 48.0F, .y = 48.0F, .u = 1.0F, .v = 1.0F, .rgba = {0, 255, 0, 255}},
                {.x = 16.0F, .y = 16.0F, .u = 0.0F, .v = 0.0F, .rgba = {0, 255, 0, 255}},
                {.x = 48.0F, .y = 48.0F, .u = 1.0F, .v = 1.0F, .rgba = {0, 255, 0, 255}},
                {.x = 16.0F, .y = 48.0F, .u = 0.0F, .v = 1.0F, .rgba = {0, 255, 0, 255}},
            }};
            REQUIRE(device.draw(white.value(), quad).ok());
            REQUIRE(device.end_frame().ok());
            auto overlay_img = device.read_texture(target.value());
            REQUIRE(overlay_img.ok());
            device.destroy_texture(white.value());
            device.destroy_texture(target.value());
            out.emplace_back("post_tonemap before 2d overlay", std::move(overlay_img).value());
        }

        device.destroy_shader(probe.value());
        device.destroy_shader(coords.value());
        device.destroy_shader(tint_shader.value());
        device.destroy_shader(discard_shader.value());
        return out;
    };

    const auto software = render::create_software_device();
    const auto sw = run_suite(*software);
    CHECK(pixel(sw[0].second, 2, 2)[1] > pixel(sw[0].second, 2, 2)[2] + 150);
    CHECK(pixel(sw[0].second, 2, 2)[0] < 10);
    CHECK(pixel(sw[0].second, 32, 32)[0] < 10);
    CHECK(pixel(sw[1].second, 2, 2)[2] > pixel(sw[1].second, 2, 2)[1] + 150);
    CHECK(pixel(sw[1].second, 2, 2)[0] < 10);
    CHECK(pixel(sw[1].second, 32, 32)[0] < 10);
    CHECK(std::abs(pixel(sw[2].second, 32, 32)[0] - 188) <= 4);
    CHECK(pixel(sw[2].second, 32, 32)[2] == 0);
    CHECK(pixel(sw[3].second, 10, 10)[0] != pixel(sw[3].second, 54, 10)[0]);
    CHECK(pixel(sw[4].second, 32, 32)[1] > 100);
    CHECK(pixel(sw[4].second, 32, 32)[2] > pixel(sw[4].second, 32, 32)[0]);
    CHECK(pixel(sw[5].second, 32, 32)[0] < 10);
    CHECK(pixel(sw[7].second, 32, 32)[0] < 10);
    CHECK(pixel(sw[7].second, 32, 32)[1] > 200);
    CHECK(pixel(sw[7].second, 2, 2)[0] >= 10);

    for (auto& device : slash::test::hardware_devices()) {
        if (device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(render::backend_name(device->backend()));
        const auto hw = run_suite(*device);
        for (std::size_t i = 0; i < sw.size(); ++i) {
            CAPTURE(sw[i].first);
            const auto [count, first] = differences(hw[i].second, sw[i].second);
            CAPTURE(first);
            CHECK(count <= 12);
        }
    }
}

TEST_CASE("post_upscale and post_tonemap run through pipeline files") {
    Scene scene;
    scene.files["shaders/add.hlsl"] = R"(void fragment() {
    COLOR.rgb = saturate(COLOR.rgb + amount.rgb);
}
)";
    scene.files["fx/add.material.json"] = R"({"format": 1,
        "params": {"amount": {"type": "color", "value": [0.0, 0.0, 0.0]}},
        "shader": "shaders/add.hlsl", "shader_type": "compositor"})";
    scene.files["look.pipeline.json"] = R"({
        "effects": [
            {"name": "up", "material": "fx/add.material.json",
             "effect_callback_type": "post_upscale",
             "material_params": {"amount": [0.0, 0.5, 0.0]}},
            {"name": "tm", "material": "fx/add.material.json",
             "effect_callback_type": "post_tonemap",
             "material_params": {"amount": [0.0, 0.0, 0.5]}}
        ]
    })";
    scene.create("camera",
                 R"({"Transform3D": {"position": [0, 0, 3]},
                     "Camera3D": {"compositor": "look.pipeline.json"}})");
    scene.create("env", R"({"Environment3D": {"background_mode": "color",
                                              "background_color": [0, 0, 0, 1]}})");
    auto captured = canvas::capture(scene.world, scene.assets, {.scale = 0.125F});
    REQUIRE_MESSAGE(captured.ok(), (captured.ok() ? "" : captured.error().message));
    const std::array<int, 3> center =
        pixel(captured.value().image, captured.value().image.width / 2,
              captured.value().image.height / 2);
    CHECK(center[1] > 100);
    CHECK(center[2] >= 50);
    CHECK(center[2] <= 60);
    CHECK(center[1] > center[2] + 50);
}

TEST_CASE("pipeline schema validates named textures, inputs, outputs, and history rules") {
    CHECK_FALSE(scene3d::validate_pipeline(parse(R"({
        "textures": [
            {"name": "half", "format": "rgba16f", "size_space": "scene", "filter": "linear", "scale": 0.5},
            {"name": "mask", "format": "r8", "filter": "nearest", "width": 16, "height": 16},
            {"name": "hist", "format": "rgba16f", "history": true}
        ],
        "effects": [
            {"name": "gen", "material": "fx/gen.material.json",
             "effect_callback_type": "post_opaque",
             "outputs": ["half"]},
            {"name": "use", "material": "fx/use.material.json",
             "effect_callback_type": "post_transparent",
             "inputs": {"src": "half", "prev": "hist"},
             "outputs": ["screen"]},
            {"name": "accum", "material": "fx/accum.material.json",
             "effect_callback_type": "post_transparent",
             "inputs": {"prev": "hist"},
             "outputs": ["hist"]}
        ]
    })"))
                    .size());

    const auto parsed = scene3d::parse_pipeline(parse(R"({
        "textures": [
            {"name": "buf", "format": "rg16f", "size_space": "output", "filter": "nearest", "scale": 0.5},
            {"name": "hist", "history": true}
        ],
        "effects": [
            {"name": "a", "material": "fx/a.material.json", "outputs": ["buf"]},
            {"name": "b", "material": "fx/b.material.json", "inputs": {"tex": "buf"}, "outputs": ["screen"]}
        ]
    })"));
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value().textures.size() == 2);
    CHECK(parsed.value().textures[0].format == render::CompositorTextureFormat::Rg16f);
    CHECK(parsed.value().textures[0].size_space == render::CompositorSizeSpace::Output);
    CHECK(parsed.value().textures[0].filter == render::CompositorFilter::Nearest);
    CHECK(parsed.value().textures[0].scale == doctest::Approx(0.5F));
    CHECK(parsed.value().textures[1].history);
    CHECK(parsed.value().effects[0].outputs == std::vector<std::string>{"buf"});
    CHECK(parsed.value().effects[1].inputs.at("tex") == "buf");

    const auto expect_error = [](std::string_view doc, std::string_view path_fragment) {
        const auto errors = scene3d::validate_pipeline(parse(doc));
        CAPTURE(doc);
        REQUIRE_FALSE(errors.empty());
        const bool found = std::ranges::any_of(errors, [&](const json::ValidationError& err) {
            return err.path.find(path_fragment) != std::string::npos;
        });
        CAPTURE(errors.front().path);
        CAPTURE(errors.front().message);
        CHECK(found);
    };

    expect_error(R"({"textures": [{"name": "screen"}]})", "/textures/0/name");
    expect_error(R"({"textures": [{"name": "dup"}, {"name": "dup"}]})", "/textures/1/name");
    expect_error(R"({"textures": [{"name": "bad", "width": 32}]})", "/textures/0/height");
    expect_error(R"({"textures": [{"name": "bad", "height": 32}]})", "/textures/0/width");
    expect_error(R"({"textures": [{"name": "bad", "scale": 0.5, "width": 32, "height": 32}]})",
                 "/textures/0/scale");
    expect_error(R"({"textures": [{"name": "bad", "scale": 0.0}]})", "/textures/0/scale");
    expect_error(R"({"textures": [{"name": "bad", "scale": 1.5}]})", "/textures/0/scale");
    expect_error(R"({"textures": [{"name": "a"}], "effects": [
        {"name": "e", "material": "fx/e.material.json", "inputs": {"src": "missing"}}]})",
                 "/effects/0/inputs/src");
    expect_error(R"({"textures": [{"name": "a"}], "effects": [
        {"name": "e", "material": "fx/e.material.json", "outputs": ["missing"]}]})",
                 "/effects/0/outputs/0");
    expect_error(R"({"textures": [{"name": "a"}], "effects": [
        {"name": "e", "material": "fx/e.material.json", "outputs": ["a", "a"]}]})",
                 "/effects/0/outputs/1");
    expect_error(R"({"textures": [{"name": "half", "scale": 0.5}], "effects": [
        {"name": "e", "material": "fx/e.material.json", "outputs": ["screen", "half"]}]})",
                 "/effects/0/outputs/1");
    expect_error(R"({"textures": [{"name": "out", "size_space": "output"}], "effects": [
        {"name": "e", "material": "fx/e.material.json", "effect_callback_type": "post_opaque",
         "outputs": ["screen", "out"]}]})",
                 "/effects/0/outputs/1");
    expect_error(R"({"textures": [{"name": "a"}], "effects": [
        {"name": "e", "material": "fx/e.material.json", "inputs": {"src": "a"}, "outputs": ["a"]}]})",
                 "/effects/0/inputs/src");
    expect_error(R"({"textures": [{"name": "a"}], "effects": [
        {"name": "e", "material": "fx/e.material.json", "inputs": {"src": "a"}, "outputs": ["screen"]}]})",
                 "/effects/0/inputs/src");
    expect_error(R"({"textures": [{"name": "a"}], "effects": [
        {"name": "w", "enabled": false, "material": "fx/w.material.json", "outputs": ["a"]},
        {"name": "r", "material": "fx/r.material.json", "inputs": {"src": "a"}, "outputs": ["screen"]}]})",
                 "/effects/1/inputs/src");
    expect_error(R"({"textures": [{"name": "r", "scale": 0.5}, {"name": "s", "scale": 0.4999995}],
        "effects": [{"name": "e", "material": "fx/e.material.json", "outputs": ["r", "s"]}]})",
                 "/effects/0/outputs/1");
    expect_error(R"({"textures": [{"name": "a"}], "effects": [
        {"name": "r", "effect_callback_type": "post_opaque", "material": "fx/r.material.json",
         "inputs": {"src": "a"}, "outputs": ["screen"]},
        {"name": "w", "effect_callback_type": "post_transparent", "material": "fx/w.material.json",
         "outputs": ["a"]}]})",
                 "/effects/0/inputs/src");
}

TEST_CASE("compositor shaders compile COLOR1..COLOR3 outputs and round-trip compositor_outputs") {
    CHECK(render::shader_name_reserved("COLOR1", render::ShaderType::Compositor));
    CHECK(render::shader_name_reserved("COLOR2", render::ShaderType::Compositor));
    CHECK(render::shader_name_reserved("COLOR3", render::ShaderType::Compositor));
    CHECK(render::shader_name_reserved("compositor_target", render::ShaderType::Compositor));

    const render::ShaderSource two_out{.path = "shaders/mrt2.hlsl",
                                       .code = R"(void fragment() {
    COLOR = float4(1.0, 0.0, 0.0, 1.0);
    COLOR1 = float4(0.0, 1.0, 0.0, 1.0);
}
)",
                                       .type = render::ShaderType::Compositor,
                                       .params = {}};
    const render::CompiledShader c2 = compiled(two_out);
    CHECK(c2.compositor_outputs == 2);
    CHECK_FALSE(c2.spirv_fragment.empty());
    CHECK_FALSE(c2.msl_fragment.empty());
    CHECK_FALSE(c2.wgsl_fragment.empty());
    CHECK_FALSE(c2.cpu_fragment.empty());
    CHECK(c2.hlsl.find("SV_Target1") != std::string::npos);
    CHECK(c2.hlsl.find("compositor_target") != std::string::npos);

    const render::ShaderSource four_out{.path = "shaders/mrt4.hlsl",
                                        .code = R"(void fragment() {
    COLOR = float4(1.0, 0.0, 0.0, 1.0);
    COLOR1 = float4(0.0, 1.0, 0.0, 1.0);
    COLOR2 = float4(0.0, 0.0, 1.0, 1.0);
    COLOR3 = float4(0.5, 0.5, 0.5, 1.0);
}
)",
                                        .type = render::ShaderType::Compositor,
                                        .params = {}};
    const render::CompiledShader c4 = compiled(four_out);
    CHECK(c4.compositor_outputs == 4);
    CHECK(c4.hlsl.find("SV_Target3") != std::string::npos);

    json::Value serialized = canvas::compiled_shader_json(c2);
    CHECK(serialized.find("compositor_outputs") != nullptr);
    CHECK(serialized.find("compositor_outputs")->as_int() == 2);
    json::Value doc = json::Object{};
    doc["format"] = 1;
    doc["shader_type"] = "compositor";
    doc["shader"] = "shaders/mrt2.hlsl";
    doc["compiled"] = serialized;
    const auto parsed_mat = canvas::parse_material(doc);
    REQUIRE_MESSAGE(parsed_mat.ok(), (parsed_mat.ok() ? "" : parsed_mat.error().message));
    REQUIRE(parsed_mat.value().compiled != nullptr);
    CHECK(parsed_mat.value().compiled->compositor_outputs == 2);

    const render::CompiledShader c1 = compiled(tint());
    CHECK(c1.compositor_outputs == 1);
    json::Value serialized1 = canvas::compiled_shader_json(c1);
    CHECK(serialized1.find("compositor_outputs") == nullptr);
    json::Value doc1 = json::Object{};
    doc1["format"] = 1;
    doc1["shader_type"] = "compositor";
    doc1["shader"] = "shaders/tint.hlsl";
    doc1["compiled"] = serialized1;
    const auto parsed_mat1 = canvas::parse_material(doc1);
    REQUIRE_MESSAGE(parsed_mat1.ok(), (parsed_mat1.ok() ? "" : parsed_mat1.error().message));
    REQUIRE(parsed_mat1.value().compiled != nullptr);
    CHECK(parsed_mat1.value().compiled->compositor_outputs == 1);
}

TEST_CASE("check_effects rejects invalid named textures, outputs, and ordering on devices") {
    const render::CompiledShader one_out = compiled(tint());
    const render::CompiledShader two_out = compiled(render::ShaderSource{
        .path = "shaders/check_mrt.hlsl",
        .code =
            R"(void fragment() { COLOR = float4(1.0, 0.0, 0.0, 1.0); COLOR1 = float4(0.0, 1.0, 0.0, 1.0); })",
        .type = render::ShaderType::Compositor,
        .params = {}});

    const auto check_on = [&](render::RenderDevice& device) {
        auto s1 = device.create_shader(one_out);
        auto s2 = device.create_shader(two_out);
        auto target = device.create_texture({.width = 8, .height = 8, .render_target = true}, {});
        REQUIRE(s1.ok());
        REQUIRE(s2.ok());
        REQUIRE(target.ok());

        const auto submit = [&](render::Scene3D& scene) {
            auto began =
                device.begin_frame({.target = target.value(), .clear = {}, .scene = scene});
            if (began.ok()) {
                (void)device.end_frame();
            }
            return began;
        };

        render::Scene3D mismatch = lit_scene(render::RenderMethod::ForwardPlus);
        mismatch.effects.push_back({.shader = s2.value()});
        CHECK_FALSE(submit(mismatch).ok());

        render::Scene3D bad_name = lit_scene(render::RenderMethod::ForwardPlus);
        bad_name.effect_textures.push_back({.name = "screen"});
        bad_name.effects.push_back({.shader = s1.value()});
        CHECK_FALSE(submit(bad_name).ok());

        render::Scene3D out_of_range = lit_scene(render::RenderMethod::ForwardPlus);
        out_of_range.effects.push_back({.shader = s1.value(), .named_textures = {0, -1, -1, -1}});
        CHECK_FALSE(submit(out_of_range).ok());

        render::Scene3D self_rw = lit_scene(render::RenderMethod::ForwardPlus);
        self_rw.effect_textures.push_back({.name = "buf"});
        self_rw.effects.push_back({.shader = s1.value(),
                                   .named_textures = {0, -1, -1, -1},
                                   .outputs = {0, -2, -2, -2},
                                   .output_count = 1});
        CHECK_FALSE(submit(self_rw).ok());

        render::Scene3D read_before_write = lit_scene(render::RenderMethod::ForwardPlus);
        read_before_write.effect_textures.push_back({.name = "buf"});
        read_before_write.effects.push_back({.shader = s1.value(),
                                             .named_textures = {0, -1, -1, -1},
                                             .outputs = {-1, -2, -2, -2},
                                             .output_count = 1});
        CHECK_FALSE(submit(read_before_write).ok());

        render::Scene3D near_scale = lit_scene(render::RenderMethod::ForwardPlus);
        near_scale.effect_textures.push_back({.name = "s0", .scale = 0.5F});
        near_scale.effect_textures.push_back({.name = "s1", .scale = 0.4999995F});
        near_scale.effects.push_back(
            {.shader = s2.value(), .outputs = {0, 1, -2, -2}, .output_count = 2});
        CHECK_FALSE(submit(near_scale).ok());

        render::Scene3D hist_ok = lit_scene(render::RenderMethod::ForwardPlus);
        hist_ok.effect_textures.push_back({.name = "hist", .history = true});
        hist_ok.effects.push_back({.shader = s1.value(),
                                   .named_textures = {0, -1, -1, -1},
                                   .outputs = {0, -2, -2, -2},
                                   .output_count = 1});
        CHECK(submit(hist_ok).ok());

        device.destroy_texture(target.value());
        device.destroy_shader(s1.value());
        device.destroy_shader(s2.value());
    };

    const auto sw = render::create_software_device();
    check_on(*sw);
    const auto null_dev = render::create_null_device();
    check_on(*null_dev);
}

TEST_CASE(
    "software device runs named sized textures, MRT, aliasing, dead-pass culling, and history") {
    const auto device = render::create_software_device();
    const render::CompiledShader write_pattern =
        compiled(render::ShaderSource{.path = "shaders/write_pattern.hlsl",
                                      .code = R"(void fragment() {
    COLOR = float4(SCREEN_UV.x > 0.5 ? 1.0 : 0.0, SCREEN_UV.y > 0.5 ? 1.0 : 0.0, 0.25, 1.0);
}
)",
                                      .type = render::ShaderType::Compositor,
                                      .params = {}});
    const render::CompiledShader sample_named =
        compiled(render::ShaderSource{.path = "shaders/sample_named.hlsl",
                                      .code = R"(void fragment() {
    COLOR = texture(src, SCREEN_UV);
}
)",
                                      .type = render::ShaderType::Compositor,
                                      .params = {{.name = "src", .components = 0, .slot = 0}}});
    const render::CompiledShader mrt_split =
        compiled(render::ShaderSource{.path = "shaders/mrt_split.hlsl",
                                      .code = R"(void fragment() {
    COLOR = float4(0.9, 0.1, 0.2, 1.0);
    COLOR1 = float4(0.3, 0.7, 0.5, 0.8);
}
)",
                                      .type = render::ShaderType::Compositor,
                                      .params = {}});
    const render::CompiledShader accum_hist = compiled(
        render::ShaderSource{.path = "shaders/accum_hist.hlsl",
                             .code = R"(void fragment() {
    float4 prev = texture(hist, SCREEN_UV);
    float4 next = float4(prev.r + step_val.x, 0.0, 0.0, 1.0);
    COLOR = next;
    COLOR1 = next;
}
)",
                             .type = render::ShaderType::Compositor,
                             .params = {{.name = "hist", .components = 0, .slot = 0},
                                        {.name = "step_val", .components = 4, .slot = 0}}});
    const render::CompiledShader accum_hist1 = compiled(
        render::ShaderSource{.path = "shaders/accum_hist1.hlsl",
                             .code = R"(void fragment() {
    float4 prev = texture(hist, SCREEN_UV);
    COLOR = float4(prev.r + step_val.x, 0.0, 0.0, 1.0);
}
)",
                             .type = render::ShaderType::Compositor,
                             .params = {{.name = "hist", .components = 0, .slot = 0},
                                        {.name = "step_val", .components = 4, .slot = 0}}});
    const render::CompiledShader show_r =
        compiled(render::ShaderSource{.path = "shaders/show_r.hlsl",
                                      .code = R"(void fragment() {
    COLOR = float4(texture(src, SCREEN_UV).r, 0.0, 0.0, 1.0);
}
)",
                                      .type = render::ShaderType::Compositor,
                                      .params = {{.name = "src", .components = 0, .slot = 0}}});
    const render::CompiledShader solid = compiled(
        render::ShaderSource{.path = "shaders/solid.hlsl",
                             .code = R"(void fragment() { COLOR = float4(0.2, 0.4, 0.6, 1.0); })",
                             .type = render::ShaderType::Compositor,
                             .params = {}});

    auto s_pat = device->create_shader(write_pattern);
    auto s_smp = device->create_shader(sample_named);
    auto s_mrt = device->create_shader(mrt_split);
    auto s_acc = device->create_shader(accum_hist);
    auto s_acc1 = device->create_shader(accum_hist1);
    auto s_show = device->create_shader(show_r);
    auto s_solid = device->create_shader(solid);
    REQUIRE(s_pat.ok());
    REQUIRE(s_smp.ok());
    REQUIRE(s_mrt.ok());
    REQUIRE(s_acc.ok());
    REQUIRE(s_acc1.ok());
    REQUIRE(s_show.ok());
    REQUIRE(s_solid.ok());

    const auto render_scene = [&](render::TextureId target, render::Scene3D& scene) {
        REQUIRE(device->begin_frame({.target = target, .clear = {}, .scene = scene}).ok());
        REQUIRE(device->end_frame().ok());
        auto img = device->read_texture(target);
        REQUIRE(img.ok());
        return std::move(img).value();
    };

    SUBCASE("linear vs nearest sampling on fixed-size named texture") {
        auto target = device->create_texture({.width = 8, .height = 8, .render_target = true}, {});
        REQUIRE(target.ok());
        const auto run_filter = [&](render::CompositorFilter flt) {
            render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
            scene.effect_textures.push_back({.name = "small",
                                             .format = render::CompositorTextureFormat::Rgba8,
                                             .filter = flt,
                                             .width = 2,
                                             .height = 2});
            scene.effects.push_back({.shader = s_pat.value(),
                                     .callback = render::EffectCallback::PostOpaque,
                                     .outputs = {0, -2, -2, -2},
                                     .output_count = 1});
            scene.effects.push_back({.shader = s_smp.value(),
                                     .callback = render::EffectCallback::PostTransparent,
                                     .named_textures = {0, -1, -1, -1},
                                     .outputs = {-1, -2, -2, -2},
                                     .output_count = 1});
            return render_scene(target.value(), scene);
        };
        const render::Image linear_img = run_filter(render::CompositorFilter::Linear);
        const render::Image nearest_img = run_filter(render::CompositorFilter::Nearest);
        const int nearest_mid = pixel(nearest_img, 3, 0)[0];
        const int linear_mid = pixel(linear_img, 3, 0)[0];
        CHECK((nearest_mid == 0 || nearest_mid == 255));
        CHECK(linear_mid > 0);
        CHECK(linear_mid < 255);
        device->destroy_texture(target.value());
    }

    SUBCASE("MRT outputs, format channel semantics, aliasing, and dead-pass culling") {
        auto target = device->create_texture({.width = 8, .height = 8, .render_target = true}, {});
        REQUIRE(target.ok());
        render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
        scene.effect_textures.push_back(
            {.name = "a", .format = render::CompositorTextureFormat::Rgba16f, .scale = 0.5F});
        scene.effect_textures.push_back(
            {.name = "b", .format = render::CompositorTextureFormat::R8, .scale = 0.5F});
        scene.effect_textures.push_back(
            {.name = "c", .format = render::CompositorTextureFormat::Rgba16f, .scale = 0.5F});
        scene.effect_textures.push_back(
            {.name = "orphan", .format = render::CompositorTextureFormat::Rgba16f, .scale = 0.5F});
        scene.effects.push_back({.shader = s_mrt.value(),
                                 .callback = render::EffectCallback::PostOpaque,
                                 .outputs = {0, 1, -2, -2},
                                 .output_count = 2});
        scene.effects.push_back({.shader = s_solid.value(),
                                 .callback = render::EffectCallback::PostOpaque,
                                 .outputs = {3, -2, -2, -2},
                                 .output_count = 1});
        scene.effects.push_back({.shader = s_smp.value(),
                                 .callback = render::EffectCallback::PostSky,
                                 .named_textures = {1, -1, -1, -1},
                                 .outputs = {2, -2, -2, -2},
                                 .output_count = 1});
        scene.effects.push_back({.shader = s_smp.value(),
                                 .callback = render::EffectCallback::PostTransparent,
                                 .named_textures = {2, -1, -1, -1},
                                 .outputs = {-1, -2, -2, -2},
                                 .output_count = 1});
        const render::Image img = render_scene(target.value(), scene);
        const auto px = pixel(img, 4, 4);
        CHECK(px[0] >= 145);
        CHECK(px[0] <= 155);
        CHECK(px[1] == 0);
        CHECK(px[2] == 0);
        const render::Stats st = device->stats();
        CHECK(st.graph_culled == 1);
        CHECK(st.graph_passes == 6);
        CHECK(st.transient_allocated_bytes < st.transient_bytes);
        device->destroy_texture(target.value());
    }

    SUBCASE("history accumulates, resets on resize/format change, cleans up on disable/destroy, "
            "and isolates targets") {
        auto t1 = device->create_texture({.width = 8, .height = 8, .render_target = true}, {});
        auto t2 = device->create_texture({.width = 8, .height = 8, .render_target = true}, {});
        REQUIRE(t1.ok());
        REQUIRE(t2.ok());
        const auto make_hist_scene = [&](render::CompositorTextureFormat fmt, std::uint32_t fixed) {
            render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
            render::CompositorTextureDesc desc;
            desc.name = "hist";
            desc.format = fmt;
            desc.history = true;
            if (fixed > 0) {
                desc.width = fixed;
                desc.height = fixed;
            }
            scene.effect_textures.push_back(desc);
            render::CompositorEffect3D acc;
            acc.shader = s_acc.value();
            acc.callback = render::EffectCallback::PostTransparent;
            acc.named_textures = {0, -1, -1, -1};
            acc.constants[0] = {0.1F, 0.0F, 0.0F, 0.0F};
            if (fixed > 0) {
                render::CompositorEffect3D update;
                update.shader = s_acc1.value();
                update.callback = render::EffectCallback::PostOpaque;
                update.named_textures = {0, -1, -1, -1};
                update.outputs = {0, -2, -2, -2};
                update.output_count = 1;
                update.constants[0] = {0.1F, 0.0F, 0.0F, 0.0F};
                scene.effects.push_back(update);
                render::CompositorEffect3D show;
                show.shader = s_show.value();
                show.callback = render::EffectCallback::PostTransparent;
                show.named_textures = {0, -1, -1, -1};
                show.outputs = {-1, -2, -2, -2};
                show.output_count = 1;
                scene.effects.push_back(show);
            } else {
                acc.outputs = {-1, 0, -2, -2};
                acc.output_count = 2;
                scene.effects.push_back(acc);
            }
            return scene;
        };

        render::Scene3D s_default = make_hist_scene(render::CompositorTextureFormat::Rgba16f, 0);
        const int f1 = pixel(render_scene(t1.value(), s_default), 4, 4)[0];
        const int f2 = pixel(render_scene(t1.value(), s_default), 4, 4)[0];
        CHECK(f1 >= 86);
        CHECK(f1 <= 92);
        CHECK(f2 >= 121);
        CHECK(f2 <= 127);

        const int t2_f1 = pixel(render_scene(t2.value(), s_default), 4, 4)[0];
        CHECK(t2_f1 == f1);

        render::Scene3D s_fmt = make_hist_scene(render::CompositorTextureFormat::R8, 0);
        CHECK(pixel(render_scene(t1.value(), s_fmt), 4, 4)[0] == f1);
        CHECK(pixel(render_scene(t1.value(), s_fmt), 4, 4)[0] >= 121);

        render::Scene3D s_resized = make_hist_scene(render::CompositorTextureFormat::R8, 4);
        const int r_f1 = pixel(render_scene(t1.value(), s_resized), 2, 2)[0];
        CHECK(std::abs(r_f1 - f1) <= 1);

        render::Scene3D disabled = lit_scene(render::RenderMethod::ForwardPlus);
        (void)render_scene(t1.value(), disabled);
        CHECK(pixel(render_scene(t1.value(), s_resized), 2, 2)[0] == r_f1);

        device->destroy_texture(t2.value());
        auto t2_new = device->create_texture({.width = 8, .height = 8, .render_target = true}, {});
        REQUIRE(t2_new.ok());
        CHECK(pixel(render_scene(t2_new.value(), s_default), 4, 4)[0] == f1);

        device->destroy_texture(t1.value());
        device->destroy_texture(t2_new.value());
    }

    SUBCASE("post_upscale and post_tonemap share named textures") {
        auto target = device->create_texture({.width = 8, .height = 8, .render_target = true}, {});
        REQUIRE(target.ok());
        render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
        scene.effect_textures.push_back(
            {.name = "shared", .size_space = render::CompositorSizeSpace::Output});
        scene.effects.push_back({.shader = s_solid.value(),
                                 .callback = render::EffectCallback::PostUpscale,
                                 .outputs = {0, -2, -2, -2},
                                 .output_count = 1});
        scene.effects.push_back({.shader = s_show.value(),
                                 .callback = render::EffectCallback::PostTonemap,
                                 .named_textures = {0, -1, -1, -1},
                                 .outputs = {-1, -2, -2, -2},
                                 .output_count = 1});
        const render::Image img = render_scene(target.value(), scene);
        const auto px = pixel(img, 4, 4);
        CHECK(px[0] >= 49);
        CHECK(px[0] <= 53);
        CHECK(px[1] == 0);
        device->destroy_texture(target.value());
    }

    device->destroy_shader(s_pat.value());
    device->destroy_shader(s_smp.value());
    device->destroy_shader(s_mrt.value());
    device->destroy_shader(s_acc.value());
    device->destroy_shader(s_acc1.value());
    device->destroy_shader(s_show.value());
    device->destroy_shader(s_solid.value());
}

TEST_CASE(
    "pipeline named textures run end-to-end through scene3d and reject unknown input params") {
    Scene scene;
    scene.files["shaders/gen.hlsl"] = R"(void fragment() {
    COLOR = float4(0.8, 0.2, 0.0, 1.0);
}
)";
    scene.files["shaders/use.hlsl"] = R"(void fragment() {
    COLOR = texture(buf, SCREEN_UV);
}
)";
    scene.files["fx/gen.material.json"] = R"({"format": 1,
        "shader": "shaders/gen.hlsl", "shader_type": "compositor"})";
    scene.files["fx/use.material.json"] = R"({"format": 1,
        "params": {"buf": {"type": "texture"}},
        "shader": "shaders/use.hlsl", "shader_type": "compositor"})";
    scene.files["named.pipeline.json"] = R"({
        "textures": [{"name": "mid", "format": "rgba16f", "scale": 0.5}],
        "effects": [
            {"name": "gen", "material": "fx/gen.material.json",
             "effect_callback_type": "post_opaque", "outputs": ["mid"]},
            {"name": "use", "material": "fx/use.material.json",
             "effect_callback_type": "post_transparent",
             "inputs": {"buf": "mid"}, "outputs": ["screen"]}
        ]
    })";
    scene.create("camera",
                 R"({"Transform3D": {"position": [0, 0, 3]},
                     "Camera3D": {"compositor": "named.pipeline.json"}})");
    scene.create("env", R"({"Environment3D": {"background_mode": "color",
                                              "background_color": [0, 0, 0, 1]}})");
    auto captured = canvas::capture(scene.world, scene.assets, {.scale = 0.125F});
    REQUIRE_MESSAGE(captured.ok(), (captured.ok() ? "" : captured.error().message));
    const auto center = pixel(captured.value().image, captured.value().image.width / 2,
                              captured.value().image.height / 2);
    CHECK(center[0] > 180);
    CHECK(center[1] > 30);
    CHECK(center[2] < 10);

    scene.files["bad.pipeline.json"] = R"({
        "textures": [{"name": "mid"}],
        "effects": [
            {"name": "gen", "material": "fx/gen.material.json", "outputs": ["mid"]},
            {"name": "use", "material": "fx/use.material.json",
             "inputs": {"nope": "mid"}, "outputs": ["screen"]}
        ]
    })";
    Scene bad;
    bad.files = scene.files;
    bad.create("camera",
               R"({"Transform3D": {"position": [0, 0, 3]},
                   "Camera3D": {"compositor": "bad.pipeline.json"}})");
    bad.create("env", R"({"Environment3D": {"background_mode": "color",
                                            "background_color": [0, 0, 0, 1]}})");
    const auto dev = render::create_null_device();
    const auto fake_shader = dev->create_shader(compiled(tint()));
    REQUIRE(fake_shader.ok());
    scene3d::Renderer renderer(*dev, nullptr);
    renderer.set_override_materials([&](const std::string& path,
                                        const std::map<std::string, json::Value>&,
                                        double) -> slash::Result<scene3d::OverrideMaterial> {
        scene3d::OverrideMaterial out;
        out.type = render::ShaderType::Compositor;
        out.shader = fake_shader.value();
        if (path == "fx/use.material.json") {
            out.textures[0].name = "buf";
        }
        return out;
    });
    const auto frame = renderer.prepare(bad.world, 64.0F, 64.0F, 1.0, {});
    (void)frame;
    CHECK(std::ranges::any_of(renderer.problems(), [](const scene3d::Problem& p) {
        return p.message.find("nope") != std::string::npos;
    }));
}

TEST_CASE("compositor fixes cover sparse MRT, discard targets, history alpha, SSR prime, "
          "read-only history, shader output bounds, and add_effects validation") {
    SUBCASE("sparse COLOR2 shader reports three outputs and leaves COLOR1 zeroed") {
        const render::CompiledShader sparse =
            compiled(render::ShaderSource{.path = "shaders/sparse_color2.hlsl",
                                          .code = R"(void fragment() {
    COLOR = float4(0.2, 0.4, 0.6, 1.0);
    COLOR2 = float4(0.9, 0.1, 0.3, 1.0);
}
)",
                                          .type = render::ShaderType::Compositor,
                                          .params = {}});
        CHECK(sparse.compositor_outputs == 3);
        CHECK_FALSE(sparse.spirv_fragment.empty());
        CHECK_FALSE(sparse.msl_fragment.empty());
        CHECK_FALSE(sparse.wgsl_fragment.empty());
        CHECK_FALSE(sparse.hlsl.empty());
        CHECK_FALSE(sparse.cpu_fragment.empty());

        const render::CompiledShader show_rgba =
            compiled(render::ShaderSource{.path = "shaders/show_rgba_sparse.hlsl",
                                          .code = R"(void fragment() {
    COLOR = texture(src, SCREEN_UV);
}
)",
                                          .type = render::ShaderType::Compositor,
                                          .params = {{.name = "src", .components = 0, .slot = 0}}});
        const auto device = render::create_software_device();
        auto s_sparse = device->create_shader(sparse);
        auto s_show = device->create_shader(show_rgba);
        auto target = device->create_texture({.width = 8, .height = 8, .render_target = true}, {});
        REQUIRE(s_sparse.ok());
        REQUIRE(s_show.ok());
        REQUIRE(target.ok());
        render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
        scene.effect_textures.push_back(
            {.name = "c1", .format = render::CompositorTextureFormat::Rgba16f});
        scene.effect_textures.push_back(
            {.name = "c2", .format = render::CompositorTextureFormat::Rgba16f});
        scene.effects.push_back({.shader = s_sparse.value(),
                                 .callback = render::EffectCallback::PostOpaque,
                                 .outputs = {-1, 0, 1, -2},
                                 .output_count = 3});
        scene.effects.push_back({.shader = s_show.value(),
                                 .callback = render::EffectCallback::PostTransparent,
                                 .named_textures = {0, -1, -1, -1},
                                 .outputs = {-1, -2, -2, -2},
                                 .output_count = 1});
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device->end_frame().ok());
        const auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        const auto px = pixel(img.value(), 4, 4);
        const std::size_t off = ((std::size_t{4} * img.value().width) + 4) * 4;
        CHECK(px[0] == 0);
        CHECK(px[1] == 0);
        CHECK(px[2] == 0);
        CHECK(img.value().pixels[off + 3] == 0);
        device->destroy_texture(target.value());
        device->destroy_shader(s_sparse.value());
        device->destroy_shader(s_show.value());
    }

    SUBCASE("check_compiled_shader rejects compositor_outputs outside 1..4") {
        const auto check_on = [&](render::RenderDevice& device) {
            render::CompiledShader zero = compiled(tint());
            zero.compositor_outputs = 0;
            CHECK_FALSE(device.create_shader(zero).ok());
            render::CompiledShader five = compiled(tint());
            five.compositor_outputs = 5;
            CHECK_FALSE(device.create_shader(five).ok());
        };
        const auto sw = render::create_software_device();
        check_on(*sw);
        const auto null_dev = render::create_null_device();
        check_on(*null_dev);
    }

    SUBCASE("discard clears named targets and preserves screen in slot 1") {
        const render::CompiledShader discard_left =
            compiled(render::ShaderSource{.path = "shaders/discard_left_mrt.hlsl",
                                          .code = R"(void fragment() {
    if (SCREEN_UV.x < 0.5) {
        discard;
    }
    COLOR = float4(0.9, 0.2, 0.1, 1.0);
    COLOR1 = float4(0.1, 0.9, 0.2, 1.0);
}
)",
                                          .type = render::ShaderType::Compositor,
                                          .params = {}});
        const render::CompiledShader discard_named_only =
            compiled(render::ShaderSource{.path = "shaders/discard_named_only.hlsl",
                                          .code = R"(void fragment() {
    if (SCREEN_UV.x < 0.5) {
        discard;
    }
    COLOR = float4(0.8, 0.5, 0.1, 1.0);
}
)",
                                          .type = render::ShaderType::Compositor,
                                          .params = {}});
        const render::CompiledShader show_named =
            compiled(render::ShaderSource{.path = "shaders/show_named_discard.hlsl",
                                          .code = R"(void fragment() {
    COLOR = texture(src, SCREEN_UV);
}
)",
                                          .type = render::ShaderType::Compositor,
                                          .params = {{.name = "src", .components = 0, .slot = 0}}});

        const auto device = render::create_software_device();
        auto s_mrt = device->create_shader(discard_left);
        auto s_only = device->create_shader(discard_named_only);
        auto s_show = device->create_shader(show_named);
        auto target = device->create_texture({.width = 8, .height = 8, .render_target = true}, {});
        REQUIRE(s_mrt.ok());
        REQUIRE(s_only.ok());
        REQUIRE(s_show.ok());
        REQUIRE(target.ok());

        render::Scene3D named0 = lit_scene(render::RenderMethod::ForwardPlus);
        named0.sky.kind = render::SkyKind::Color;
        named0.sky.color = {0.0F, 0.0F, 1.0F};
        named0.post.tonemapper = render::Tonemapper::Linear;
        named0.effect_textures.push_back(
            {.name = "mask", .format = render::CompositorTextureFormat::Rgba16f});
        named0.effects.push_back({.shader = s_only.value(),
                                  .callback = render::EffectCallback::PostSky,
                                  .outputs = {0, -2, -2, -2},
                                  .output_count = 1});
        named0.effects.push_back({.shader = s_show.value(),
                                  .callback = render::EffectCallback::PostTransparent,
                                  .named_textures = {0, -1, -1, -1},
                                  .outputs = {-1, -2, -2, -2},
                                  .output_count = 1});
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = named0}).ok());
        REQUIRE(device->end_frame().ok());
        const auto named0_img = device->read_texture(target.value());
        REQUIRE(named0_img.ok());
        const auto left_mask = pixel(named0_img.value(), 1, 4);
        const auto right_mask = pixel(named0_img.value(), 6, 4);
        CHECK(left_mask[0] == 0);
        CHECK(left_mask[1] == 0);
        CHECK(left_mask[2] == 0);
        CHECK(right_mask[0] > 180);

        render::Scene3D screen1 = lit_scene(render::RenderMethod::ForwardPlus);
        screen1.sky.kind = render::SkyKind::Color;
        screen1.sky.color = {0.0F, 0.0F, 1.0F};
        screen1.post.tonemapper = render::Tonemapper::Linear;
        screen1.effect_textures.push_back(
            {.name = "mid", .format = render::CompositorTextureFormat::Rgba16f});
        screen1.effects.push_back({.shader = s_mrt.value(),
                                   .callback = render::EffectCallback::PostSky,
                                   .outputs = {0, -1, -2, -2},
                                   .output_count = 2});
        REQUIRE(
            device->begin_frame({.target = target.value(), .clear = {}, .scene = screen1}).ok());
        REQUIRE(device->end_frame().ok());
        const auto screen1_img = device->read_texture(target.value());
        REQUIRE(screen1_img.ok());
        const auto left_screen = pixel(screen1_img.value(), 1, 4);
        const auto right_screen = pixel(screen1_img.value(), 6, 4);
        CHECK(left_screen[0] == 0);
        CHECK(left_screen[2] > 200);
        CHECK(right_screen[1] > 200);

        device->destroy_texture(target.value());
        device->destroy_shader(s_mrt.value());
        device->destroy_shader(s_only.value());
        device->destroy_shader(s_show.value());
    }

    SUBCASE("uninitialized R8, R16f, and Rg16f history textures read alpha 1 on frame 1") {
        const render::CompiledShader show_alpha = compiled(
            render::ShaderSource{.path = "shaders/show_hist_alpha.hlsl",
                                 .code = R"(void fragment() {
    float4 h = texture(hist, SCREEN_UV);
    COLOR = float4(h.r, h.g, h.a, 1.0);
}
)",
                                 .type = render::ShaderType::Compositor,
                                 .params = {{.name = "hist", .components = 0, .slot = 0}}});
        const auto device = render::create_software_device();
        auto s_alpha = device->create_shader(show_alpha);
        REQUIRE(s_alpha.ok());
        for (const auto fmt :
             {render::CompositorTextureFormat::R8, render::CompositorTextureFormat::R16f,
              render::CompositorTextureFormat::Rg16f}) {
            CAPTURE(static_cast<int>(fmt));
            auto target =
                device->create_texture({.width = 8, .height = 8, .render_target = true}, {});
            REQUIRE(target.ok());
            render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
            scene.effect_textures.push_back({.name = "hist", .format = fmt, .history = true});
            scene.effects.push_back({.shader = s_alpha.value(),
                                     .callback = render::EffectCallback::PostTransparent,
                                     .named_textures = {0, -1, -1, -1},
                                     .outputs = {-1, -2, -2, -2},
                                     .output_count = 1});
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
            REQUIRE(device->end_frame().ok());
            const auto img = device->read_texture(target.value());
            REQUIRE(img.ok());
            const auto px = pixel(img.value(), 4, 4);
            CHECK(px[0] == 0);
            CHECK(px[1] == 0);
            CHECK(px[2] == 255);
            device->destroy_texture(target.value());
        }
        device->destroy_shader(s_alpha.value());
    }

    SUBCASE("non-finite unorm8 output and sample coordinates are safely clamped to zero") {
        const render::CompiledShader non_finite =
            compiled(render::ShaderSource{.path = "shaders/non_finite_unorm8.hlsl",
                                          .code = R"(void fragment() {
    float nan_val = p.x / p.y;
    COLOR = float4(nan_val, 0.5, 0.25, 1.0);
}
)",
                                          .type = render::ShaderType::Compositor,
                                          .params = {{.name = "p", .components = 4, .slot = 0}}});
        const render::CompiledShader show_src =
            compiled(render::ShaderSource{.path = "shaders/show_non_finite_src.hlsl",
                                          .code = R"(void fragment() {
    float nan_uv = p.x / p.y;
    COLOR = texture(src, float2(nan_uv, nan_uv));
}
)",
                                          .type = render::ShaderType::Compositor,
                                          .params = {{.name = "src", .components = 0, .slot = 0},
                                                     {.name = "p", .components = 4, .slot = 0}}});
        const auto device = render::create_software_device();
        auto s_nan = device->create_shader(non_finite);
        auto s_show = device->create_shader(show_src);
        auto target = device->create_texture({.width = 8, .height = 8, .render_target = true}, {});
        REQUIRE(s_nan.ok());
        REQUIRE(s_show.ok());
        REQUIRE(target.ok());
        render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
        scene.post.tonemapper = render::Tonemapper::Linear;
        scene.effect_textures.push_back(
            {.name = "u8", .format = render::CompositorTextureFormat::Rgba8});
        scene.effects.push_back({.shader = s_nan.value(),
                                 .callback = render::EffectCallback::PostOpaque,
                                 .outputs = {0, -2, -2, -2},
                                 .output_count = 1});
        scene.effects.push_back({.shader = s_show.value(),
                                 .callback = render::EffectCallback::PostTransparent,
                                 .named_textures = {0, -1, -1, -1},
                                 .outputs = {-1, -2, -2, -2},
                                 .output_count = 1});
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
        REQUIRE(device->end_frame().ok());
        const auto img = device->read_texture(target.value());
        REQUIRE(img.ok());
        const auto px = pixel(img.value(), 4, 4);
        CHECK(px[0] == 0);
        CHECK(px[1] >= 184);
        CHECK(px[1] <= 192);
        device->destroy_texture(target.value());
        device->destroy_shader(s_nan.value());
        device->destroy_shader(s_show.value());
    }

    SUBCASE("SSR prime pass does not double-accumulate compositor history on frame 1") {
        const render::CompiledShader accum = compiled(
            render::ShaderSource{.path = "shaders/ssr_hist_accum.hlsl",
                                 .code = R"(void fragment() {
    float4 prev = texture(hist, SCREEN_UV);
    float4 next = float4(prev.r + 0.1, 0.0, 0.0, 1.0);
    COLOR = next;
    COLOR1 = next;
}
)",
                                 .type = render::ShaderType::Compositor,
                                 .params = {{.name = "hist", .components = 0, .slot = 0}}});
        const auto device = render::create_software_device();
        auto s_accum = device->create_shader(accum);
        auto target = device->create_texture({.width = 8, .height = 8, .render_target = true}, {});
        REQUIRE(s_accum.ok());
        REQUIRE(target.ok());

        render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
        scene.ssr.enabled = true;
        scene.ssr.max_steps = 8;
        scene.post.tonemapper = render::Tonemapper::Linear;
        scene.effect_textures.push_back(
            {.name = "hist", .format = render::CompositorTextureFormat::Rgba16f, .history = true});
        scene.effects.push_back({.shader = s_accum.value(),
                                 .callback = render::EffectCallback::PostTransparent,
                                 .named_textures = {0, -1, -1, -1},
                                 .outputs = {-1, 0, -2, -2},
                                 .output_count = 2});
        const auto run_once = [&] {
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
            REQUIRE(device->end_frame().ok());
            const auto img = device->read_texture(target.value());
            REQUIRE(img.ok());
            return pixel(img.value(), 4, 4)[0];
        };
        const int f1 = run_once();
        const int f2 = run_once();
        CHECK(f1 >= 86);
        CHECK(f1 <= 92);
        CHECK(f2 >= 121);
        CHECK(f2 <= 127);
        device->destroy_texture(target.value());
        device->destroy_shader(s_accum.value());
    }

    SUBCASE("read-only history frame does not flip front buffer") {
        const render::CompiledShader write_hist =
            compiled(render::ShaderSource{.path = "shaders/write_hist_ro.hlsl",
                                          .code = R"(void fragment() {
    COLOR = float4(0.6, 0.0, 0.0, 1.0);
}
)",
                                          .type = render::ShaderType::Compositor,
                                          .params = {}});
        const render::CompiledShader read_hist = compiled(
            render::ShaderSource{.path = "shaders/read_hist_ro.hlsl",
                                 .code = R"(void fragment() {
    COLOR = texture(hist, SCREEN_UV);
}
)",
                                 .type = render::ShaderType::Compositor,
                                 .params = {{.name = "hist", .components = 0, .slot = 0}}});
        const auto device = render::create_software_device();
        auto s_write = device->create_shader(write_hist);
        auto s_read = device->create_shader(read_hist);
        auto target = device->create_texture({.width = 8, .height = 8, .render_target = true}, {});
        REQUIRE(s_write.ok());
        REQUIRE(s_read.ok());
        REQUIRE(target.ok());

        render::Scene3D write_scene = lit_scene(render::RenderMethod::ForwardPlus);
        write_scene.effect_textures.push_back(
            {.name = "hist", .format = render::CompositorTextureFormat::Rgba16f, .history = true});
        write_scene.effects.push_back({.shader = s_write.value(),
                                       .callback = render::EffectCallback::PostTransparent,
                                       .outputs = {0, -2, -2, -2},
                                       .output_count = 1});
        REQUIRE(device->begin_frame({.target = target.value(), .clear = {}, .scene = write_scene})
                    .ok());
        REQUIRE(device->end_frame().ok());

        render::Scene3D read_scene = lit_scene(render::RenderMethod::ForwardPlus);
        read_scene.effect_textures.push_back(
            {.name = "hist", .format = render::CompositorTextureFormat::Rgba16f, .history = true});
        read_scene.effects.push_back({.shader = s_read.value(),
                                      .callback = render::EffectCallback::PostTransparent,
                                      .named_textures = {0, -1, -1, -1},
                                      .outputs = {-1, -2, -2, -2},
                                      .output_count = 1});
        const auto read_once = [&] {
            REQUIRE(
                device->begin_frame({.target = target.value(), .clear = {}, .scene = read_scene})
                    .ok());
            REQUIRE(device->end_frame().ok());
            const auto img = device->read_texture(target.value());
            REQUIRE(img.ok());
            return pixel(img.value(), 4, 4)[0];
        };
        const int r1 = read_once();
        const int r2 = read_once();
        CHECK(r1 >= 145);
        CHECK(r2 == r1);
        device->destroy_texture(target.value());
        device->destroy_shader(s_write.value());
        device->destroy_shader(s_read.value());
    }

    SUBCASE("scene3d add_effects validates output count, code edits, and skipped writers") {
        Scene scene;
        scene.files["fx/mismatch.pipeline.json"] = R"({
            "textures": [{"name": "a"}],
            "effects": [
                {"name": "bad_cnt", "material": "fx/mrt2.material.json", "outputs": ["a"]},
                {"name": "ok_screen", "material": "fx/one.material.json", "outputs": ["screen"]}
            ]
        })";
        scene.files["fx/code_edits.pipeline.json"] = R"({
            "textures": [
                {"name": "a"}, {"name": "b"}, {"name": "half", "scale": 0.5},
                {"name": "near_half", "scale": 0.4999995}
            ],
            "effects": [
                {"name": "disable_w", "material": "fx/one.material.json", "outputs": ["a"],
                 "code": "rg_sp03_disable"},
                {"name": "reader_dropped", "material": "fx/use.material.json",
                 "inputs": {"buf": "a"}, "outputs": ["screen"]},
                {"name": "dup_out", "material": "fx/mrt2.material.json", "outputs": ["b", "screen"],
                 "code": "rg_sp03_dup"},
                {"name": "incompat_out", "material": "fx/mrt2.material.json",
                 "outputs": ["b", "screen"], "code": "rg_sp03_incompat"},
                {"name": "near_scale", "material": "fx/mrt2.material.json",
                 "outputs": ["b", "screen"], "code": "rg_sp03_near_scale"},
                {"name": "self_rw", "material": "fx/use.material.json",
                 "inputs": {"buf": "b"}, "outputs": ["screen"], "code": "rg_sp03_self_rw"},
                {"name": "survivor", "material": "fx/one.material.json", "outputs": ["screen"]}
            ]
        })";
        scene3d::add_compositor_code(
            "rg_sp03_disable",
            [](const world::World&, scene3d::PipelineEffect& e) { e.enabled = false; });
        scene3d::add_compositor_code(
            "rg_sp03_dup",
            [](const world::World&, scene3d::PipelineEffect& e) { e.outputs = {"b", "b"}; });
        scene3d::add_compositor_code("rg_sp03_incompat",
                                     [](const world::World&, scene3d::PipelineEffect& e) {
                                         e.outputs = {"screen", "half"};
                                     });
        scene3d::add_compositor_code("rg_sp03_near_scale",
                                     [](const world::World&, scene3d::PipelineEffect& e) {
                                         e.outputs = {"half", "near_half"};
                                     });
        scene3d::add_compositor_code(
            "rg_sp03_self_rw",
            [](const world::World&, scene3d::PipelineEffect& e) { e.outputs = {"b"}; });

        const auto dev = render::create_null_device();
        const auto target = dev->create_texture({.width = 8, .height = 8, .render_target = true});
        const auto s1 = dev->create_shader(compiled(tint()));
        const auto s2 = dev->create_shader(compiled(render::ShaderSource{
            .path = "shaders/add_effects_mrt2.hlsl",
            .code =
                R"(void fragment() { COLOR = float4(1.0, 0.0, 0.0, 1.0); COLOR1 = float4(0.0, 1.0, 0.0, 1.0); })",
            .type = render::ShaderType::Compositor,
            .params = {}}));
        REQUIRE(target.ok());
        REQUIRE(s1.ok());
        REQUIRE(s2.ok());

        const auto run_prepare = [&](const char* pipeline_path) {
            Scene test_scene;
            test_scene.files = scene.files;
            test_scene.create("camera", std::string(R"({"Transform3D": {"position": [0, 0, 3]},
                "Camera3D": {"compositor": ")") +
                                            pipeline_path + R"("}})");
            test_scene.create("env", R"({"Environment3D": {"background_mode": "color",
                "background_color": [0, 0, 0, 1]}})");
            scene3d::Renderer renderer(*dev, nullptr);
            renderer.set_override_materials(
                [&](const std::string& path, const std::map<std::string, json::Value>&,
                    double) -> slash::Result<scene3d::OverrideMaterial> {
                    scene3d::OverrideMaterial out;
                    out.type = render::ShaderType::Compositor;
                    out.shader = path == "fx/mrt2.material.json" ? s2.value() : s1.value();
                    out.compositor_outputs = path == "fx/mrt2.material.json" ? 2 : 1;
                    if (path == "fx/use.material.json") {
                        out.textures[0].name = "buf";
                    }
                    return out;
                });
            auto frame = renderer.prepare(test_scene.world, 64.0F, 64.0F, 1.0, {});
            REQUIRE(frame.has_value());
            return std::pair{frame->scene, renderer.problems()};
        };

        const auto [mismatch_scene, mismatch_problems] = run_prepare("fx/mismatch.pipeline.json");
        CHECK(mismatch_scene.effects.size() == 1);
        CHECK(std::ranges::any_of(mismatch_problems, [](const scene3d::Problem& p) {
            return p.message.find("bad_cnt") != std::string::npos &&
                   p.message.find("writes 2") != std::string::npos;
        }));
        auto began_mismatch =
            dev->begin_frame({.target = target.value(), .clear = {}, .scene = mismatch_scene});
        CHECK(began_mismatch.ok());
        if (began_mismatch.ok()) {
            (void)dev->end_frame();
        }

        const auto [edits_scene, edits_problems] = run_prepare("fx/code_edits.pipeline.json");
        CHECK(edits_scene.effects.size() == 1);
        const auto has_problem = [&](std::string_view effect_name) {
            return std::ranges::any_of(edits_problems, [&](const scene3d::Problem& p) {
                return p.message.find(effect_name) != std::string::npos;
            });
        };
        CHECK(has_problem("reader_dropped"));
        CHECK(has_problem("dup_out"));
        CHECK(has_problem("incompat_out"));
        CHECK(has_problem("near_scale"));
        CHECK(has_problem("self_rw"));
        auto began_edits =
            dev->begin_frame({.target = target.value(), .clear = {}, .scene = edits_scene});
        CHECK(began_edits.ok());
        if (began_edits.ok()) {
            (void)dev->end_frame();
        }

        scene3d::add_compositor_code("rg_sp03_disable", {});
        scene3d::add_compositor_code("rg_sp03_dup", {});
        scene3d::add_compositor_code("rg_sp03_incompat", {});
        scene3d::add_compositor_code("rg_sp03_near_scale", {});
        scene3d::add_compositor_code("rg_sp03_self_rw", {});
        dev->destroy_texture(target.value());
        dev->destroy_shader(s1.value());
        dev->destroy_shader(s2.value());
    }
}

TEST_CASE("GPU devices match software device for named sized textures, MRT, aliasing, "
          "history, and end-to-end pipeline files") {
    const auto devices = slash::test::hardware_devices();
    if (devices.empty()) {
        return;
    }

    const auto same_pixel = [](const render::Image& a, const render::Image& b, std::uint32_t x,
                               std::uint32_t y, int tol = 4) {
        const auto pa = pixel(a, x, y);
        const auto pb = pixel(b, x, y);
        const std::size_t off = ((std::size_t{y} * a.width) + x) * 4;
        const int aa = a.pixels[off + 3];
        const int ab = b.pixels[off + 3];
        return std::abs(pa[0] - pb[0]) <= tol && std::abs(pa[1] - pb[1]) <= tol &&
               std::abs(pa[2] - pb[2]) <= tol && std::abs(aa - ab) <= tol;
    };

    const auto same_image = [&](const render::Image& a, const render::Image& b, int tol = 4) {
        REQUIRE(a.width == b.width);
        REQUIRE(a.height == b.height);
        for (std::uint32_t y = 0; y < a.height; ++y) {
            for (std::uint32_t x = 0; x < a.width; ++x) {
                if (!same_pixel(a, b, x, y, tol)) {
                    const auto pa = pixel(a, x, y);
                    const auto pb = pixel(b, x, y);
                    CAPTURE(x);
                    CAPTURE(y);
                    CAPTURE(pa[0]);
                    CAPTURE(pa[1]);
                    CAPTURE(pa[2]);
                    CAPTURE(pb[0]);
                    CAPTURE(pb[1]);
                    CAPTURE(pb[2]);
                    return false;
                }
            }
        }
        return true;
    };

    const render::CompiledShader paint_quads =
        compiled(render::ShaderSource{.path = "shaders/gpu_paint_quads.hlsl",
                                      .code = R"(void fragment() {
    float r = SCREEN_UV.x < 0.5 ? 0.1 : 0.9;
    float g = SCREEN_UV.y < 0.5 ? 0.2 : 0.8;
    COLOR = float4(r, g, 0.3, 1.0);
}
)",
                                      .type = render::ShaderType::Compositor,
                                      .params = {}});
    const render::CompiledShader show_src =
        compiled(render::ShaderSource{.path = "shaders/gpu_show_src.hlsl",
                                      .code = R"(void fragment() {
    COLOR = texture(src, SCREEN_UV);
}
)",
                                      .type = render::ShaderType::Compositor,
                                      .params = {{.name = "src", .components = 0, .slot = 0}}});

    const auto sw = render::create_software_device();

    for (const auto& gpu : devices) {
        if (gpu->backend() == render::Backend::OpenGl ||
            gpu->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(render::backend_name(gpu->backend()));

        SUBCASE("half-res and fixed-size named textures match with linear and nearest filtering") {
            const auto run_case = [&](render::RenderDevice& dev, render::CompositorFilter filter,
                                      std::uint32_t fixed_w, std::uint32_t fixed_h, float scale) {
                auto s_paint = dev.create_shader(paint_quads);
                auto s_show = dev.create_shader(show_src);
                auto target =
                    dev.create_texture({.width = 16, .height = 16, .render_target = true}, {});
                REQUIRE(s_paint.ok());
                REQUIRE(s_show.ok());
                REQUIRE(target.ok());
                render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
                scene.post.tonemapper = render::Tonemapper::Linear;
                scene.effect_textures.push_back({.name = "small",
                                                 .format = render::CompositorTextureFormat::Rgba16f,
                                                 .filter = filter,
                                                 .scale = scale,
                                                 .width = fixed_w,
                                                 .height = fixed_h});
                scene.effects.push_back({.shader = s_paint.value(),
                                         .callback = render::EffectCallback::PostOpaque,
                                         .outputs = {0, -2, -2, -2},
                                         .output_count = 1});
                scene.effects.push_back({.shader = s_show.value(),
                                         .callback = render::EffectCallback::PostTransparent,
                                         .named_textures = {0, -1, -1, -1},
                                         .outputs = {-1, -2, -2, -2},
                                         .output_count = 1});
                REQUIRE(
                    dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
                REQUIRE(dev.end_frame().ok());
                const auto img = dev.read_texture(target.value());
                REQUIRE(img.ok());
                dev.destroy_texture(target.value());
                dev.destroy_shader(s_paint.value());
                dev.destroy_shader(s_show.value());
                return img.value();
            };

            for (const auto filter :
                 {render::CompositorFilter::Linear, render::CompositorFilter::Nearest}) {
                const auto sw_half = run_case(*sw, filter, 0, 0, 0.5F);
                const auto gpu_half = run_case(*gpu, filter, 0, 0, 0.5F);
                CHECK(same_image(sw_half, gpu_half));

                const auto sw_fixed = run_case(*sw, filter, 4, 4, 1.0F);
                const auto gpu_fixed = run_case(*gpu, filter, 4, 4, 1.0F);
                CHECK(same_image(sw_fixed, gpu_fixed));
            }
        }

        SUBCASE("MRT 3-output mixed formats, sparse COLOR2, and discard match software device") {
            const render::CompiledShader mrt3 =
                compiled(render::ShaderSource{.path = "shaders/gpu_mrt3_mixed.hlsl",
                                              .code = R"(void fragment() {
    COLOR = float4(0.8, 0.1, 0.2, 1.0);
    COLOR1 = float4(0.35, 0.0, 0.0, 1.0);
    COLOR2 = float4(0.1, 0.7, 0.5, 1.0);
}
)",
                                              .type = render::ShaderType::Compositor,
                                              .params = {}});
            const render::CompiledShader combine3 = compiled(
                render::ShaderSource{.path = "shaders/gpu_combine3.hlsl",
                                     .code = R"(void fragment() {
    float4 a = texture(ta, SCREEN_UV);
    float4 b = texture(tb, SCREEN_UV);
    float4 c = texture(tc, SCREEN_UV);
    COLOR = float4(a.r * 0.5 + b.r, c.g, a.b + b.a * 0.25, 1.0);
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "ta", .components = 0, .slot = 0},
                                                {.name = "tb", .components = 0, .slot = 1},
                                                {.name = "tc", .components = 0, .slot = 2}}});
            const render::CompiledShader sparse_c2 =
                compiled(render::ShaderSource{.path = "shaders/gpu_sparse_c2.hlsl",
                                              .code = R"(void fragment() {
    COLOR = float4(0.1, 0.2, 0.3, 1.0);
    COLOR2 = float4(0.9, 0.4, 0.2, 1.0);
}
)",
                                              .type = render::ShaderType::Compositor,
                                              .params = {}});
            const render::CompiledShader discard_mrt =
                compiled(render::ShaderSource{.path = "shaders/gpu_discard_mrt.hlsl",
                                              .code = R"(void fragment() {
    if (SCREEN_UV.x < 0.5) {
        discard;
    }
    COLOR = float4(0.9, 0.2, 0.1, 1.0);
    COLOR1 = float4(0.1, 0.9, 0.2, 1.0);
}
)",
                                              .type = render::ShaderType::Compositor,
                                              .params = {}});

            const auto run_mrt3 = [&](render::RenderDevice& dev) {
                auto s_mrt3 = dev.create_shader(mrt3);
                auto s_comb = dev.create_shader(combine3);
                auto target =
                    dev.create_texture({.width = 16, .height = 16, .render_target = true}, {});
                REQUIRE(s_mrt3.ok());
                REQUIRE(s_comb.ok());
                REQUIRE(target.ok());
                render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
                scene.post.tonemapper = render::Tonemapper::Linear;
                scene.effect_textures.push_back(
                    {.name = "a", .format = render::CompositorTextureFormat::Rgba16f});
                scene.effect_textures.push_back(
                    {.name = "b", .format = render::CompositorTextureFormat::R16f});
                scene.effect_textures.push_back(
                    {.name = "c", .format = render::CompositorTextureFormat::Rgba8});
                scene.effects.push_back({.shader = s_mrt3.value(),
                                         .callback = render::EffectCallback::PostOpaque,
                                         .outputs = {0, 1, 2, -2},
                                         .output_count = 3});
                scene.effects.push_back({.shader = s_comb.value(),
                                         .callback = render::EffectCallback::PostTransparent,
                                         .named_textures = {0, 1, 2, -1},
                                         .outputs = {-1, -2, -2, -2},
                                         .output_count = 1});
                REQUIRE(
                    dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
                REQUIRE(dev.end_frame().ok());
                const auto img = dev.read_texture(target.value());
                REQUIRE(img.ok());
                dev.destroy_texture(target.value());
                dev.destroy_shader(s_mrt3.value());
                dev.destroy_shader(s_comb.value());
                return img.value();
            };

            CHECK(same_image(run_mrt3(*sw), run_mrt3(*gpu)));

            const auto run_sparse = [&](render::RenderDevice& dev) {
                auto s_sp = dev.create_shader(sparse_c2);
                auto s_show = dev.create_shader(show_src);
                auto target =
                    dev.create_texture({.width = 8, .height = 8, .render_target = true}, {});
                REQUIRE(s_sp.ok());
                REQUIRE(s_show.ok());
                REQUIRE(target.ok());
                render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
                scene.post.tonemapper = render::Tonemapper::Linear;
                scene.effect_textures.push_back(
                    {.name = "c1", .format = render::CompositorTextureFormat::Rgba16f});
                scene.effect_textures.push_back(
                    {.name = "c2", .format = render::CompositorTextureFormat::Rgba16f});
                scene.effects.push_back({.shader = s_sp.value(),
                                         .callback = render::EffectCallback::PostOpaque,
                                         .outputs = {-1, 0, 1, -2},
                                         .output_count = 3});
                scene.effects.push_back({.shader = s_show.value(),
                                         .callback = render::EffectCallback::PostTransparent,
                                         .named_textures = {0, -1, -1, -1},
                                         .outputs = {-1, -2, -2, -2},
                                         .output_count = 1});
                REQUIRE(
                    dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
                REQUIRE(dev.end_frame().ok());
                const auto img = dev.read_texture(target.value());
                REQUIRE(img.ok());
                dev.destroy_texture(target.value());
                dev.destroy_shader(s_sp.value());
                dev.destroy_shader(s_show.value());
                return img.value();
            };
            const auto gpu_sparse = run_sparse(*gpu);
            CHECK(same_image(run_sparse(*sw), gpu_sparse));
            CHECK(pixel(gpu_sparse, 4, 4)[0] == 0);
            CHECK(pixel(gpu_sparse, 4, 4)[1] == 0);
            CHECK(pixel(gpu_sparse, 4, 4)[2] == 0);

            const auto run_discard = [&](render::RenderDevice& dev) {
                auto s_dis = dev.create_shader(discard_mrt);
                auto s_show = dev.create_shader(show_src);
                auto target =
                    dev.create_texture({.width = 8, .height = 8, .render_target = true}, {});
                REQUIRE(s_dis.ok());
                REQUIRE(s_show.ok());
                REQUIRE(target.ok());
                render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
                scene.sky.kind = render::SkyKind::Color;
                scene.sky.color = {0.0F, 0.0F, 1.0F};
                scene.post.tonemapper = render::Tonemapper::Linear;
                scene.effect_textures.push_back(
                    {.name = "mid", .format = render::CompositorTextureFormat::Rgba16f});
                scene.effects.push_back({.shader = s_dis.value(),
                                         .callback = render::EffectCallback::PostSky,
                                         .outputs = {0, -1, -2, -2},
                                         .output_count = 2});
                REQUIRE(
                    dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
                REQUIRE(dev.end_frame().ok());
                const auto screen_img = dev.read_texture(target.value());
                REQUIRE(screen_img.ok());

                scene.effects.push_back({.shader = s_show.value(),
                                         .callback = render::EffectCallback::PostTransparent,
                                         .named_textures = {0, -1, -1, -1},
                                         .outputs = {-1, -2, -2, -2},
                                         .output_count = 1});
                REQUIRE(
                    dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
                REQUIRE(dev.end_frame().ok());
                const auto named_img = dev.read_texture(target.value());
                REQUIRE(named_img.ok());
                dev.destroy_texture(target.value());
                dev.destroy_shader(s_dis.value());
                dev.destroy_shader(s_show.value());
                return std::pair{screen_img.value(), named_img.value()};
            };
            const auto [sw_disc_screen, sw_disc_named] = run_discard(*sw);
            const auto [gpu_disc_screen, gpu_disc_named] = run_discard(*gpu);
            CHECK(same_image(sw_disc_screen, gpu_disc_screen));
            CHECK(same_image(sw_disc_named, gpu_disc_named));
        }

        SUBCASE("cross-callback passing, transient aliasing, dead-pass culling, and post_tonemap "
                "isolation with glow") {
            const render::CompiledShader write_c = compiled(
                render::ShaderSource{.path = "shaders/gpu_write_c.hlsl",
                                     .code = R"(void fragment() {
    COLOR = p;
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "p", .components = 4, .slot = 0}}});
            const render::CompiledShader tint_from = compiled(
                render::ShaderSource{.path = "shaders/gpu_tint_from.hlsl",
                                     .code = R"(void fragment() {
    COLOR = COLOR + texture(src, SCREEN_UV);
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "src", .components = 0, .slot = 0}}});

            const auto run_cross = [&](render::RenderDevice& dev, bool with_glow_tonemap) {
                auto s_write = dev.create_shader(write_c);
                auto s_show = dev.create_shader(show_src);
                auto s_tint = dev.create_shader(tint_from);
                auto target =
                    dev.create_texture({.width = 16, .height = 16, .render_target = true}, {});
                REQUIRE(s_write.ok());
                REQUIRE(s_show.ok());
                REQUIRE(s_tint.ok());
                REQUIRE(target.ok());
                render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
                scene.post.tonemapper = render::Tonemapper::Linear;
                if (with_glow_tonemap) {
                    scene.post.glow = true;
                }
                scene.effect_textures.push_back(
                    {.name = "a", .format = render::CompositorTextureFormat::Rgba16f});
                scene.effect_textures.push_back(
                    {.name = "b", .format = render::CompositorTextureFormat::Rgba16f});
                scene.effect_textures.push_back(
                    {.name = "dead", .format = render::CompositorTextureFormat::Rgba16f});

                render::CompositorEffect3D dead_pass{.shader = s_write.value(),
                                                     .callback = render::EffectCallback::PostOpaque,
                                                     .outputs = {2, -2, -2, -2},
                                                     .output_count = 1};
                dead_pass.constants[0] = {1.0F, 1.0F, 1.0F, 1.0F};
                render::CompositorEffect3D w_a{.shader = s_write.value(),
                                               .callback = render::EffectCallback::PostOpaque,
                                               .outputs = {0, -2, -2, -2},
                                               .output_count = 1};
                w_a.constants[0] = {0.2F, 0.0F, 0.0F, 1.0F};
                const render::CompositorEffect3D use_a{.shader = s_show.value(),
                                                       .callback =
                                                           render::EffectCallback::PostTransparent,
                                                       .named_textures = {0, -1, -1, -1},
                                                       .outputs = {-1, -2, -2, -2},
                                                       .output_count = 1};
                render::CompositorEffect3D w_b{.shader = s_write.value(),
                                               .callback = render::EffectCallback::PostTransparent,
                                               .outputs = {1, -2, -2, -2},
                                               .output_count = 1};
                w_b.constants[0] = {0.0F, 0.4F, 0.1F, 1.0F};
                const render::CompositorEffect3D use_b{
                    .shader = s_tint.value(),
                    .callback = with_glow_tonemap ? render::EffectCallback::PostTonemap
                                                  : render::EffectCallback::PostUpscale,
                    .named_textures = {1, -1, -1, -1},
                    .outputs = {-1, -2, -2, -2},
                    .output_count = 1};

                scene.effects = {dead_pass, w_a, use_a, w_b, use_b};
                REQUIRE(
                    dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
                REQUIRE(dev.end_frame().ok());
                const render::Stats stats = dev.stats();
                const auto img = dev.read_texture(target.value());
                REQUIRE(img.ok());
                dev.destroy_texture(target.value());
                dev.destroy_shader(s_write.value());
                dev.destroy_shader(s_show.value());
                dev.destroy_shader(s_tint.value());
                return std::pair{img.value(), stats};
            };

            const auto [sw_up, sw_up_stats] = run_cross(*sw, false);
            const auto [gpu_up, gpu_up_stats] = run_cross(*gpu, false);
            CHECK(same_image(sw_up, gpu_up));
            CHECK(gpu_up_stats.graph_culled > 0);
            CHECK(gpu_up_stats.transient_allocated_bytes < gpu_up_stats.transient_bytes);
            CHECK(sw_up_stats.graph_culled > 0);

            const auto [sw_tm, sw_tm_stats] = run_cross(*sw, true);
            const auto [gpu_tm, gpu_tm_stats] = run_cross(*gpu, true);
            CHECK(same_image(sw_tm, gpu_tm));
            CHECK(gpu_tm_stats.graph_culled > 0);
            CHECK(gpu_tm_stats.transient_allocated_bytes < gpu_tm_stats.transient_bytes);
        }

        SUBCASE("history accumulation, frame 1 alpha, read-only no-flip, resize/format reset, "
                "disable cleanup, destroy_texture, and multi-target isolation") {
            const render::CompiledShader accum = compiled(
                render::ShaderSource{.path = "shaders/gpu_hist_accum.hlsl",
                                     .code = R"(void fragment() {
    float4 prev = texture(hist, SCREEN_UV);
    float4 next = float4(prev.r + 0.1, 0.0, 0.0, 1.0);
    COLOR = next;
    COLOR1 = next;
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "hist", .components = 0, .slot = 0}}});
            const render::CompiledShader show_alpha = compiled(
                render::ShaderSource{.path = "shaders/gpu_hist_alpha.hlsl",
                                     .code = R"(void fragment() {
    float4 h = texture(hist, SCREEN_UV);
    COLOR = float4(h.r, h.g, h.a, 1.0);
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "hist", .components = 0, .slot = 0}}});

            auto s_alpha_gpu = gpu->create_shader(show_alpha);
            auto s_alpha_sw = sw->create_shader(show_alpha);
            REQUIRE(s_alpha_gpu.ok());
            REQUIRE(s_alpha_sw.ok());
            for (const auto fmt :
                 {render::CompositorTextureFormat::R8, render::CompositorTextureFormat::R16f,
                  render::CompositorTextureFormat::Rg16f}) {
                CAPTURE(static_cast<int>(fmt));
                auto tg = gpu->create_texture({.width = 8, .height = 8, .render_target = true}, {});
                auto ts = sw->create_texture({.width = 8, .height = 8, .render_target = true}, {});
                REQUIRE(tg.ok());
                REQUIRE(ts.ok());
                render::Scene3D sg = lit_scene(render::RenderMethod::ForwardPlus);
                sg.effect_textures.push_back({.name = "hist", .format = fmt, .history = true});
                sg.effects.push_back({.shader = s_alpha_gpu.value(),
                                      .callback = render::EffectCallback::PostTransparent,
                                      .named_textures = {0, -1, -1, -1},
                                      .outputs = {-1, -2, -2, -2},
                                      .output_count = 1});
                render::Scene3D ss = sg;
                ss.effects[0].shader = s_alpha_sw.value();
                REQUIRE(gpu->begin_frame({.target = tg.value(), .clear = {}, .scene = sg}).ok());
                REQUIRE(gpu->end_frame().ok());
                REQUIRE(sw->begin_frame({.target = ts.value(), .clear = {}, .scene = ss}).ok());
                REQUIRE(sw->end_frame().ok());
                const auto ig = gpu->read_texture(tg.value());
                const auto is = sw->read_texture(ts.value());
                REQUIRE(ig.ok());
                REQUIRE(is.ok());
                CHECK(same_pixel(is.value(), ig.value(), 4, 4, 2));
                CHECK(pixel(ig.value(), 4, 4)[0] == 0);
                CHECK(pixel(ig.value(), 4, 4)[1] == 0);
                CHECK(pixel(ig.value(), 4, 4)[2] == 255);
                gpu->destroy_texture(tg.value());
                sw->destroy_texture(ts.value());
            }
            gpu->destroy_shader(s_alpha_gpu.value());
            sw->destroy_shader(s_alpha_sw.value());

            auto s_accum_gpu = gpu->create_shader(accum);
            auto s_accum_sw = sw->create_shader(accum);
            auto s_show_gpu = gpu->create_shader(show_src);
            REQUIRE(s_accum_gpu.ok());
            REQUIRE(s_accum_sw.ok());
            REQUIRE(s_show_gpu.ok());

            auto t1 = gpu->create_texture({.width = 8, .height = 8, .render_target = true}, {});
            auto t2 = gpu->create_texture({.width = 8, .height = 8, .render_target = true}, {});
            auto ts = sw->create_texture({.width = 8, .height = 8, .render_target = true}, {});
            REQUIRE(t1.ok());
            REQUIRE(t2.ok());
            REQUIRE(ts.ok());

            render::Scene3D sg = lit_scene(render::RenderMethod::ForwardPlus);
            sg.post.tonemapper = render::Tonemapper::Linear;
            sg.effect_textures.push_back({.name = "hist",
                                          .format = render::CompositorTextureFormat::Rgba16f,
                                          .history = true});
            sg.effects.push_back({.shader = s_accum_gpu.value(),
                                  .callback = render::EffectCallback::PostTransparent,
                                  .named_textures = {0, -1, -1, -1},
                                  .outputs = {-1, 0, -2, -2},
                                  .output_count = 2});
            render::Scene3D ss = sg;
            ss.effects[0].shader = s_accum_sw.value();

            const auto step = [&](render::RenderDevice& dev, render::TextureId target,
                                  const render::Scene3D& scene) {
                const auto began = dev.begin_frame({.target = target, .clear = {}, .scene = scene});
                REQUIRE_MESSAGE(began.ok(), (began.ok() ? "" : began.error().message));
                REQUIRE(dev.end_frame().ok());
                const auto img = dev.read_texture(target);
                REQUIRE(img.ok());
                return pixel(img.value(), 4, 4)[0];
            };

            const int sw_f1 = step(*sw, ts.value(), ss);
            const int sw_f2 = step(*sw, ts.value(), ss);
            const int g1_f1 = step(*gpu, t1.value(), sg);
            const int g1_f2 = step(*gpu, t1.value(), sg);
            const int g2_f1 = step(*gpu, t2.value(), sg);
            CHECK(std::abs(g1_f1 - sw_f1) <= 3);
            CHECK(std::abs(g1_f2 - sw_f2) <= 3);
            CHECK(std::abs(g2_f1 - sw_f1) <= 3);

            render::Scene3D read_only = sg;
            read_only.effects[0] = {.shader = s_show_gpu.value(),
                                    .callback = render::EffectCallback::PostTransparent,
                                    .named_textures = {0, -1, -1, -1},
                                    .outputs = {-1, -2, -2, -2},
                                    .output_count = 1};
            const int ro1 = step(*gpu, t1.value(), read_only);
            const int ro2 = step(*gpu, t1.value(), read_only);
            CHECK(std::abs(ro1 - g1_f2) <= 3);
            CHECK(ro2 == ro1);

            const auto s_accum_only = gpu->create_shader(compiled(
                render::ShaderSource{.path = "shaders/gpu_hist_accum_only.hlsl",
                                     .code = R"(void fragment() {
    float4 prev = texture(hist, SCREEN_UV);
    COLOR = float4(prev.r + 0.1, 0.0, 0.0, 1.0);
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "hist", .components = 0, .slot = 0}}}));
            REQUIRE(s_accum_only.ok());
            sg.effect_textures[0].width = 12;
            sg.effect_textures[0].height = 12;
            sg.effects = {{.shader = s_accum_only.value(),
                           .callback = render::EffectCallback::PostOpaque,
                           .named_textures = {0, -1, -1, -1},
                           .outputs = {0, -2, -2, -2},
                           .output_count = 1},
                          {.shader = s_show_gpu.value(),
                           .callback = render::EffectCallback::PostTransparent,
                           .named_textures = {0, -1, -1, -1},
                           .outputs = {-1, -2, -2, -2},
                           .output_count = 1}};
            const int after_resize = step(*gpu, t1.value(), sg);
            CHECK(std::abs(after_resize - sw_f1) <= 3);

            sg.effect_textures[0].format = render::CompositorTextureFormat::Rgba8;
            const int after_fmt = step(*gpu, t1.value(), sg);
            CHECK(std::abs(after_fmt - sw_f1) <= 3);

            render::Scene3D disabled = lit_scene(render::RenderMethod::ForwardPlus);
            REQUIRE(gpu->begin_frame({.target = t1.value(), .clear = {}, .scene = disabled}).ok());
            REQUIRE(gpu->end_frame().ok());
            const int after_disable = step(*gpu, t1.value(), sg);
            CHECK(std::abs(after_disable - sw_f1) <= 3);

            sg.ssr.enabled = true;
            sg.ssr.max_steps = 8;
            const int ssr_f1 = step(*gpu, t2.value(), sg);
            const int ssr_f2 = step(*gpu, t2.value(), sg);
            CHECK(std::abs(ssr_f1 - sw_f1) <= 4);
            CHECK(std::abs(ssr_f2 - sw_f2) <= 4);

            gpu->destroy_shader(s_accum_only.value());

            gpu->destroy_texture(t1.value());
            gpu->destroy_texture(t2.value());
            sw->destroy_texture(ts.value());
            gpu->destroy_shader(s_accum_gpu.value());
            gpu->destroy_shader(s_accum_sw.value());
            gpu->destroy_shader(s_show_gpu.value());
        }

        SUBCASE("end-to-end pipeline.json with textures, inputs, outputs, and history matches "
                "across software and GPU") {
            Scene scene;
            scene.files["fx/full.pipeline.json"] = R"({
                "textures": [
                    {"name": "aux", "format": "rgba16f", "scale": 0.5, "filter": "nearest"},
                    {"name": "acc", "format": "rgba16f", "scale": 0.5, "history": true}
                ],
                "effects": [
                    {"name": "step1", "material": "fx/mrt_acc.material.json",
                     "effect_callback_type": "post_opaque",
                     "inputs": {"prev": "acc"},
                     "outputs": ["aux", "acc"]},
                    {"name": "step2", "material": "fx/show_aux.material.json",
                     "effect_callback_type": "post_transparent",
                     "inputs": {"src": "aux"},
                     "outputs": ["screen"]}
                ]
            })";
            scene.create("camera", R"({"Transform3D": {"position": [0, 0, 3]},
                "Camera3D": {"compositor": "fx/full.pipeline.json"}})");
            scene.create("env", R"({"Environment3D": {"background_mode": "color",
                "background_color": [0, 0, 0, 1]}})");

            const render::CompiledShader step1_src = compiled(
                render::ShaderSource{.path = "shaders/gpu_e2e_step1.hlsl",
                                     .code = R"(void fragment() {
    float4 p = texture(prev, SCREEN_UV);
    float4 next = float4(p.r + 0.15, 0.2, 0.1, 1.0);
    COLOR = next;
    COLOR1 = next;
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "prev", .components = 0, .slot = 0}}});
            const render::CompiledShader step2_src = compiled(
                render::ShaderSource{.path = "shaders/gpu_e2e_step2.hlsl",
                                     .code = R"(void fragment() {
    COLOR = texture(src, SCREEN_UV);
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "src", .components = 0, .slot = 0}}});

            const auto run_e2e = [&](render::RenderDevice& dev) {
                auto s1 = dev.create_shader(step1_src);
                auto s2 = dev.create_shader(step2_src);
                auto target =
                    dev.create_texture({.width = 16, .height = 16, .render_target = true}, {});
                REQUIRE(s1.ok());
                REQUIRE(s2.ok());
                REQUIRE(target.ok());
                scene3d::Renderer renderer(dev, nullptr);
                renderer.set_override_materials(
                    [&](const std::string& path, const std::map<std::string, json::Value>&,
                        double) -> slash::Result<scene3d::OverrideMaterial> {
                        scene3d::OverrideMaterial out;
                        out.type = render::ShaderType::Compositor;
                        if (path == "fx/mrt_acc.material.json") {
                            out.shader = s1.value();
                            out.compositor_outputs = 2;
                            out.textures[0].name = "prev";
                        } else {
                            out.shader = s2.value();
                            out.compositor_outputs = 1;
                            out.textures[0].name = "src";
                        }
                        return out;
                    });
                std::vector<render::Image> frames;
                for (int i = 0; i < 2; ++i) {
                    auto frame = renderer.prepare(scene.world, 16.0F, 16.0F, 1.0, {});
                    REQUIRE(frame.has_value());
                    CHECK(renderer.problems().empty());
                    REQUIRE(dev.begin_frame(
                                   {.target = target.value(), .clear = {}, .scene = frame->scene})
                                .ok());
                    REQUIRE(dev.end_frame().ok());
                    const auto img = dev.read_texture(target.value());
                    REQUIRE(img.ok());
                    frames.push_back(img.value());
                }
                dev.destroy_texture(target.value());
                dev.destroy_shader(s1.value());
                dev.destroy_shader(s2.value());
                return frames;
            };

            const auto sw_frames = run_e2e(*sw);
            const auto gpu_frames = run_e2e(*gpu);
            CHECK(same_image(sw_frames[0], gpu_frames[0]));
            CHECK(same_image(sw_frames[1], gpu_frames[1]));
            CHECK(pixel(gpu_frames[1], 8, 8)[0] > pixel(gpu_frames[0], 8, 8)[0] + 15);
        }

        SUBCASE("three simultaneous history textures accumulate without pointer invalidation") {
            const render::CompiledShader accum_ch = compiled(
                render::ShaderSource{.path = "shaders/gpu_hist_accum_ch.hlsl",
                                     .code = R"(void fragment() {
    float4 prev = texture(hist, SCREEN_UV);
    COLOR = float4(prev.r + step.r, prev.g + step.g, prev.b + step.b, 1.0);
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "hist", .components = 0, .slot = 0},
                                                {.name = "step", .components = 4, .slot = 0}}});
            const render::CompiledShader combine_h = compiled(
                render::ShaderSource{.path = "shaders/gpu_hist_combine3.hlsl",
                                     .code = R"(void fragment() {
    float4 a = texture(h0, SCREEN_UV);
    float4 b = texture(h1, SCREEN_UV);
    float4 c = texture(h2, SCREEN_UV);
    COLOR = float4(a.r, b.g, c.b, 1.0);
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "h0", .components = 0, .slot = 0},
                                                {.name = "h1", .components = 0, .slot = 1},
                                                {.name = "h2", .components = 0, .slot = 2}}});

            const auto run_three = [&](render::RenderDevice& dev) {
                auto s_accum = dev.create_shader(accum_ch);
                auto s_comb = dev.create_shader(combine_h);
                auto target =
                    dev.create_texture({.width = 8, .height = 8, .render_target = true}, {});
                REQUIRE(s_accum.ok());
                REQUIRE(s_comb.ok());
                REQUIRE(target.ok());

                render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
                scene.post.tonemapper = render::Tonemapper::Linear;
                scene.effect_textures.push_back({.name = "h0",
                                                 .format = render::CompositorTextureFormat::Rgba16f,
                                                 .history = true});
                scene.effect_textures.push_back({.name = "h1",
                                                 .format = render::CompositorTextureFormat::Rgba16f,
                                                 .history = true});
                scene.effect_textures.push_back({.name = "h2",
                                                 .format = render::CompositorTextureFormat::Rgba16f,
                                                 .history = true});

                render::CompositorEffect3D e0{.shader = s_accum.value(),
                                              .callback = render::EffectCallback::PostOpaque,
                                              .named_textures = {0, -1, -1, -1},
                                              .outputs = {0, -2, -2, -2},
                                              .output_count = 1};
                e0.constants[0] = {0.1F, 0.0F, 0.0F, 1.0F};
                render::CompositorEffect3D e1{.shader = s_accum.value(),
                                              .callback = render::EffectCallback::PostOpaque,
                                              .named_textures = {1, -1, -1, -1},
                                              .outputs = {1, -2, -2, -2},
                                              .output_count = 1};
                e1.constants[0] = {0.0F, 0.2F, 0.0F, 1.0F};
                render::CompositorEffect3D e2{.shader = s_accum.value(),
                                              .callback = render::EffectCallback::PostOpaque,
                                              .named_textures = {2, -1, -1, -1},
                                              .outputs = {2, -2, -2, -2},
                                              .output_count = 1};
                e2.constants[0] = {0.0F, 0.0F, 0.3F, 1.0F};
                const render::CompositorEffect3D show{.shader = s_comb.value(),
                                                      .callback =
                                                          render::EffectCallback::PostTransparent,
                                                      .named_textures = {0, 1, 2, -1},
                                                      .outputs = {-1, -2, -2, -2},
                                                      .output_count = 1};
                scene.effects = {e0, e1, e2, show};

                std::vector<render::Image> frames;
                for (int f = 0; f < 2; ++f) {
                    REQUIRE(dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene})
                                .ok());
                    REQUIRE(dev.end_frame().ok());
                    const auto img = dev.read_texture(target.value());
                    REQUIRE(img.ok());
                    frames.push_back(img.value());
                }
                dev.destroy_texture(target.value());
                dev.destroy_shader(s_accum.value());
                dev.destroy_shader(s_comb.value());
                return frames;
            };

            const auto sw_frames = run_three(*sw);
            const auto gpu_frames = run_three(*gpu);
            CHECK(same_image(sw_frames[0], gpu_frames[0]));
            CHECK(same_image(sw_frames[1], gpu_frames[1]));
            const auto p0 = pixel(gpu_frames[0], 4, 4);
            const auto p1 = pixel(gpu_frames[1], 4, 4);
            CHECK(p1[0] > p0[0] + 25);
            CHECK(p1[1] > p0[1] + 35);
            CHECK(p1[2] > p0[2] + 45);
        }

        SUBCASE("same-frame double-write to the same history texture matches software device") {
            const render::CompiledShader step_only = compiled(
                render::ShaderSource{.path = "shaders/gpu_hist_dbl_a.hlsl",
                                     .code = R"(void fragment() {
    float4 prev = texture(hist, SCREEN_UV);
    COLOR = float4(prev.r + 0.1, prev.g, prev.b, 1.0);
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "hist", .components = 0, .slot = 0}}});
            const render::CompiledShader step_and_show = compiled(
                render::ShaderSource{.path = "shaders/gpu_hist_dbl_b.hlsl",
                                     .code = R"(void fragment() {
    float4 prev = texture(hist, SCREEN_UV);
    float4 next = float4(prev.r + 0.2, 0.1, 0.0, 1.0);
    COLOR = next;
    COLOR1 = next;
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "hist", .components = 0, .slot = 0}}});

            const auto run_double = [&](render::RenderDevice& dev) {
                auto sa = dev.create_shader(step_only);
                auto sb = dev.create_shader(step_and_show);
                auto target =
                    dev.create_texture({.width = 8, .height = 8, .render_target = true}, {});
                REQUIRE(sa.ok());
                REQUIRE(sb.ok());
                REQUIRE(target.ok());

                render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
                scene.post.tonemapper = render::Tonemapper::Linear;
                scene.effect_textures.push_back({.name = "hist",
                                                 .format = render::CompositorTextureFormat::Rgba16f,
                                                 .history = true});
                scene.effects.push_back({.shader = sa.value(),
                                         .callback = render::EffectCallback::PostOpaque,
                                         .named_textures = {0, -1, -1, -1},
                                         .outputs = {0, -2, -2, -2},
                                         .output_count = 1});
                scene.effects.push_back({.shader = sb.value(),
                                         .callback = render::EffectCallback::PostTransparent,
                                         .named_textures = {0, -1, -1, -1},
                                         .outputs = {-1, 0, -2, -2},
                                         .output_count = 2});

                std::vector<render::Image> frames;
                for (int f = 0; f < 2; ++f) {
                    REQUIRE(dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene})
                                .ok());
                    REQUIRE(dev.end_frame().ok());
                    const auto img = dev.read_texture(target.value());
                    REQUIRE(img.ok());
                    frames.push_back(img.value());
                }
                dev.destroy_texture(target.value());
                dev.destroy_shader(sa.value());
                dev.destroy_shader(sb.value());
                return frames;
            };

            const auto sw_frames = run_double(*sw);
            const auto gpu_frames = run_double(*gpu);
            CHECK(same_image(sw_frames[0], gpu_frames[0]));
            CHECK(same_image(sw_frames[1], gpu_frames[1]));
            CHECK(std::abs(pixel(gpu_frames[0], 4, 4)[0] - 149) <= 4);
            CHECK(std::abs(pixel(gpu_frames[1], 4, 4)[0] - 203) <= 4);
        }

        SUBCASE("post_tonemap writing only a history texture preserves the tonemapped frame") {
            const render::CompiledShader capture_ldr =
                compiled(render::ShaderSource{.path = "shaders/gpu_pt_capture_ldr.hlsl",
                                              .code = R"(void fragment() {
    float4 c = screen_texture(SCREEN_UV);
    COLOR = float4(c.r, c.g, c.b, 1.0);
}
)",
                                              .type = render::ShaderType::Compositor,
                                              .params = {}});

            const auto run_pt_only = [&](render::RenderDevice& dev) {
                auto s_cap = dev.create_shader(capture_ldr);
                auto s_show = dev.create_shader(show_src);
                auto target =
                    dev.create_texture({.width = 16, .height = 16, .render_target = true}, {});
                REQUIRE(s_cap.ok());
                REQUIRE(s_show.ok());
                REQUIRE(target.ok());

                render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
                scene.sky.kind = render::SkyKind::Color;
                scene.sky.color = {2.0F, 0.5F, 0.0F};
                scene.post.tonemapper = render::Tonemapper::Reinhard;
                scene.effect_textures.push_back({.name = "ldr_hist",
                                                 .format = render::CompositorTextureFormat::Rgba8,
                                                 .size_space = render::CompositorSizeSpace::Output,
                                                 .history = true});
                scene.effects.push_back({.shader = s_cap.value(),
                                         .callback = render::EffectCallback::PostTonemap,
                                         .outputs = {0, -2, -2, -2},
                                         .output_count = 1});

                REQUIRE(
                    dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
                REQUIRE(dev.end_frame().ok());
                const auto f1 = dev.read_texture(target.value());
                REQUIRE(f1.ok());

                scene.sky.color = {0.0F, 0.0F, 0.0F};
                scene.effects = {{.shader = s_show.value(),
                                  .callback = render::EffectCallback::PostTonemap,
                                  .named_textures = {0, -1, -1, -1},
                                  .outputs = {-1, -2, -2, -2},
                                  .output_count = 1}};
                REQUIRE(
                    dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
                REQUIRE(dev.end_frame().ok());
                const auto f2 = dev.read_texture(target.value());
                REQUIRE(f2.ok());

                dev.destroy_texture(target.value());
                dev.destroy_shader(s_cap.value());
                dev.destroy_shader(s_show.value());
                return std::pair{f1.value(), f2.value()};
            };

            const auto [sw_f1, sw_f2] = run_pt_only(*sw);
            const auto [gpu_f1, gpu_f2] = run_pt_only(*gpu);
            CHECK(same_image(sw_f1, gpu_f1));
            CHECK(same_image(sw_f2, gpu_f2));
            CHECK(pixel(gpu_f1, 8, 8)[0] > 100);
            CHECK(pixel(gpu_f2, 8, 8)[0] > 100);
        }

        SUBCASE("upscaled fsr2 frame shares scene-space and output-space named textures across "
                "callbacks") {
            const render::CompiledShader write_scene_size =
                compiled(render::ShaderSource{.path = "shaders/gpu_fsr2_scene_tex.hlsl",
                                              .code = R"(void fragment() {
    float inv_w = SCREEN_PIXEL_SIZE.x;
    COLOR = float4(saturate(inv_w * 16.0), SCREEN_UV.x, 0.25, 1.0);
}
)",
                                              .type = render::ShaderType::Compositor,
                                              .params = {}});
            const render::CompiledShader lift_to_output = compiled(render::ShaderSource{
                .path = "shaders/gpu_fsr2_out_tex.hlsl",
                .code = R"(void fragment() {
    float4 s = texture(scene_tex, SCREEN_UV);
    float out_check = saturate(SCREEN_PIXEL_SIZE.x * 32.0);
    COLOR = float4(s.r * 0.5, s.g, out_check, 1.0);
}
)",
                .type = render::ShaderType::Compositor,
                .params = {{.name = "scene_tex", .components = 0, .slot = 0}}});

            const auto run_upscaled = [&](render::RenderDevice& dev) {
                auto s_scene = dev.create_shader(write_scene_size);
                auto s_out = dev.create_shader(lift_to_output);
                auto s_show = dev.create_shader(show_src);
                auto target =
                    dev.create_texture({.width = 32, .height = 32, .render_target = true}, {});
                REQUIRE(s_scene.ok());
                REQUIRE(s_out.ok());
                REQUIRE(s_show.ok());
                REQUIRE(target.ok());

                render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
                scene.sky.kind = render::SkyKind::Color;
                scene.sky.color = {0.1F, 0.2F, 0.3F};
                scene.post.tonemapper = render::Tonemapper::Linear;
                scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .sharpness = 0.0F};
                scene.effect_textures.push_back({.name = "scene_tex",
                                                 .format = render::CompositorTextureFormat::Rgba16f,
                                                 .size_space = render::CompositorSizeSpace::Scene});
                scene.effect_textures.push_back(
                    {.name = "out_tex",
                     .format = render::CompositorTextureFormat::Rgba16f,
                     .size_space = render::CompositorSizeSpace::Output});
                scene.effects.push_back({.shader = s_scene.value(),
                                         .callback = render::EffectCallback::PostOpaque,
                                         .outputs = {0, -2, -2, -2},
                                         .output_count = 1});
                scene.effects.push_back({.shader = s_out.value(),
                                         .callback = render::EffectCallback::PostUpscale,
                                         .named_textures = {0, -1, -1, -1},
                                         .outputs = {1, -2, -2, -2},
                                         .output_count = 1});
                scene.effects.push_back({.shader = s_show.value(),
                                         .callback = render::EffectCallback::PostTonemap,
                                         .named_textures = {1, -1, -1, -1},
                                         .outputs = {-1, -2, -2, -2},
                                         .output_count = 1});

                REQUIRE(
                    dev.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
                REQUIRE(dev.end_frame().ok());
                const auto img = dev.read_texture(target.value());
                REQUIRE(img.ok());
                dev.destroy_texture(target.value());
                dev.destroy_shader(s_scene.value());
                dev.destroy_shader(s_out.value());
                dev.destroy_shader(s_show.value());
                return img.value();
            };

            const auto sw_img = run_upscaled(*sw);
            const auto gpu_img = run_upscaled(*gpu);
            CHECK(same_image(sw_img, gpu_img));
            CHECK(pixel(gpu_img, 16, 16)[0] > 110);
            CHECK(pixel(gpu_img, 16, 16)[2] > 240);
        }

        SUBCASE("named MRT and history effects match software device with drawn 3D meshes") {
            const render::CompiledShader mesh_mrt = compiled(
                render::ShaderSource{.path = "shaders/gpu_mesh_mrt.hlsl",
                                     .code = R"(void fragment() {
    float4 prev = texture(hist, SCREEN_UV);
    float d = depth_texture(SCREEN_UV);
    float4 next = float4(prev.r + 0.15, d > 0.0 ? 0.5 : 0.0, 0.0, 1.0);
    COLOR = float4(COLOR.rgb * 0.5 + float3(prev.r, d > 0.0 ? 0.25 : 0.0, 0.0), 1.0);
    COLOR1 = next;
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "hist", .components = 0, .slot = 0}}});
            const render::CompiledShader mesh_blend = compiled(
                render::ShaderSource{.path = "shaders/gpu_mesh_blend.hlsl",
                                     .code = R"(void fragment() {
    float4 a = texture(aux, SCREEN_UV);
    COLOR = float4(saturate(COLOR.rgb * 0.5 + a.rgb * 0.5), 1.0);
}
)",
                                     .type = render::ShaderType::Compositor,
                                     .params = {{.name = "aux", .components = 0, .slot = 0}}});

            const auto run_meshes = [&](render::RenderDevice& dev) {
                auto s_mrt = dev.create_shader(mesh_mrt);
                auto s_blend = dev.create_shader(mesh_blend);
                auto target =
                    dev.create_texture({.width = 64, .height = 64, .render_target = true}, {});
                auto box = dev.create_mesh(cube(), {});
                auto card =
                    dev.create_mesh(quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0F), {});
                REQUIRE(s_mrt.ok());
                REQUIRE(s_blend.ok());
                REQUIRE(target.ok());
                REQUIRE(box.ok());
                REQUIRE(card.ok());

                render::Material3D solid;
                solid.albedo = {0.9F, 0.6F, 0.4F, 1.0F};
                render::Material3D sheet;
                sheet.albedo = {0.2F, 0.5F, 0.9F, 0.5F};
                sheet.cull = render::CullMode::Disabled;
                sheet.transparency = render::Transparency::Alpha;

                render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
                scene.sky.kind = render::SkyKind::Color;
                scene.sky.color = {0.05F, 0.1F, 0.25F};
                scene.post.tonemapper = render::Tonemapper::Linear;
                scene.effect_textures.push_back(
                    {.name = "aux", .format = render::CompositorTextureFormat::Rgba16f});
                scene.effect_textures.push_back({.name = "hist",
                                                 .format = render::CompositorTextureFormat::Rgba16f,
                                                 .history = true});
                scene.effects.push_back({.shader = s_mrt.value(),
                                         .callback = render::EffectCallback::PostOpaque,
                                         .named_textures = {1, -1, -1, -1},
                                         .outputs = {0, 1, -2, -2},
                                         .output_count = 2});
                scene.effects.push_back({.shader = s_blend.value(),
                                         .callback = render::EffectCallback::PostTransparent,
                                         .named_textures = {0, -1, -1, -1},
                                         .outputs = {-1, -2, -2, -2},
                                         .output_count = 1});

                std::vector<render::Image> frames;
                for (int f = 0; f < 2; ++f) {
                    REQUIRE(dev.begin_frame({.target = target.value(),
                                             .clear = {0.2F, 0.3F, 0.5F, 1.0F},
                                             .scene = scene})
                                .ok());
                    CHECK(dev.draw_mesh(box.value(), placed(30, -0.5F, 0, -0.6F), solid).ok());
                    CHECK(dev.draw_mesh(card.value(), placed(-20, 0.4F, 0.1F, 0.8F), sheet).ok());
                    REQUIRE(dev.end_frame().ok());
                    const auto img = dev.read_texture(target.value());
                    REQUIRE(img.ok());
                    frames.push_back(img.value());
                }

                dev.destroy_mesh(box.value());
                dev.destroy_mesh(card.value());
                dev.destroy_texture(target.value());
                dev.destroy_shader(s_mrt.value());
                dev.destroy_shader(s_blend.value());
                return frames;
            };

            const auto sw_frames = run_meshes(*sw);
            const auto gpu_frames = run_meshes(*gpu);
            const auto [diff0, first0] = differences(gpu_frames[0], sw_frames[0]);
            const auto [diff1, first1] = differences(gpu_frames[1], sw_frames[1]);
            CAPTURE(first0);
            CAPTURE(first1);
            CHECK(diff0 <= 12);
            CHECK(diff1 <= 12);
            CHECK(differences(gpu_frames[1], gpu_frames[0]).first > 500);
        }
    }
}

TEST_CASE("mesh pass helpers, pipeline schema, and validation") {
    for (const render::DepthCompare cmp :
         {render::DepthCompare::Never, render::DepthCompare::Less, render::DepthCompare::LessEqual,
          render::DepthCompare::Equal, render::DepthCompare::GreaterEqual,
          render::DepthCompare::Greater, render::DepthCompare::NotEqual,
          render::DepthCompare::Always}) {
        const std::string_view name = render::depth_compare_name(cmp);
        CHECK(render::parse_depth_compare(name) == cmp);
    }
    CHECK_FALSE(render::parse_depth_compare("invalid").has_value());
    for (const render::MeshPassQueue q :
         {render::MeshPassQueue::Opaque, render::MeshPassQueue::Transparent,
          render::MeshPassQueue::All}) {
        CHECK(render::parse_mesh_pass_queue(render::mesh_pass_queue_name(q)) == q);
    }
    CHECK_FALSE(render::parse_mesh_pass_queue("invalid").has_value());

    const auto first_err = [](std::string_view text) {
        const auto errors = scene3d::validate_pipeline(parse(text));
        REQUIRE_FALSE(errors.empty());
        return errors.front();
    };

    const json::Value valid = parse(R"({
        "textures": [
            {"name": "mask", "format": "rgba8"},
            {"name": "half_mask", "format": "r8", "scale": 0.5}
        ],
        "effects": [
            {"name": "mp_full", "kind": "mesh_pass", "effect_callback_type": "post_opaque",
             "layer_mask": 2, "queue": "opaque", "outputs": ["mask"],
             "clear_output": true, "clear_color": [0.1, 0.2, 0.3, 1.0],
             "depth_test": true, "depth_write": false, "depth_compare": "greater",
             "override_cull": "front", "material": "mat/xray.standard_material.json"},
            {"name": "mp_half", "kind": "mesh_pass", "effect_callback_type": "post_opaque",
             "layer_mask": 4, "queue": "all", "outputs": ["half_mask"],
             "depth_test": false, "depth_write": false, "material": "mat/mask.material.json"},
            {"name": "mp_screen", "kind": "mesh_pass", "effect_callback_type": "post_transparent",
             "layer_mask": 8, "queue": "transparent"},
            {"name": "read_mask", "effect_callback_type": "post_opaque",
             "material": "fx/read.material.json", "inputs": {"src": "mask"},
             "outputs": ["screen"]}
        ]
    })");
    const auto valid_errors = scene3d::validate_pipeline(valid);
    CHECK_MESSAGE(valid_errors.empty(), (valid_errors.empty() ? ""
                                                              : valid_errors.front().path + ": " +
                                                                    valid_errors.front().message));
    const auto parsed = scene3d::parse_pipeline(valid);
    REQUIRE_MESSAGE(parsed.ok(), (parsed.ok() ? "" : parsed.error().message));
    REQUIRE(parsed.value().effects.size() == 4);
    const scene3d::PipelineEffect& mp0 = parsed.value().effects[0];
    CHECK(mp0.kind == scene3d::PipelineEffectKind::MeshPass);
    CHECK(mp0.callback == EffectCallback::PostOpaque);
    CHECK(mp0.layer_mask == 2U);
    CHECK(mp0.queue == render::MeshPassQueue::Opaque);
    CHECK(mp0.clear_output);
    CHECK(mp0.clear_color.r == doctest::Approx(0.1F));
    CHECK(mp0.clear_color.g == doctest::Approx(0.2F));
    CHECK(mp0.clear_color.b == doctest::Approx(0.3F));
    CHECK(mp0.clear_color.a == doctest::Approx(1.0F));
    CHECK(mp0.depth_test);
    CHECK_FALSE(mp0.depth_write);
    CHECK(mp0.depth_compare == render::DepthCompare::Greater);
    CHECK(mp0.override_cull == render::CullMode::Front);
    CHECK(mp0.material == "mat/xray.standard_material.json");
    CHECK(parsed.value().effects[1].outputs == std::vector<std::string>{"half_mask"});
    CHECK(parsed.value().effects[2].outputs.empty());
    CHECK(parsed.value().effects[3].kind == scene3d::PipelineEffectKind::Screen);

    render::MeshPass3D default_mp;
    CHECK(default_mp.clear_color.r == 0.0F);
    CHECK(default_mp.clear_color.g == 0.0F);
    CHECK(default_mp.clear_color.b == 0.0F);
    CHECK(default_mp.clear_color.a == 0.0F);
    scene3d::PipelineEffect default_pe;
    CHECK(default_pe.clear_color.r == 0.0F);
    CHECK(default_pe.clear_color.g == 0.0F);
    CHECK(default_pe.clear_color.b == 0.0F);
    CHECK(default_pe.clear_color.a == 0.0F);
    const auto omitted_clear = scene3d::parse_pipeline(
        parse(R"({"effects": [{"name": "m", "kind": "mesh_pass", "clear_output": true}]})"));
    REQUIRE(omitted_clear.ok());
    REQUIRE(omitted_clear.value().effects.size() == 1);
    CHECK(omitted_clear.value().effects[0].clear_color.r == 0.0F);
    CHECK(omitted_clear.value().effects[0].clear_color.g == 0.0F);
    CHECK(omitted_clear.value().effects[0].clear_color.b == 0.0F);
    CHECK(omitted_clear.value().effects[0].clear_color.a == 0.0F);

    CHECK(first_err(R"({"effects": [{"name": "a", "kind": "bad"}]})").path == "/effects/0/kind");
    CHECK(first_err(R"({"effects": [{"name": "a"}]})").path == "/effects/0/material");
    CHECK(
        first_err(R"({"effects": [{"name": "a", "material": "a.standard_material.json"}]})").path ==
        "/effects/0/material");
    CHECK(first_err(R"({"effects": [{"name": "a", "kind": "mesh_pass", "layer_mask": 0}]})").path ==
          "/effects/0/layer_mask");
    CHECK(first_err(R"({"effects": [{"name": "a", "kind": "mesh_pass", "layer_mask": 1048576}]})")
              .path == "/effects/0/layer_mask");
    CHECK(first_err(R"({"effects": [{"name": "a", "kind": "mesh_pass",
                                     "effect_callback_type": "post_upscale"}]})")
              .path == "/effects/0/effect_callback_type");
    CHECK(first_err(R"({"effects": [{"name": "a", "kind": "mesh_pass",
                                     "effect_callback_type": "post_tonemap"}]})")
              .path == "/effects/0/effect_callback_type");
    CHECK(first_err(R"({"textures": [{"name": "m"}],
                        "effects": [{"name": "a", "kind": "mesh_pass", "inputs": {"s": "m"}}]})")
              .path == "/effects/0/inputs");
    CHECK(first_err(R"({"effects": [{"name": "a", "kind": "mesh_pass",
                                     "needs_normal_roughness": true}]})")
              .path == "/effects/0/needs_normal_roughness");
    CHECK(first_err(R"({"effects": [{"name": "a", "material": "a.material.json",
                                     "layer_mask": 2}]})")
              .path == "/effects/0/layer_mask");
    CHECK(first_err(R"({"effects": [{"name": "a", "material": "a.material.json",
                                     "depth_compare": "greater"}]})")
              .path == "/effects/0/depth_compare");
    CHECK(first_err(R"({"textures": [{"name": "a"}, {"name": "b"}],
                        "effects": [{"name": "p", "kind": "mesh_pass",
                                     "outputs": ["a", "b"]}]})")
              .path == "/effects/0/outputs");
    CHECK(first_err(R"({"textures": [{"name": "o", "size_space": "output"}],
                        "effects": [{"name": "p", "kind": "mesh_pass",
                                     "outputs": ["o"]}]})")
              .path == "/effects/0/outputs/0");
    CHECK(first_err(R"({"textures": [{"name": "s", "scale": 0.5}],
                        "effects": [{"name": "p", "kind": "mesh_pass",
                                     "outputs": ["s"], "depth_test": true}]})")
              .path == "/effects/0/outputs/0");
    CHECK(first_err(R"({"textures": [{"name": "s", "width": 8, "height": 8}],
                        "effects": [{"name": "p", "kind": "mesh_pass",
                                     "outputs": ["s"], "depth_write": true}]})")
              .path == "/effects/0/outputs/0");
    CHECK(first_err(R"({"textures": [{"name": "m"}],
                        "effects": [{"name": "r", "material": "r.material.json",
                                     "effect_callback_type": "post_opaque",
                                     "inputs": {"s": "m"}},
                                    {"name": "w", "kind": "mesh_pass",
                                     "effect_callback_type": "post_opaque",
                                     "outputs": ["m"]}]})")
              .path == "/effects/0/inputs/s");
}

TEST_CASE("device validation rejects invalid mesh passes on software and null devices") {
    const render::CompiledShader comp = compiled(tint());
    const auto check_on = [&](render::RenderDevice& device) {
        auto comp_s = device.create_shader(comp);
        auto target = device.create_texture({.width = 8, .height = 8, .render_target = true}, {});
        REQUIRE(comp_s.ok());
        REQUIRE(target.ok());

        const auto submit = [&](render::Scene3D& scene) {
            auto began =
                device.begin_frame({.target = target.value(), .clear = {}, .scene = scene});
            if (began.ok()) {
                (void)device.end_frame();
            }
            return began;
        };

        render::Scene3D bad_cb = lit_scene(render::RenderMethod::ForwardPlus);
        bad_cb.mesh_passes.push_back({.callback = render::EffectCallback::PostUpscale});
        CHECK_FALSE(submit(bad_cb).ok());
        bad_cb.mesh_passes[0].callback = render::EffectCallback::PostTonemap;
        CHECK_FALSE(submit(bad_cb).ok());

        render::Scene3D bad_mask = lit_scene(render::RenderMethod::ForwardPlus);
        bad_mask.mesh_passes.push_back({.layer_mask = 0});
        CHECK_FALSE(submit(bad_mask).ok());
        bad_mask.mesh_passes[0].layer_mask = render::kRenderLayers + 1U;
        CHECK_FALSE(submit(bad_mask).ok());

        render::Scene3D bad_out = lit_scene(render::RenderMethod::ForwardPlus);
        bad_out.mesh_passes.push_back({.output = 0});
        CHECK_FALSE(submit(bad_out).ok());

        render::Scene3D non_scene = lit_scene(render::RenderMethod::ForwardPlus);
        non_scene.effect_textures.push_back(
            {.name = "out", .size_space = render::CompositorSizeSpace::Output});
        non_scene.mesh_passes.push_back({.output = 0, .depth_test = false, .depth_write = false});
        CHECK_FALSE(submit(non_scene).ok());

        render::Scene3D scaled_depth = lit_scene(render::RenderMethod::ForwardPlus);
        scaled_depth.effect_textures.push_back({.name = "half", .scale = 0.5F});
        scaled_depth.mesh_passes.push_back({.output = 0, .depth_test = true, .depth_write = false});
        CHECK_FALSE(submit(scaled_depth).ok());

        render::Scene3D bad_clear = lit_scene(render::RenderMethod::ForwardPlus);
        bad_clear.mesh_passes.push_back(
            {.clear_output = true, .clear_color = {.r = std::numeric_limits<float>::quiet_NaN()}});
        CHECK_FALSE(submit(bad_clear).ok());

        render::Scene3D bad_shader = lit_scene(render::RenderMethod::ForwardPlus);
        render::Material3D bad_mat;
        bad_mat.shader = comp_s.value();
        bad_shader.mesh_passes.push_back({.override_material = bad_mat});
        CHECK_FALSE(submit(bad_shader).ok());

        render::Scene3D alias_target = lit_scene(render::RenderMethod::ForwardPlus);
        render::Material3D alias_mat;
        alias_mat.albedo_texture = {.texture = target.value()};
        alias_target.mesh_passes.push_back({.override_material = alias_mat});
        CHECK_FALSE(submit(alias_target).ok());

        render::Scene3D too_many = lit_scene(render::RenderMethod::ForwardPlus);
        for (std::uint32_t i = 0; i <= render::kMaxMeshPasses; ++i) {
            too_many.mesh_passes.push_back({});
        }
        CHECK_FALSE(submit(too_many).ok());

        render::Scene3D valid_pair = lit_scene(render::RenderMethod::ForwardPlus);
        valid_pair.effect_textures.push_back({.name = "mask"});
        valid_pair.mesh_passes.push_back(
            {.callback = render::EffectCallback::PostOpaque, .order = 0, .output = 0});
        valid_pair.effects.push_back({.shader = comp_s.value(),
                                      .callback = render::EffectCallback::PostOpaque,
                                      .named_textures = {0, -1, -1, -1},
                                      .outputs = {-1, -2, -2, -2},
                                      .output_count = 1,
                                      .order = 0});
        CHECK(submit(valid_pair).ok());

        device.destroy_texture(target.value());
        device.destroy_shader(comp_s.value());
    };

    const auto sw = render::create_software_device();
    check_on(*sw);
    const auto null_dev = render::create_null_device();
    check_on(*null_dev);
    for (const auto& hw : slash::test::hardware_devices()) {
        if (hw != nullptr) {
            check_on(*hw);
        }
    }
}

TEST_CASE("software device renders layer-filtered mesh passes with full feature coverage") {
    const auto dev = render::create_software_device();
    const auto target = dev->create_texture({.width = 32, .height = 32, .render_target = true}, {});
    const auto plane = dev->create_mesh(quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 2.0F), {});
    REQUIRE(target.ok());
    REQUIRE(plane.ok());

    const auto base_scene = []() {
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera = render::look_at({0.0F, 0.0F, 2.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
        scene.post.tonemapper = render::Tonemapper::Linear;
        return scene;
    };
    const auto unlit = [](float r, float g, float b, float a = 1.0F) {
        render::Material3D mat;
        mat.albedo = {r, g, b, a};
        mat.unshaded = true;
        mat.transparency = a < 1.0F ? render::Transparency::Alpha : render::Transparency::Disabled;
        return mat;
    };
    const auto render_center = [&](const render::Scene3D& scene, auto&& submit_draws) {
        REQUIRE(
            dev->begin_frame(
                   {.target = target.value(), .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
        submit_draws();
        REQUIRE(dev->end_frame().ok());
        const auto img = dev->read_texture(target.value());
        REQUIRE(img.ok());
        return pixel(img.value(), 16, 16);
    };

    SUBCASE("layer isolation and empty main camera pass") {
        render::Scene3D scene = base_scene();
        scene.camera_layer_mask = 1U;
        scene.mesh_passes.push_back(
            {.callback = render::EffectCallback::PostOpaque, .layer_mask = 2U});
        const auto px = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(0, 1, 0), 2U).ok());
        });
        CHECK(px[0] < 10);
        CHECK(px[1] > 230);
        CHECK(px[2] < 10);

        scene.camera_layer_mask = 0U;
        const auto px0 = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(0, 0, 1), 2U).ok());
        });
        CHECK(px0[2] > 230);
    }

    SUBCASE("x-ray behind occluder and all DepthCompare modes") {
        const auto check_cmp = [&](render::DepthCompare cmp, float z_front, float z_back,
                                   bool depth_test, bool expect_back) {
            render::Scene3D scene = base_scene();
            scene.camera_layer_mask = 1U;
            scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                         .layer_mask = 2U,
                                         .depth_test = depth_test,
                                         .depth_write = false,
                                         .depth_compare = cmp,
                                         .override_material = unlit(1, 0, 0)});
            const auto px = render_center(scene, [&]() {
                CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, z_front), unlit(0, 1, 0), 1U)
                          .ok());
                CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, z_back), unlit(0, 0, 1), 2U)
                          .ok());
            });
            if (expect_back) {
                CHECK(px[0] > 200);
            } else {
                CHECK(px[1] > 200);
            }
        };
        check_cmp(render::DepthCompare::Never, 0.0F, 0.5F, true, false);
        check_cmp(render::DepthCompare::Less, 0.0F, 0.5F, true, true);
        check_cmp(render::DepthCompare::Less, 0.0F, -0.5F, true, false);
        check_cmp(render::DepthCompare::LessEqual, 0.0F, 0.0F, true, true);
        check_cmp(render::DepthCompare::LessEqual, 0.0F, -0.5F, true, false);
        check_cmp(render::DepthCompare::Equal, 0.0F, 0.0F, true, true);
        check_cmp(render::DepthCompare::Equal, 0.0F, 0.5F, true, false);
        check_cmp(render::DepthCompare::GreaterEqual, 0.0F, 0.0F, true, true);
        check_cmp(render::DepthCompare::GreaterEqual, 0.0F, 0.5F, true, false);
        check_cmp(render::DepthCompare::Greater, 0.0F, -0.5F, true, true);
        check_cmp(render::DepthCompare::Greater, 0.0F, 0.5F, true, false);
        check_cmp(render::DepthCompare::NotEqual, 0.0F, -0.5F, true, true);
        check_cmp(render::DepthCompare::NotEqual, 0.0F, 0.0F, true, false);
        check_cmp(render::DepthCompare::Always, 0.0F, -0.5F, true, true);
        check_cmp(render::DepthCompare::Never, 0.0F, -0.5F, false, true);
    }

    SUBCASE("depth_write false does not occlude subsequent pass") {
        render::Scene3D scene = base_scene();
        scene.camera_layer_mask = 1U;
        scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                     .order = 0,
                                     .layer_mask = 2U,
                                     .depth_test = true,
                                     .depth_write = false,
                                     .depth_compare = render::DepthCompare::Less});
        scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                     .order = 1,
                                     .layer_mask = 4U,
                                     .depth_test = true,
                                     .depth_write = false,
                                     .depth_compare = render::DepthCompare::Less});
        const auto px = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.5F), unlit(0, 1, 0), 2U).ok());
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, -0.5F), unlit(1, 0, 0), 4U).ok());
        });
        CHECK(px[0] > 200);
        CHECK(px[1] < 10);
    }

    SUBCASE("override_cull selects front, back, or disabled") {
        const auto check_cull = [&](render::CullMode mode, bool expect_drawn) {
            render::Scene3D scene = base_scene();
            scene.camera_layer_mask = 1U;
            scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                         .layer_mask = 2U,
                                         .override_cull = mode});
            const auto px = render_center(scene, [&]() {
                CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(1, 0, 0), 2U).ok());
            });
            if (expect_drawn) {
                CHECK(px[0] > 200);
            } else {
                CHECK(px[0] < 10);
            }
        };
        check_cull(render::CullMode::Back, true);
        check_cull(render::CullMode::Front, false);
        check_cull(render::CullMode::Disabled, true);
    }

    SUBCASE("queue filters opaque, transparent, and all") {
        render::Scene3D scene = base_scene();
        scene.camera_layer_mask = 1U;
        scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                     .layer_mask = 2U,
                                     .queue = render::MeshPassQueue::Opaque});
        const auto px_o = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(1, 0, 0, 0.5F), 2U).ok());
        });
        CHECK(px_o[0] < 10);

        scene.mesh_passes[0].queue = render::MeshPassQueue::Transparent;
        const auto px_t = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(0, 1, 0), 2U).ok());
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.2F), unlit(1, 0, 0, 0.5F), 2U)
                      .ok());
        });
        CHECK(px_t[0] > 100);
        CHECK(px_t[1] < 10);

        scene.mesh_passes[0].queue = render::MeshPassQueue::All;
        const auto px_a = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(0, 1, 0), 2U).ok());
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.2F), unlit(1, 0, 0, 0.5F), 2U)
                      .ok());
        });
        CHECK(px_a[0] > 100);
        CHECK(px_a[1] > 100);
    }

    SUBCASE("named texture accumulation and screen effect read at same callback") {
        const auto sample_mask = dev->create_shader(compiled(
            render::ShaderSource{.path = "shaders/mp_sample_mask.hlsl",
                                 .code = R"(void fragment() { COLOR = texture(mask, SCREEN_UV); })",
                                 .type = render::ShaderType::Compositor,
                                 .params = {{.name = "mask", .components = 0, .slot = 0}}}));
        REQUIRE(sample_mask.ok());
        render::Scene3D scene = base_scene();
        scene.camera_layer_mask = 1U;
        scene.effect_textures.push_back(
            {.name = "mask", .format = render::CompositorTextureFormat::Rgba16f});
        scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                     .order = 0,
                                     .layer_mask = 2U,
                                     .output = 0,
                                     .clear_output = true,
                                     .clear_color = {0.0F, 0.0F, 1.0F, 1.0F},
                                     .depth_test = false,
                                     .depth_write = false});
        scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                     .order = 1,
                                     .layer_mask = 4U,
                                     .queue = render::MeshPassQueue::All,
                                     .output = 0,
                                     .clear_output = false,
                                     .depth_test = false,
                                     .depth_write = false});
        scene.effects.push_back({.shader = sample_mask.value(),
                                 .callback = render::EffectCallback::PostOpaque,
                                 .named_textures = {0, -1, -1, -1},
                                 .outputs = {-1, -2, -2, -2},
                                 .output_count = 1,
                                 .order = 2});
        const auto px = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(0, 1, 0), 2U).ok());
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(1, 0, 0, 0.5F), 4U).ok());
        });
        CHECK(px[0] > 100);
        CHECK(px[1] > 100);
        dev->destroy_shader(sample_mask.value());
    }

    SUBCASE("scaled named texture with depth disabled and history accumulation across frames") {
        const auto sample_hist = dev->create_shader(compiled(
            render::ShaderSource{.path = "shaders/mp_sample_hist.hlsl",
                                 .code = R"(void fragment() { COLOR = texture(hist, SCREEN_UV); })",
                                 .type = render::ShaderType::Compositor,
                                 .params = {{.name = "hist", .components = 0, .slot = 0}}}));
        REQUIRE(sample_hist.ok());
        render::Scene3D scene = base_scene();
        scene.camera_layer_mask = 1U;
        scene.effect_textures.push_back({.name = "hist",
                                         .format = render::CompositorTextureFormat::Rgba16f,
                                         .scale = 0.5F,
                                         .history = true});
        scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                     .order = 0,
                                     .layer_mask = 2U,
                                     .queue = render::MeshPassQueue::All,
                                     .output = 0,
                                     .clear_output = false,
                                     .depth_test = false,
                                     .depth_write = false});
        scene.effects.push_back({.shader = sample_hist.value(),
                                 .callback = render::EffectCallback::PostTransparent,
                                 .named_textures = {0, -1, -1, -1},
                                 .outputs = {-1, -2, -2, -2},
                                 .output_count = 1,
                                 .order = 0});
        const auto px1 = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(0, 1, 0), 2U).ok());
        });
        CHECK(px1[1] > 200);
        const auto px2 = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(1, 0, 0, 0.5F), 2U).ok());
        });
        CHECK(px2[0] > 100);
        CHECK(px2[1] > 100);
        scene.mesh_passes[0].clear_output = true;
        scene.mesh_passes[0].clear_color = {0.0F, 0.0F, 1.0F, 1.0F};
        const auto px3 = render_center(scene, [&]() {});
        CHECK(px3[0] < 10);
        CHECK(px3[1] < 10);
        CHECK(px3[2] > 200);
        scene.mesh_passes[0].clear_output = false;
        scene.effect_textures[0].format = render::CompositorTextureFormat::Rgba8;
        const auto px4 = render_center(scene, [&]() {});
        CHECK(px4[0] < 10);
        CHECK(px4[1] < 10);
        CHECK(px4[2] < 10);
        scene.effect_textures[0].scale = 1.0F;
        const auto px5 = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(0, 1, 0), 2U).ok());
        });
        CHECK(px5[1] > 200);
        scene.effect_textures[0].scale = 0.5F;
        const auto px6 = render_center(scene, [&]() {});
        CHECK(px6[1] < 10);
        dev->destroy_shader(sample_hist.value());
    }

    SUBCASE("interleaving order between screen effect and mesh pass") {
        const auto fill_blue = dev->create_shader(compiled(render::ShaderSource{
            .path = "shaders/mp_fill_blue.hlsl",
            .code = R"(void fragment() { COLOR = float4(0.0, 0.0, 1.0, 1.0); })",
            .type = render::ShaderType::Compositor,
            .params = {}}));
        REQUIRE(fill_blue.ok());
        render::Scene3D scene = base_scene();
        scene.camera_layer_mask = 1U;
        scene.effects.push_back({.shader = fill_blue.value(),
                                 .callback = render::EffectCallback::PostOpaque,
                                 .order = 0});
        scene.mesh_passes.push_back(
            {.callback = render::EffectCallback::PostOpaque, .order = 1, .layer_mask = 2U});
        const auto px_mesh_last = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(1, 0, 0), 2U).ok());
        });
        CHECK(px_mesh_last[0] > 200);
        CHECK(px_mesh_last[2] < 10);

        scene.effects[0].order = 0;
        scene.mesh_passes[0].order = 0;
        const auto px_tie_screen_last = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(1, 0, 0), 2U).ok());
        });
        CHECK(px_tie_screen_last[2] > 200);
        CHECK(px_tie_screen_last[0] < 10);
        dev->destroy_shader(fill_blue.value());
    }

    SUBCASE("cluster mesh participates in layer-filtered mesh pass") {
        const std::vector<render::Vertex3D> verts =
            quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 2.0F);
        const std::vector<std::uint32_t> indices{0, 1, 2, 3, 4, 5};
        const render::ClusterGroupDesc group{
            .center = {0, 0, 0}, .radius = 2.0F, .error = std::numeric_limits<float>::max()};
        const render::ClusterDesc cluster{.first_index = 0,
                                          .index_count = 6,
                                          .center = {0, 0, 0},
                                          .radius = 2.0F,
                                          .cone_cutoff = 1.0F,
                                          .refined = -1,
                                          .group = 0};
        const auto cmesh = dev->create_cluster_mesh({.vertices = verts,
                                                     .indices = indices,
                                                     .groups = std::span(&group, 1),
                                                     .clusters = std::span(&cluster, 1),
                                                     .low = {-1, -1, -0.1F},
                                                     .high = {1, 1, 0.1F}});
        REQUIRE(cmesh.ok());
        render::Scene3D scene = base_scene();
        scene.camera_layer_mask = 1U;
        scene.mesh_passes.push_back(
            {.callback = render::EffectCallback::PostOpaque, .layer_mask = 2U});
        const auto px = render_center(scene, [&]() {
            CHECK(dev->draw_cluster_mesh(cmesh.value(), placed(0, 0, 0, 0), unlit(0, 1, 0), {}, 2U)
                      .ok());
        });
        CHECK(px[1] > 200);

        render::Scene3D hzb_scene = base_scene();
        hzb_scene.camera_layer_mask = 1U;
        hzb_scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                         .layer_mask = 2U,
                                         .depth_test = true,
                                         .depth_write = false,
                                         .depth_compare = render::DepthCompare::Greater,
                                         .override_material = unlit(1, 0, 0)});
        render::ClusterDrawView cull_view;
        cull_view.camera = {0.0F, 0.0F, 2.0F};
        cull_view.projection = 16.0F;
        cull_view.height = 2.0F;
        cull_view.near = 0.1F;
        cull_view.scale = 1.0F;
        cull_view.enable_culling = true;
        cull_view.cull_back_faces = true;
        for (int f = 0; f < 2; ++f) {
            const auto hzb_px = render_center(hzb_scene, [&]() {
                CHECK(
                    dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.5F), unlit(0, 1, 0), 1U).ok());
                CHECK(dev->draw_cluster_mesh(cmesh.value(), placed(0, 0, 0, -0.5F), unlit(0, 0, 1),
                                             cull_view, 3U)
                          .ok());
            });
            CHECK(hzb_px[0] > 200);
        }
        dev->destroy_cluster_mesh(cmesh.value());
    }

    SUBCASE("default clear_color clears alpha to zero") {
        const auto show_alpha = dev->create_shader(compiled(render::ShaderSource{
            .path = "shaders/mp_show_alpha.hlsl",
            .code =
                R"(void fragment() { float a = texture(mask, SCREEN_UV).a; COLOR = float4(a, 0.0, 0.0, 1.0); })",
            .type = render::ShaderType::Compositor,
            .params = {{.name = "mask", .components = 0, .slot = 0}}}));
        REQUIRE(show_alpha.ok());
        render::Scene3D scene = base_scene();
        scene.effect_textures.push_back(
            {.name = "mask", .format = render::CompositorTextureFormat::Rgba8});
        scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                     .order = 0,
                                     .layer_mask = 2U,
                                     .output = 0,
                                     .clear_output = true,
                                     .depth_test = false,
                                     .depth_write = false});
        scene.effects.push_back({.shader = show_alpha.value(),
                                 .callback = render::EffectCallback::PostOpaque,
                                 .named_textures = {0, -1, -1, -1},
                                 .outputs = {-1, -2, -2, -2},
                                 .output_count = 1,
                                 .order = 1});
        const auto px = render_center(scene, [&]() {});
        CHECK(px[0] == 0);
        dev->destroy_shader(show_alpha.value());
    }

    SUBCASE("depth_test false with depth_write true writes depth unconditionally") {
        render::Scene3D scene = base_scene();
        scene.camera_layer_mask = 1U;
        scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                     .order = 0,
                                     .layer_mask = 2U,
                                     .depth_test = false,
                                     .depth_write = true});
        scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                     .order = 1,
                                     .layer_mask = 4U,
                                     .depth_test = true,
                                     .depth_write = false,
                                     .depth_compare = render::DepthCompare::Less});
        const auto px = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.8F), unlit(0, 1, 0), 1U).ok());
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.2F), unlit(1, 0, 0), 2U).ok());
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.5F), unlit(0, 0, 1), 4U).ok());
        });
        CHECK(px[2] > 200);
        CHECK(px[0] < 10);
        CHECK(px[1] < 10);
    }

    SUBCASE("depth_write true to unread transient texture is not dead-pass culled") {
        render::Scene3D scene = base_scene();
        scene.camera_layer_mask = 1U;
        scene.effect_textures.push_back({.name = "unread_mask"});
        scene.mesh_passes.push_back({.callback = render::EffectCallback::PreOpaque,
                                     .order = 0,
                                     .layer_mask = 2U,
                                     .output = 0,
                                     .clear_output = true,
                                     .depth_test = true,
                                     .depth_write = true,
                                     .depth_compare = render::DepthCompare::Less});
        const auto px = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.5F), unlit(0, 1, 0), 2U).ok());
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.0F), unlit(1, 0, 0), 1U).ok());
        });
        CHECK(px[0] < 10);
        CHECK(px[1] < 10);
        CHECK(px[2] < 10);
    }

    SUBCASE("queue filters source draw transparency before override_material") {
        render::Scene3D scene_xray = base_scene();
        scene_xray.camera_layer_mask = 1U;
        scene_xray.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                          .layer_mask = 2U,
                                          .queue = render::MeshPassQueue::Opaque,
                                          .depth_test = false,
                                          .depth_write = false,
                                          .override_material = unlit(1.0F, 0.0F, 0.0F, 0.5F)});
        const auto px_xray = render_center(scene_xray, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.5F), unlit(0, 1, 0), 1U).ok());
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.0F), unlit(0, 0, 1), 2U).ok());
        });
        CHECK(px_xray[0] > 100);
        CHECK(px_xray[1] > 100);

        render::Scene3D scene_mask = base_scene();
        scene_mask.camera_layer_mask = 1U;
        scene_mask.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                          .layer_mask = 2U,
                                          .queue = render::MeshPassQueue::Transparent,
                                          .depth_test = false,
                                          .depth_write = false,
                                          .override_material = unlit(1.0F, 0.0F, 0.0F, 1.0F)});
        const auto px_mask = render_center(scene_mask, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.0F), unlit(0, 1, 0, 0.5F), 2U)
                      .ok());
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.0F), unlit(0, 0, 1, 1.0F), 2U)
                      .ok());
        });
        CHECK(px_mask[0] > 200);
        CHECK(px_mask[1] < 10);
        CHECK(px_mask[2] < 10);
    }

    SUBCASE("clear_output on screen replaces prior color") {
        render::Scene3D scene = base_scene();
        scene.camera_layer_mask = 1U;
        scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                     .layer_mask = 2U,
                                     .output = render::kCompositorOutputScreen,
                                     .clear_output = true,
                                     .clear_color = {0.0F, 0.0F, 1.0F, 1.0F},
                                     .depth_test = false,
                                     .depth_write = false});
        const auto px = render_center(scene, [&]() {
            CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.0F), unlit(1, 0, 0), 1U).ok());
        });
        CHECK(px[0] < 10);
        CHECK(px[1] < 10);
        CHECK(px[2] > 200);
    }

    SUBCASE("fixed-size larger and half-scale named textures work safely with SSAO enabled") {
        const auto sample_mask = dev->create_shader(compiled(
            render::ShaderSource{.path = "shaders/mp_ssao_mask.hlsl",
                                 .code = R"(void fragment() { COLOR = texture(mask, SCREEN_UV); })",
                                 .type = render::ShaderType::Compositor,
                                 .params = {{.name = "mask", .components = 0, .slot = 0}}}));
        REQUIRE(sample_mask.ok());
        render::Material3D lit_mat;
        lit_mat.albedo = {0.2F, 0.9F, 0.3F, 1.0F};
        lit_mat.unshaded = false;
        render::Light3D sun;
        sun.type = render::LightType::Directional;
        sun.direction = {0.0F, 0.0F, -1.0F};
        sun.color = {1.0F, 1.0F, 1.0F};
        sun.energy = 2.0F;

        for (const render::CompositorTextureDesc& desc :
             {render::CompositorTextureDesc{.name = "mask",
                                            .format = render::CompositorTextureFormat::Rgba16f,
                                            .width = 64,
                                            .height = 64},
              render::CompositorTextureDesc{.name = "mask",
                                            .format = render::CompositorTextureFormat::Rgba16f,
                                            .scale = 0.5F}}) {
            render::Scene3D scene = base_scene();
            scene.camera_layer_mask = 1U;
            scene.ssao.enabled = true;
            scene.ssao.intensity = 2.0F;
            scene.lights.push_back(sun);
            scene.effect_textures.push_back(desc);
            scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                         .order = 0,
                                         .layer_mask = 2U,
                                         .output = 0,
                                         .clear_output = true,
                                         .depth_test = false,
                                         .depth_write = false});
            scene.effects.push_back({.shader = sample_mask.value(),
                                     .callback = render::EffectCallback::PostOpaque,
                                     .named_textures = {0, -1, -1, -1},
                                     .outputs = {-1, -2, -2, -2},
                                     .output_count = 1,
                                     .order = 1});
            const auto px = render_center(scene, [&]() {
                CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.0F), lit_mat, 1U).ok());
                CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.0F), lit_mat, 2U).ok());
            });
            CHECK(px[1] > 100);
        }
        dev->destroy_shader(sample_mask.value());
    }

    SUBCASE("R8, R16f, and Rg16f mesh-pass outputs quantize channels") {
        const auto show_mask = dev->create_shader(compiled(
            render::ShaderSource{.path = "shaders/mp_quant.hlsl",
                                 .code = R"(void fragment() { COLOR = texture(mask, SCREEN_UV); })",
                                 .type = render::ShaderType::Compositor,
                                 .params = {{.name = "mask", .components = 0, .slot = 0}}}));
        REQUIRE(show_mask.ok());
        const auto run_fmt = [&](render::CompositorTextureFormat fmt) {
            render::Scene3D scene = base_scene();
            scene.camera_layer_mask = 1U;
            scene.effect_textures.push_back({.name = "mask", .format = fmt});
            scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                         .order = 0,
                                         .layer_mask = 2U,
                                         .output = 0,
                                         .clear_output = true,
                                         .depth_test = false,
                                         .depth_write = false});
            scene.effects.push_back({.shader = show_mask.value(),
                                     .callback = render::EffectCallback::PostOpaque,
                                     .named_textures = {0, -1, -1, -1},
                                     .outputs = {-1, -2, -2, -2},
                                     .output_count = 1,
                                     .order = 1});
            return render_center(scene, [&]() {
                CHECK(dev->draw_mesh(plane.value(), placed(0, 0, 0, 0.0F),
                                     unlit(0.5F, 0.6F, 0.7F, 1.0F), 2U)
                          .ok());
            });
        };
        const auto px_r8 = run_fmt(render::CompositorTextureFormat::R8);
        CHECK(px_r8[0] > 100);
        CHECK(px_r8[1] == 0);
        CHECK(px_r8[2] == 0);

        const auto px_r16f = run_fmt(render::CompositorTextureFormat::R16f);
        CHECK(px_r16f[0] > 100);
        CHECK(px_r16f[1] == 0);
        CHECK(px_r16f[2] == 0);

        const auto px_rg16f = run_fmt(render::CompositorTextureFormat::Rg16f);
        CHECK(px_rg16f[0] > 100);
        CHECK(px_rg16f[1] > 100);
        CHECK(px_rg16f[2] == 0);

        dev->destroy_shader(show_mask.value());
    }

    dev->destroy_mesh(plane.value());
    dev->destroy_texture(target.value());
}

TEST_CASE("scene3d renderer integrates pipeline mesh passes, overrides, code, and occlusion") {
    Scene scene;
    scene.files["fx/xray.pipeline.json"] = R"({
        "effects": [
            {"name": "xray_std", "kind": "mesh_pass", "effect_callback_type": "post_opaque",
             "layer_mask": 2, "depth_compare": "greater", "depth_write": false,
             "material": "mat/xray.standard_material.json", "code": "rg_sp04_toggle"},
            {"name": "xray_spatial", "kind": "mesh_pass", "effect_callback_type": "post_opaque",
             "layer_mask": 4, "material": "mat/sp.material.json"},
            {"name": "xray_bad", "kind": "mesh_pass", "effect_callback_type": "post_opaque",
             "layer_mask": 8, "material": "mat/comp.material.json"}
        ]
    })";
    scene.create("camera",
                 R"({"Transform3D": {"position": [0, 0, 3]},
                     "Camera3D": {"layer_filter": 1, "compositor": "fx/xray.pipeline.json"}})");
    scene.create("env", R"({"Environment3D": {"background_mode": "color",
                                              "background_color": [0, 0, 0, 1]}})");
    scene.create("wall",
                 R"({"Transform3D": {"position": [0, 0, 0]},
                     "Model3D": {"layers": 1, "cast_shadow": "off"},
                     "BoxGeometry": {"size": [4, 4, 0.2]},
                     "Occluder3D": {}})");
    scene.create("hidden",
                 R"({"Transform3D": {"position": [0, 0, -1]},
                     "Model3D": {"layers": 2, "cast_shadow": "off"},
                     "BoxGeometry": {"size": [1, 1, 1]}})");

    const auto dev = render::create_null_device();
    const auto sp_shader = dev->create_shader(compiled(
        render::ShaderSource{.path = "shaders/rg_sp04_spatial.hlsl",
                             .code = R"(void fragment() { ALBEDO = float3(1.0, 0.0, 0.0); })",
                             .type = render::ShaderType::Spatial,
                             .params = {}}));
    const auto comp_shader = dev->create_shader(compiled(tint()));
    REQUIRE(sp_shader.ok());
    REQUIRE(comp_shader.ok());

    int code_calls = 0;
    bool enable_xray = true;
    scene3d::add_compositor_code("rg_sp04_toggle",
                                 [&](const world::World&, scene3d::PipelineEffect& effect) {
                                     ++code_calls;
                                     effect.enabled = enable_xray;
                                 });

    scene3d::Renderer renderer(*dev, nullptr);
    renderer.set_override_materials([&](const std::string& path,
                                        const std::map<std::string, json::Value>&,
                                        double) -> slash::Result<scene3d::OverrideMaterial> {
        scene3d::OverrideMaterial out;
        if (path == "mat/xray.standard_material.json") {
            world::Surface3D std_mat;
            std_mat.albedo_color = {1.0F, 0.0F, 0.0F, 1.0F};
            std_mat.shading = "unshaded";
            out.standard = std_mat;
        } else if (path == "mat/sp.material.json") {
            out.type = render::ShaderType::Spatial;
            out.shader = sp_shader.value();
        } else {
            out.type = render::ShaderType::Compositor;
            out.shader = comp_shader.value();
        }
        return out;
    });

    const auto frame =
        renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, {}, {}, {},
                         render::RenderMethod::ForwardPlus, false, false, std::nullopt,
                         render::DecalFilter::LinearMipmaps, {}, 1.0F, {.enabled = true});
    REQUIRE(frame.has_value());
    CHECK(code_calls == 1);
    CHECK(frame->scene.camera_layer_mask == 1U);
    REQUIRE(frame->scene.mesh_passes.size() == 2);
    CHECK(frame->scene.mesh_passes[0].layer_mask == 2U);
    CHECK(frame->scene.mesh_passes[0].order == 0U);
    CHECK(frame->scene.mesh_passes[0].depth_compare == render::DepthCompare::Greater);
    REQUIRE(frame->scene.mesh_passes[0].override_material.has_value());
    CHECK(frame->scene.mesh_passes[0].override_material->unshaded);
    CHECK(frame->scene.mesh_passes[1].layer_mask == 4U);
    CHECK(frame->scene.mesh_passes[1].order == 1U);
    REQUIRE(frame->scene.mesh_passes[1].override_material.has_value());
    CHECK(frame->scene.mesh_passes[1].override_material->shader == sp_shader.value());
    CHECK(renderer.occluded() == 0U);
    CHECK(std::ranges::any_of(renderer.problems(), [](const scene3d::Problem& p) {
        return p.message.find("xray_bad") != std::string::npos;
    }));

    enable_xray = false;
    code_calls = 0;
    const auto frame_off = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
    REQUIRE(frame_off.has_value());
    CHECK(code_calls == 1);
    REQUIRE(frame_off->scene.mesh_passes.size() == 1);
    CHECK(frame_off->scene.mesh_passes[0].layer_mask == 4U);

    code_calls = 0;
    const auto frame_compat = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 0.0, {}, {},
                                               {}, {}, render::RenderMethod::Compatibility);
    REQUIRE(frame_compat.has_value());
    CHECK(code_calls == 1);
    REQUIRE(frame_compat->scene.mesh_passes.size() == 1);
    CHECK(frame_compat->scene.mesh_passes[0].layer_mask == 4U);
    CHECK(frame_compat->scene.camera_layer_mask == 1U);

    scene3d::add_compositor_code("rg_sp04_toggle", {});
    dev->destroy_shader(sp_shader.value());
    dev->destroy_shader(comp_shader.value());
}

TEST_CASE("scene3d renderer preserves mesh passes without override loader, scales overrides, "
          "and captures reflection probes with probe layer_filter") {
    SUBCASE("missing override_materials keeps earlier material-less mesh passes") {
        Scene scene;
        scene.files["fx/mixed.pipeline.json"] = R"({
            "effects": [
                {"name": "plain_mp", "kind": "mesh_pass", "effect_callback_type": "post_opaque",
                 "layer_mask": 2},
                {"name": "screen_fx", "effect_callback_type": "post_opaque",
                 "material": "fx/tint.material.json"}
            ]
        })";
        scene.create("camera",
                     R"({"Transform3D": {"position": [0, 0, 3]},
                         "Camera3D": {"layer_filter": 1, "compositor": "fx/mixed.pipeline.json"}})");
        scene.create("box",
                     R"({"Transform3D": {"position": [0, 0, 0]},
                         "Model3D": {"layers": 2},
                         "BoxGeometry": {"size": [1, 1, 1]}})");
        const auto dev = render::create_null_device();
        scene3d::Renderer renderer(*dev, nullptr);
        const auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
        REQUIRE(frame.has_value());
        REQUIRE(frame->scene.mesh_passes.size() == 1);
        CHECK(frame->scene.mesh_passes[0].layer_mask == 2U);
        CHECK(frame->scene.effects.empty());
        CHECK(std::ranges::any_of(renderer.problems(), [](const scene3d::Problem& p) {
            return p.message.find("screen_fx") != std::string::npos;
        }));
    }

    SUBCASE("override_material receives exposure emission scaling and time/wind constants") {
        Scene scene;
        scene.files["fx/ovr.pipeline.json"] = R"({
            "effects": [
                {"name": "std_mp", "kind": "mesh_pass", "effect_callback_type": "post_opaque",
                 "layer_mask": 2, "material": "mat/emit.standard_material.json"},
                {"name": "sp_mp", "kind": "mesh_pass", "effect_callback_type": "post_opaque",
                 "layer_mask": 4, "material": "mat/wind.material.json"}
            ]
        })";
        scene.create("camera",
                     R"({"Transform3D": {"position": [0, 0, 3]},
                         "Camera3D": {"layer_filter": 1, "compositor": "fx/ovr.pipeline.json"},
                         "CameraLens": {"exposure_multiplier": 2.5}})");
        scene.create("wind",
                     R"({"Transform3D": {},
                         "WindSource3D": {"strength": 4.0, "min_gust_amount": 0.0,
                                          "max_gust_amount": 0.0, "turbulence": 0.0}})");
        const auto dev = render::create_null_device();
        const auto sp_shader = dev->create_shader(compiled(
            render::ShaderSource{.path = "shaders/rg_sp04_wind.hlsl",
                                 .code = R"(void fragment() { ALBEDO = float3(1.0, 1.0, 1.0); })",
                                 .type = render::ShaderType::Spatial,
                                 .params = {}}));
        REQUIRE(sp_shader.ok());
        scene3d::Renderer renderer(*dev, nullptr);
        renderer.set_override_materials([&](const std::string& path,
                                            const std::map<std::string, json::Value>&,
                                            double) -> slash::Result<scene3d::OverrideMaterial> {
            scene3d::OverrideMaterial out;
            if (path == "mat/emit.standard_material.json") {
                world::Surface3D std_mat;
                std_mat.emission_enabled = true;
                std_mat.emission_energy_multiplier = 2.0F;
                out.standard = std_mat;
            } else {
                out.type = render::ShaderType::Spatial;
                out.shader = sp_shader.value();
                out.constants.at(render::kShaderTimeConstant)[0] = 10.0F;
            }
            return out;
        });
        const auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {}, {}, 10.0);
        REQUIRE(frame.has_value());
        REQUIRE(frame->scene.mesh_passes.size() == 2);
        REQUIRE(frame->scene.mesh_passes[0].override_material.has_value());
        CHECK(frame->scene.mesh_passes[0].override_material->emission_energy ==
              doctest::Approx(5.0F));
        REQUIRE(frame->scene.mesh_passes[1].override_material.has_value());
        CHECK(frame->scene.mesh_passes[1].override_material->shader_constants.at(
                  render::kShaderTimeConstant)[1] == doctest::Approx(10.0F));
        const auto& wind_const = frame->scene.mesh_passes[1].override_material->shader_constants.at(
            render::kShaderWindConstant);
        const float wind_len =
            std::sqrt((wind_const[0] * wind_const[0]) + (wind_const[1] * wind_const[1]) +
                      (wind_const[2] * wind_const[2]));
        CHECK(wind_len == doctest::Approx(4.0F));
        dev->destroy_shader(sp_shader.value());
    }

    SUBCASE("reflection probe capture uses probe layer_filter instead of camera layer_filter") {
        Scene scene;
        scene.files["fx/probe_mp.pipeline.json"] = R"({
            "effects": [
                {"name": "mp", "kind": "mesh_pass", "effect_callback_type": "post_opaque",
                 "layer_mask": 2, "queue": "transparent"}
            ]
        })";
        scene.create("camera",
                     R"({"Transform3D": {"position": [0, 1, 3], "rotation": [-0.3, 0, 0]},
                "Camera3D": {"layer_filter": 1, "compositor": "fx/probe_mp.pipeline.json"}})");
        scene.create("env", R"({"Environment3D": {
            "background_mode": "color", "background_color": [0, 0, 0, 1],
            "ambient_light_source": "color", "ambient_light_color": [1, 1, 1, 1],
            "ambient_light_energy": 0.3}})");
        scene.create("floor", R"({"Transform3D": {"position": [0, -0.1, 0]},
            "Model3D": {"layers": 1},
            "BoxGeometry": {"size": [8, 0.2, 8]},
            "Surface3D": {"metallic": 1, "roughness": 0.05}})");
        scene.create("glow", R"({"Transform3D": {"position": [0, 0.5, -1]},
            "Model3D": {"layers": 2},
            "BoxGeometry": {},
            "Surface3D": {"albedo_color": [0, 0, 0, 1],
                          "emission_enabled": true, "emission": [0, 1, 0, 1]}})");
        scene.create("probe", R"({"Transform3D": {"position": [0, 0.5, 0]},
            "ReflectionProbe": {"size": [8, 4, 8], "layer_filter": 2}})");
        const auto dev = render::create_software_device();
        const auto target =
            dev->create_texture({.width = 64, .height = 64, .render_target = true}, {});
        REQUIRE(target.ok());
        scene3d::Renderer renderer(*dev, nullptr);
        const auto frame = renderer.prepare(scene.world, 64.0F, 64.0F, 1.0, {});
        REQUIRE(frame.has_value());
        REQUIRE(frame->scene.reflections.atlas != render::TextureId::None);
        render::Frame draw_frame{
            .target = target.value(), .clear = frame->clear, .scene = frame->scene};
        REQUIRE(dev->begin_frame(draw_frame).ok());
        REQUIRE(renderer.draw().ok());
        REQUIRE(dev->end_frame().ok());
        const auto img = dev->read_texture(target.value());
        REQUIRE(img.ok());
        int max_green = 0;
        for (std::uint32_t y = 32; y < 64; ++y) {
            max_green = std::max(max_green, pixel(img.value(), 32, y)[1]);
        }
        CHECK(max_green > 80);
        dev->destroy_texture(target.value());
    }
}

TEST_CASE("GPU devices match software device for layer-filtered mesh passes") {
    const auto devices = slash::test::hardware_devices();
    if (devices.empty()) {
        return;
    }

    const auto same_pixel = [](const render::Image& a, const render::Image& b, std::uint32_t x,
                               std::uint32_t y, int tol = 4) {
        const auto pa = pixel(a, x, y);
        const auto pb = pixel(b, x, y);
        const std::size_t off = ((std::size_t{y} * a.width) + x) * 4;
        const int aa = a.pixels[off + 3];
        const int ab = b.pixels[off + 3];
        return std::abs(pa[0] - pb[0]) <= tol && std::abs(pa[1] - pb[1]) <= tol &&
               std::abs(pa[2] - pb[2]) <= tol && std::abs(aa - ab) <= tol;
    };

    const auto same_image = [&](const render::Image& a, const render::Image& b, int tol = 4) {
        REQUIRE(a.width == b.width);
        REQUIRE(a.height == b.height);
        for (std::uint32_t y = 0; y < a.height; ++y) {
            for (std::uint32_t x = 0; x < a.width; ++x) {
                if (!same_pixel(a, b, x, y, tol)) {
                    const auto pa = pixel(a, x, y);
                    const auto pb = pixel(b, x, y);
                    CAPTURE(x);
                    CAPTURE(y);
                    CAPTURE(pa[0]);
                    CAPTURE(pa[1]);
                    CAPTURE(pa[2]);
                    CAPTURE(pb[0]);
                    CAPTURE(pb[1]);
                    CAPTURE(pb[2]);
                    return false;
                }
            }
        }
        return true;
    };

    const auto base_scene = []() {
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera = render::look_at({0.0F, 0.0F, 2.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
        scene.post.tonemapper = render::Tonemapper::Linear;
        return scene;
    };
    const auto unlit = [](float r, float g, float b, float a = 1.0F) {
        render::Material3D mat;
        mat.albedo = {r, g, b, a};
        mat.unshaded = true;
        mat.transparency = a < 1.0F ? render::Transparency::Alpha : render::Transparency::Disabled;
        return mat;
    };

    const render::CompiledShader sample_mask = compiled(
        render::ShaderSource{.path = "shaders/gpu_mp_sample_mask.hlsl",
                             .code = R"(void fragment() { COLOR = texture(mask, SCREEN_UV); })",
                             .type = render::ShaderType::Compositor,
                             .params = {{.name = "mask", .components = 0, .slot = 0}}});
    const render::CompiledShader screen_tint =
        compiled(render::ShaderSource{.path = "shaders/gpu_mp_tint.hlsl",
                                      .code = R"(void fragment() { COLOR.rgb = COLOR.rgb * 0.5; })",
                                      .type = render::ShaderType::Compositor,
                                      .params = {}});
    const render::CompiledShader uv_spatial =
        compiled(render::ShaderSource{.path = "shaders/gpu_mp_uv_spatial.hlsl",
                                      .code = R"(void fragment() {
    float2 u = frac(UV);
    ALBEDO = float3(u.x, u.y, 0.25);
})",
                                      .type = render::ShaderType::Spatial,
                                      .params = {}});

    const std::vector<render::Vertex3D> quad_verts =
        quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 2.0F);

    const auto render_with = [&](render::RenderDevice& dev, std::uint32_t w, std::uint32_t h,
                                 const render::Scene3D& scene, auto&& submit_draws) {
        auto target = dev.create_texture({.width = w, .height = h, .render_target = true}, {});
        REQUIRE(target.ok());
        REQUIRE(
            dev.begin_frame(
                   {.target = target.value(), .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
        submit_draws();
        REQUIRE(dev.end_frame().ok());
        auto img = dev.read_texture(target.value());
        REQUIRE(img.ok());
        dev.destroy_texture(target.value());
        return img.value();
    };

    const auto sw = render::create_software_device();

    for (const auto& gpu : devices) {
        if (gpu->backend() == render::Backend::OpenGl ||
            gpu->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(render::backend_name(gpu->backend()));

        SUBCASE("layer isolation and empty main camera pass match software") {
            const auto run = [&](render::RenderDevice& dev) {
                auto plane = dev.create_mesh(quad_verts, {});
                REQUIRE(plane.ok());
                render::Scene3D scene = base_scene();
                scene.camera_layer_mask = 1U;
                scene.mesh_passes.push_back(
                    {.callback = render::EffectCallback::PostOpaque, .layer_mask = 2U});
                auto img = render_with(dev, 32, 32, scene, [&]() {
                    CHECK(
                        dev.draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(0, 1, 0), 2U).ok());
                });
                dev.destroy_mesh(plane.value());
                return img;
            };
            const auto sw_img = run(*sw);
            const auto gpu_img = run(*gpu);
            CHECK(same_image(sw_img, gpu_img));
            CHECK(pixel(gpu_img, 16, 16)[1] > 230);
        }

        SUBCASE("x-ray behind occluder with opaque and alpha override on opaque queue matches") {
            const auto run = [&](render::RenderDevice& dev, float override_alpha) {
                auto plane = dev.create_mesh(quad_verts, {});
                REQUIRE(plane.ok());
                render::Scene3D scene = base_scene();
                scene.camera_layer_mask = 1U;
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                             .layer_mask = 2U,
                                             .queue = render::MeshPassQueue::Opaque,
                                             .depth_test = true,
                                             .depth_write = false,
                                             .depth_compare = render::DepthCompare::Greater,
                                             .override_material = unlit(1, 0, 0, override_alpha)});
                auto img = render_with(dev, 32, 32, scene, [&]() {
                    CHECK(dev.draw_mesh(plane.value(), placed(0, 0, 0, 0.5F), unlit(0, 1, 0), 1U)
                              .ok());
                    CHECK(dev.draw_mesh(plane.value(), placed(0, 0, 0, -0.5F), unlit(0, 0, 1), 2U)
                              .ok());
                });
                dev.destroy_mesh(plane.value());
                return img;
            };
            CHECK(same_image(run(*sw, 1.0F), run(*gpu, 1.0F)));
            CHECK(same_image(run(*sw, 0.5F), run(*gpu, 0.5F)));
        }

        SUBCASE("depth_test false with depth_write true and unread transient depth pass match") {
            const auto run_overwrite = [&](render::RenderDevice& dev) {
                auto plane = dev.create_mesh(quad_verts, {});
                REQUIRE(plane.ok());
                render::Scene3D scene = base_scene();
                scene.camera_layer_mask = 1U;
                scene.effect_textures.push_back({.name = "unread_mask"});
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                             .order = 0,
                                             .layer_mask = 2U,
                                             .output = 0,
                                             .clear_output = true,
                                             .depth_test = false,
                                             .depth_write = true});
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                             .order = 1,
                                             .layer_mask = 4U,
                                             .depth_test = true,
                                             .depth_write = false,
                                             .depth_compare = render::DepthCompare::Less});
                auto img = render_with(dev, 32, 32, scene, [&]() {
                    CHECK(dev.draw_mesh(plane.value(), placed(0, 0, 0, 0.8F), unlit(0, 1, 0), 1U)
                              .ok());
                    CHECK(dev.draw_mesh(plane.value(), placed(0, 0, 0, 0.2F), unlit(1, 0, 0), 2U)
                              .ok());
                    CHECK(dev.draw_mesh(plane.value(), placed(0, 0, 0, 0.5F), unlit(0, 0, 1), 4U)
                              .ok());
                });
                dev.destroy_mesh(plane.value());
                return img;
            };
            const auto sw_ov = run_overwrite(*sw);
            const auto gpu_ov = run_overwrite(*gpu);
            CHECK(same_image(sw_ov, gpu_ov));
            CHECK(pixel(gpu_ov, 16, 16)[2] > 200);

            const auto run_preopaque_unread = [&](render::RenderDevice& dev) {
                auto plane = dev.create_mesh(quad_verts, {});
                REQUIRE(plane.ok());
                render::Scene3D scene = base_scene();
                scene.camera_layer_mask = 1U;
                scene.effect_textures.push_back({.name = "unread_pre_mask"});
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PreOpaque,
                                             .order = 0,
                                             .layer_mask = 2U,
                                             .output = 0,
                                             .clear_output = true,
                                             .depth_test = true,
                                             .depth_write = true});
                auto img = render_with(dev, 32, 32, scene, [&]() {
                    CHECK(dev.draw_mesh(plane.value(), placed(0, 0, 0, 0.9F), unlit(1, 0, 0), 2U)
                              .ok());
                    CHECK(dev.draw_mesh(plane.value(), placed(0, 0, 0, 0.5F), unlit(0, 1, 0), 1U)
                              .ok());
                });
                dev.destroy_mesh(plane.value());
                return img;
            };
            const auto sw_pre = run_preopaque_unread(*sw);
            const auto gpu_pre = run_preopaque_unread(*gpu);
            CHECK(same_image(sw_pre, gpu_pre));
            CHECK(pixel(gpu_pre, 16, 16)[1] < 10);
        }

        SUBCASE("override_cull and spatial/standard override_material with non-default uv1 match") {
            const auto run_cull = [&](render::RenderDevice& dev, render::CullMode mode) {
                auto plane = dev.create_mesh(quad_verts, {});
                REQUIRE(plane.ok());
                render::Scene3D scene = base_scene();
                scene.camera_layer_mask = 1U;
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                             .layer_mask = 2U,
                                             .override_cull = mode});
                auto img = render_with(dev, 32, 32, scene, [&]() {
                    CHECK(
                        dev.draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(1, 0, 0), 2U).ok());
                });
                dev.destroy_mesh(plane.value());
                return img;
            };
            CHECK(same_image(run_cull(*sw, render::CullMode::Back),
                             run_cull(*gpu, render::CullMode::Back)));
            CHECK(same_image(run_cull(*sw, render::CullMode::Front),
                             run_cull(*gpu, render::CullMode::Front)));
            CHECK(same_image(run_cull(*sw, render::CullMode::Disabled),
                             run_cull(*gpu, render::CullMode::Disabled)));

            const auto run_uv = [&](render::RenderDevice& dev, bool use_spatial) {
                auto plane = dev.create_mesh(quad_verts, {});
                REQUIRE(plane.ok());
                render::Image checker{
                    .width = 2,
                    .height = 2,
                    .pixels = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 0, 255}};
                auto tex = dev.create_texture(
                    {.width = 2, .height = 2, .filter = render::Filter::Nearest}, checker.pixels);
                REQUIRE(tex.ok());
                render::ShaderId sh = render::ShaderId::None;
                if (use_spatial) {
                    auto made = dev.create_shader(uv_spatial);
                    REQUIRE(made.ok());
                    sh = made.value();
                }
                render::Material3D override_mat = unlit(1, 1, 1);
                override_mat.uv1_scale = {2.0F, 2.0F};
                override_mat.uv1_offset = {0.25F, 0.5F};
                if (use_spatial) {
                    override_mat.shader = sh;
                } else {
                    override_mat.albedo_texture = {.texture = tex.value(), .repeat = true};
                }
                render::Scene3D scene = base_scene();
                scene.camera_layer_mask = 1U;
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                             .layer_mask = 2U,
                                             .override_material = override_mat});
                auto img = render_with(dev, 32, 32, scene, [&]() {
                    CHECK(
                        dev.draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(0, 0, 0), 2U).ok());
                });
                if (sh != render::ShaderId::None) {
                    dev.destroy_shader(sh);
                }
                dev.destroy_texture(tex.value());
                dev.destroy_mesh(plane.value());
                return img;
            };
            CHECK(same_image(run_uv(*sw, false), run_uv(*gpu, false), 8));
            CHECK(same_image(run_uv(*sw, true), run_uv(*gpu, true), 8));
        }

        SUBCASE("named texture accumulation and screen effect ordering at same callback match") {
            const auto run = [&](render::RenderDevice& dev, bool tint_before) {
                auto plane = dev.create_mesh(quad_verts, {});
                auto s_mask = dev.create_shader(sample_mask);
                auto s_tint = dev.create_shader(screen_tint);
                REQUIRE(plane.ok());
                REQUIRE(s_mask.ok());
                REQUIRE(s_tint.ok());
                render::Scene3D scene = base_scene();
                scene.camera_layer_mask = 1U;
                if (tint_before) {
                    scene.effects.push_back({.shader = s_tint.value(),
                                             .callback = render::EffectCallback::PostOpaque,
                                             .outputs = {-1, -2, -2, -2},
                                             .output_count = 1,
                                             .order = 0});
                    scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                                 .order = 1,
                                                 .layer_mask = 2U,
                                                 .queue = render::MeshPassQueue::All});
                } else {
                    scene.effect_textures.push_back(
                        {.name = "mask", .format = render::CompositorTextureFormat::Rgba16f});
                    scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                                 .order = 0,
                                                 .layer_mask = 2U,
                                                 .output = 0,
                                                 .clear_output = true,
                                                 .clear_color = {0.0F, 0.0F, 1.0F, 1.0F},
                                                 .depth_test = false,
                                                 .depth_write = false});
                    scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                                 .order = 1,
                                                 .layer_mask = 4U,
                                                 .queue = render::MeshPassQueue::All,
                                                 .output = 0,
                                                 .clear_output = false,
                                                 .depth_test = false,
                                                 .depth_write = false});
                    scene.effects.push_back({.shader = s_mask.value(),
                                             .callback = render::EffectCallback::PostOpaque,
                                             .named_textures = {0, -1, -1, -1},
                                             .outputs = {-1, -2, -2, -2},
                                             .output_count = 1,
                                             .order = 2});
                }
                auto img = render_with(dev, 32, 32, scene, [&]() {
                    CHECK(
                        dev.draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(0, 1, 0), 1U).ok());
                    CHECK(
                        dev.draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(0, 1, 0), 2U).ok());
                    CHECK(dev.draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(1, 0, 0, 0.5F), 4U)
                              .ok());
                });
                dev.destroy_shader(s_tint.value());
                dev.destroy_shader(s_mask.value());
                dev.destroy_mesh(plane.value());
                return img;
            };
            CHECK(same_image(run(*sw, false), run(*gpu, false), 6));
            CHECK(same_image(run(*sw, true), run(*gpu, true), 6));
        }

        SUBCASE("history texture accumulation and format reset match across frames") {
            const auto run = [&](render::RenderDevice& dev) {
                auto plane = dev.create_mesh(quad_verts, {});
                auto s_mask = dev.create_shader(sample_mask);
                auto target =
                    dev.create_texture({.width = 32, .height = 32, .render_target = true}, {});
                REQUIRE(plane.ok());
                REQUIRE(s_mask.ok());
                REQUIRE(target.ok());
                render::Scene3D scene = base_scene();
                scene.camera_layer_mask = 1U;
                scene.effect_textures.push_back({.name = "hist",
                                                 .format = render::CompositorTextureFormat::Rgba16f,
                                                 .scale = 0.5F,
                                                 .history = true});
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                             .order = 0,
                                             .layer_mask = 2U,
                                             .queue = render::MeshPassQueue::All,
                                             .output = 0,
                                             .clear_output = false,
                                             .depth_test = false,
                                             .depth_write = false});
                scene.effects.push_back({.shader = s_mask.value(),
                                         .callback = render::EffectCallback::PostTransparent,
                                         .named_textures = {0, -1, -1, -1},
                                         .outputs = {-1, -2, -2, -2},
                                         .output_count = 1,
                                         .order = 0});
                std::vector<render::Image> frames;
                const auto draw_one = [&](const render::Material3D& mat, bool draw_it) {
                    REQUIRE(dev.begin_frame({.target = target.value(),
                                             .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                                             .scene = scene})
                                .ok());
                    if (draw_it) {
                        CHECK(dev.draw_mesh(plane.value(), placed(0, 0, 0, 0), mat, 2U).ok());
                    }
                    REQUIRE(dev.end_frame().ok());
                    auto img = dev.read_texture(target.value());
                    REQUIRE(img.ok());
                    frames.push_back(img.value());
                };
                draw_one(unlit(0, 1, 0), true);
                draw_one(unlit(1, 0, 0, 0.5F), true);
                scene.effect_textures[0].format = render::CompositorTextureFormat::Rgba8;
                draw_one(unlit(0, 0, 1), false);
                dev.destroy_texture(target.value());
                dev.destroy_shader(s_mask.value());
                dev.destroy_mesh(plane.value());
                return frames;
            };
            const auto sw_frames = run(*sw);
            const auto gpu_frames = run(*gpu);
            REQUIRE(sw_frames.size() == gpu_frames.size());
            for (std::size_t i = 0; i < sw_frames.size(); ++i) {
                CHECK(same_image(sw_frames[i], gpu_frames[i], 6));
            }
        }

        SUBCASE("mismatched-size named textures with SSAO enabled match software") {
            const auto run = [&](render::RenderDevice& dev, std::uint32_t fixed_w,
                                 std::uint32_t fixed_h, float scale) {
                auto plane = dev.create_mesh(quad_verts, {});
                auto s_mask = dev.create_shader(sample_mask);
                REQUIRE(plane.ok());
                REQUIRE(s_mask.ok());
                render::Scene3D scene = base_scene();
                scene.camera_layer_mask = 1U;
                scene.ssao.enabled = true;
                scene.effect_textures.push_back({.name = "sized",
                                                 .format = render::CompositorTextureFormat::Rgba16f,
                                                 .scale = scale,
                                                 .width = fixed_w,
                                                 .height = fixed_h});
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                             .order = 0,
                                             .layer_mask = 2U,
                                             .output = 0,
                                             .clear_output = true,
                                             .depth_test = false,
                                             .depth_write = false});
                scene.effects.push_back({.shader = s_mask.value(),
                                         .callback = render::EffectCallback::PostOpaque,
                                         .named_textures = {0, -1, -1, -1},
                                         .outputs = {-1, -2, -2, -2},
                                         .output_count = 1,
                                         .order = 1});
                auto img = render_with(dev, 32, 32, scene, [&]() {
                    CHECK(
                        dev.draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(0, 1, 0), 1U).ok());
                    CHECK(
                        dev.draw_mesh(plane.value(), placed(0, 0, 0, 0), unlit(1, 0, 0), 2U).ok());
                });
                dev.destroy_shader(s_mask.value());
                dev.destroy_mesh(plane.value());
                return img;
            };
            CHECK(same_image(run(*sw, 0, 0, 0.5F), run(*gpu, 0, 0, 0.5F), 6));
            CHECK(same_image(run(*sw, 64, 64, 1.0F), run(*gpu, 64, 64, 1.0F), 6));
        }

        SUBCASE("mismatched-size named targets with lit clustered point and spot lights match "
                "software") {
            const auto run = [&](render::RenderDevice& dev, std::uint32_t fixed_w,
                                 std::uint32_t fixed_h, float scale) {
                auto plane = dev.create_mesh(quad_verts, {});
                auto s_mask = dev.create_shader(sample_mask);
                REQUIRE(plane.ok());
                REQUIRE(s_mask.ok());
                render::Scene3D scene = base_scene();
                scene.method = render::RenderMethod::ForwardPlus;
                scene.camera_layer_mask = 1U;
                scene.ambient = {0.02F, 0.02F, 0.02F};
                render::Light3D point;
                point.type = render::LightType::Omni;
                point.position = {-0.75F, 0.65F, 0.8F};
                point.color = {1.0F, 0.1F, 0.05F};
                point.energy = 2.5F;
                point.range = 2.2F;
                render::Light3D spot;
                spot.type = render::LightType::Spot;
                spot.position = {0.75F, -0.65F, 0.9F};
                spot.direction = {0.0F, 0.0F, -1.0F};
                spot.color = {0.05F, 0.2F, 1.0F};
                spot.energy = 3.0F;
                spot.range = 2.4F;
                spot.spot_angle = 45.0F;
                scene.lights = {point, spot};
                render::Material3D lit_mat;
                lit_mat.albedo = {0.6F, 0.6F, 0.6F, 1.0F};
                lit_mat.roughness = 0.85F;
                lit_mat.unshaded = false;
                scene.effect_textures.push_back({.name = "sized_lit",
                                                 .format = render::CompositorTextureFormat::Rgba16f,
                                                 .scale = scale,
                                                 .width = fixed_w,
                                                 .height = fixed_h});
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                             .order = 0,
                                             .layer_mask = 2U,
                                             .output = 0,
                                             .clear_output = true,
                                             .depth_test = false,
                                             .depth_write = false});
                scene.effects.push_back({.shader = s_mask.value(),
                                         .callback = render::EffectCallback::PostOpaque,
                                         .named_textures = {0, -1, -1, -1},
                                         .outputs = {-1, -2, -2, -2},
                                         .output_count = 1,
                                         .order = 1});
                auto img = render_with(dev, 32, 32, scene, [&]() {
                    CHECK(
                        dev.draw_mesh(plane.value(), placed(0, 0, 0, -2), unlit(0, 0, 0), 1U).ok());
                    CHECK(dev.draw_mesh(plane.value(), placed(0, 0, 0, 0), lit_mat, 2U).ok());
                });
                dev.destroy_shader(s_mask.value());
                dev.destroy_mesh(plane.value());
                return img;
            };
            const auto sw_half = run(*sw, 0, 0, 0.5F);
            const auto gpu_half = run(*gpu, 0, 0, 0.5F);
            CHECK(same_image(sw_half, gpu_half, 10));
            CHECK(pixel(gpu_half, 8, 8)[0] > pixel(gpu_half, 24, 24)[0]);
            CHECK(pixel(gpu_half, 24, 24)[2] > pixel(gpu_half, 8, 8)[2]);
            const auto sw_large = run(*sw, 64, 64, 1.0F);
            const auto gpu_large = run(*gpu, 64, 64, 1.0F);
            CHECK(same_image(sw_large, gpu_large, 10));
            CHECK(pixel(gpu_large, 8, 8)[0] > pixel(gpu_large, 24, 24)[0]);
            CHECK(pixel(gpu_large, 24, 24)[2] > pixel(gpu_large, 8, 8)[2]);
        }

        SUBCASE("spatial fragment-only and vertex-displacing override materials match software") {
            const render::CompiledShader vert_spatial =
                compiled(render::ShaderSource{.path = "shaders/gpu_mp_vert_override.hlsl",
                                              .code = R"(
void vertex() {
    VERTEX.x -= 20.0;
}
void fragment() {
    ALBEDO = float3(0.2, 0.9, 0.4);
})",
                                              .type = render::ShaderType::Spatial,
                                              .params = {}});
            const auto run = [&](render::RenderDevice& dev, const render::CompiledShader& sp,
                                 float offset_x) {
                auto plane = dev.create_mesh(quad_verts, {});
                auto shader = dev.create_shader(sp);
                REQUIRE(plane.ok());
                REQUIRE(shader.ok());
                render::Scene3D scene = base_scene();
                scene.method = render::RenderMethod::ForwardPlus;
                scene.camera_layer_mask = 1U;
                render::Material3D over;
                over.shader = shader.value();
                over.unshaded = true;
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                             .order = 0,
                                             .layer_mask = 2U,
                                             .output = render::kCompositorOutputScreen,
                                             .depth_test = false,
                                             .depth_write = false,
                                             .override_material = over});
                auto img = render_with(dev, 32, 32, scene, [&]() {
                    CHECK(
                        dev.draw_mesh(plane.value(), placed(0, 0, 0, -2), unlit(0, 0, 0), 1U).ok());
                    CHECK(dev.draw_mesh(plane.value(), placed(0, offset_x, 0, 0),
                                        unlit(0.1F, 0.1F, 0.1F), 2U)
                              .ok());
                });
                dev.destroy_shader(shader.value());
                dev.destroy_mesh(plane.value());
                return img;
            };
            const auto sw_frag = run(*sw, uv_spatial, 0.0F);
            const auto gpu_frag = run(*gpu, uv_spatial, 0.0F);
            CHECK(same_image(sw_frag, gpu_frag, 6));
            const auto sw_vert = run(*sw, vert_spatial, 20.0F);
            const auto gpu_vert = run(*gpu, vert_spatial, 20.0F);
            CHECK(same_image(sw_vert, gpu_vert, 6));
            CHECK(pixel(gpu_vert, 16, 16)[1] > 180);
        }

        SUBCASE("cluster mesh participates in layer-filtered mesh pass with HZB protection") {
            const auto run = [&](render::RenderDevice& dev) {
                auto plane = dev.create_mesh(quad_verts, {});
                REQUIRE(plane.ok());
                const std::vector<std::uint32_t> indices{0, 1, 2, 3, 4, 5};
                const render::ClusterGroupDesc group{.center = {0, 0, 0},
                                                     .radius = 2.0F,
                                                     .error = std::numeric_limits<float>::max()};
                const render::ClusterDesc cluster{.first_index = 0,
                                                  .index_count = 6,
                                                  .center = {0, 0, 0},
                                                  .radius = 2.0F,
                                                  .cone_cutoff = 1.0F,
                                                  .refined = -1,
                                                  .group = 0};
                auto cmesh = dev.create_cluster_mesh({.vertices = quad_verts,
                                                      .indices = indices,
                                                      .groups = std::span(&group, 1),
                                                      .clusters = std::span(&cluster, 1),
                                                      .low = {-1, -1, -0.1F},
                                                      .high = {1, 1, 0.1F}});
                REQUIRE(cmesh.ok());
                auto target =
                    dev.create_texture({.width = 32, .height = 32, .render_target = true}, {});
                REQUIRE(target.ok());
                render::Scene3D scene = base_scene();
                scene.camera_layer_mask = 1U;
                scene.mesh_passes.push_back({.callback = render::EffectCallback::PostOpaque,
                                             .layer_mask = 2U,
                                             .depth_test = true,
                                             .depth_write = false,
                                             .depth_compare = render::DepthCompare::Greater,
                                             .override_material = unlit(1, 0, 0)});
                render::ClusterDrawView cull_view;
                cull_view.camera = {0.0F, 0.0F, 2.0F};
                cull_view.projection = 16.0F;
                cull_view.height = 2.0F;
                cull_view.near = 0.1F;
                cull_view.scale = 1.0F;
                cull_view.enable_culling = true;
                cull_view.cull_back_faces = true;
                render::Image last;
                for (int f = 0; f < 2; ++f) {
                    REQUIRE(dev.begin_frame({.target = target.value(),
                                             .clear = {0.0F, 0.0F, 0.0F, 1.0F},
                                             .scene = scene})
                                .ok());
                    CHECK(dev.draw_mesh(plane.value(), placed(0, 0, 0, 0.5F), unlit(0, 1, 0), 1U)
                              .ok());
                    CHECK(dev.draw_cluster_mesh(cmesh.value(), placed(0, 0, 0, -0.5F),
                                                unlit(0, 0, 1), cull_view, 3U)
                              .ok());
                    REQUIRE(dev.end_frame().ok());
                    auto img = dev.read_texture(target.value());
                    REQUIRE(img.ok());
                    last = img.value();
                }
                dev.destroy_texture(target.value());
                dev.destroy_cluster_mesh(cmesh.value());
                dev.destroy_mesh(plane.value());
                return last;
            };
            const auto sw_img = run(*sw);
            const auto gpu_img = run(*gpu);
            CHECK(same_image(sw_img, gpu_img));
            CHECK(pixel(gpu_img, 16, 16)[0] > 200);
        }

        SUBCASE("end-to-end pipeline.json mesh passes through scene3d match software") {
            const auto run = [&](render::RenderDevice& dev) {
                Scene scene;
                scene.files["fx/gpu_mp.pipeline.json"] = R"({
                    "effects": [
                        {"name": "xray_std", "kind": "mesh_pass",
                         "effect_callback_type": "post_opaque",
                         "layer_mask": 2, "depth_compare": "greater", "depth_write": false,
                         "material": "mat/xray.standard_material.json",
                         "code": "rg_sp04_gpu_toggle"},
                        {"name": "sp_pass", "kind": "mesh_pass",
                         "effect_callback_type": "post_opaque",
                         "layer_mask": 4, "depth_test": false, "depth_write": false,
                         "material": "mat/sp.material.json"}
                    ]
                })";
                scene.create("camera",
                             R"({"Transform3D": {"position": [0, 0, 3]},
                                 "Camera3D": {"layer_filter": 1,
                                              "compositor": "fx/gpu_mp.pipeline.json"}})");
                scene.create("env", R"({"Environment3D": {"background_mode": "color",
                                                          "background_color": [0, 0, 0, 1]}})");
                scene.create("wall",
                             R"({"Transform3D": {"position": [0, 0, 0]},
                                 "Model3D": {"layers": 1, "cast_shadow": "off"},
                                 "BoxGeometry": {"size": [4, 4, 0.2]}})");
                scene.create("hidden",
                             R"({"Transform3D": {"position": [0, 0, -1]},
                                 "Model3D": {"layers": 2, "cast_shadow": "off"},
                                 "BoxGeometry": {"size": [1, 1, 1]}})");
                auto sp_shader = dev.create_shader(uv_spatial);
                REQUIRE(sp_shader.ok());
                scene3d::add_compositor_code(
                    "rg_sp04_gpu_toggle", [](const world::World&, scene3d::PipelineEffect& effect) {
                        effect.enabled = true;
                    });
                scene3d::Renderer renderer(dev, nullptr);
                renderer.set_override_materials(
                    [&](const std::string& path, const std::map<std::string, json::Value>&,
                        double) -> slash::Result<scene3d::OverrideMaterial> {
                        scene3d::OverrideMaterial out;
                        if (path == "mat/xray.standard_material.json") {
                            world::Surface3D std_mat;
                            std_mat.albedo_color = {1.0F, 0.0F, 0.0F, 1.0F};
                            std_mat.shading = "unshaded";
                            out.standard = std_mat;
                        } else {
                            out.type = render::ShaderType::Spatial;
                            out.shader = sp_shader.value();
                        }
                        return out;
                    });
                const auto frame = renderer.prepare(scene.world, 32.0F, 32.0F, 1.0, {});
                REQUIRE(frame.has_value());
                auto target =
                    dev.create_texture({.width = 32, .height = 32, .render_target = true}, {});
                REQUIRE(target.ok());
                REQUIRE(
                    dev.begin_frame(
                           {.target = target.value(), .clear = frame->clear, .scene = frame->scene})
                        .ok());
                REQUIRE(renderer.draw().ok());
                REQUIRE(dev.end_frame().ok());
                auto img = dev.read_texture(target.value());
                REQUIRE(img.ok());
                scene3d::add_compositor_code("rg_sp04_gpu_toggle", {});
                dev.destroy_texture(target.value());
                dev.destroy_shader(sp_shader.value());
                return img.value();
            };
            const auto sw_img = run(*sw);
            const auto gpu_img = run(*gpu);
            CHECK(same_image(sw_img, gpu_img, 6));
            CHECK(pixel(gpu_img, 16, 16)[0] > 200);
        }
    }
}

TEST_CASE("software device runs compute compositor effects across outputs, formats, history, and "
          "callbacks") {
    const auto sw = render::create_software_device();
    auto target = sw->create_texture({.width = 20, .height = 14, .render_target = true});
    REQUIRE(target.ok());

    const auto same_image = [](const render::Image& a, const render::Image& b, int tol) {
        if (a.width != b.width || a.height != b.height || a.pixels.size() != b.pixels.size()) {
            return false;
        }
        for (std::size_t i = 0; i < a.pixels.size(); ++i) {
            if (std::abs(static_cast<int>(a.pixels[i]) - static_cast<int>(b.pixels[i])) > tol) {
                return false;
            }
        }
        return true;
    };
    const auto make_scene = []() { return lit_scene(render::RenderMethod::ForwardPlus); };
    const auto mesh = sw->create_mesh(cube(), {});
    REQUIRE(mesh.ok());
    const auto render_scene = [&](const render::Scene3D& scene) {
        render::Material3D mat;
        mat.albedo = {0.9F, 0.6F, 0.4F, 1.0F};
        const auto begun = sw->begin_frame({.target = target.value(),
                                            .clear = {.r = 0.05F, .g = 0.05F, .b = 0.1F, .a = 1.0F},
                                            .scene = scene});
        REQUIRE_MESSAGE(begun.ok(), (begun.ok() ? "" : begun.error().message));
        REQUIRE(sw->draw_mesh(mesh.value(), placed(30, 0.0F, 0.0F, 0.0F), mat).ok());
        REQUIRE(sw->end_frame().ok());
        auto img = sw->read_texture(target.value());
        REQUIRE(img.ok());
        return img.value();
    };

    const render::CompiledShader single_cs =
        compiled({.path = "shaders/cs_single.hlsl",
                  .code = R"(void compute() {
    float4 p = texture(lut, SCREEN_UV);
    COLOR = float4(COLOR.rgb * tint.rgb + p.rgb * 0.25, 1.0);
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "tint", .components = 4, .slot = 0},
                             {.name = "lut", .components = 0, .slot = 0}}});
    const render::CompiledShader single_fs =
        compiled({.path = "shaders/fs_single.hlsl",
                  .code = R"(void fragment() {
    float4 p = texture(lut, SCREEN_UV);
    COLOR = float4(COLOR.rgb * tint.rgb + p.rgb * 0.25, 1.0);
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "tint", .components = 4, .slot = 0},
                             {.name = "lut", .components = 0, .slot = 0}}});
    auto cs_id = sw->create_shader(single_cs);
    auto fs_id = sw->create_shader(single_fs);
    REQUIRE(cs_id.ok());
    REQUIRE(fs_id.ok());
    const std::vector<std::uint8_t> lut_px{255, 0, 128, 255, 0, 255, 64, 255};
    auto lut_tex =
        sw->create_texture({.width = 2, .height = 1, .filter = render::Filter::Nearest}, lut_px);
    REQUIRE(lut_tex.ok());

    for (const render::EffectCallback cb :
         {render::EffectCallback::PreOpaque, render::EffectCallback::PostOpaque,
          render::EffectCallback::PostSky, render::EffectCallback::PreTransparent,
          render::EffectCallback::PostTransparent, render::EffectCallback::PostUpscale,
          render::EffectCallback::PostTonemap}) {
        CAPTURE(static_cast<int>(cb));
        render::Scene3D s_cs = make_scene();
        render::CompositorEffect3D e_cs;
        e_cs.shader = cs_id.value();
        e_cs.callback = cb;
        e_cs.constants[0] = {0.8F, 1.1F, 0.9F, 1.0F};
        e_cs.textures[0] = lut_tex.value();
        s_cs.effects = {e_cs};

        render::Scene3D s_fs = s_cs;
        s_fs.effects[0].shader = fs_id.value();
        CHECK(same_image(render_scene(s_cs), render_scene(s_fs), 1));
    }

    const render::CompiledShader depth_nr_cs = compiled({.path = "shaders/cs_depth_nr.hlsl",
                                                         .code = R"(void compute() {
    float d = depth_texture(SCREEN_UV);
    float4 nr = normal_roughness_texture(SCREEN_UV);
    COLOR = float4(nr.xyz * 0.5 + 0.5, 1.0) * (0.4 + 0.6 * saturate(d * 2.0));
}
)",
                                                         .type = render::ShaderType::Compositor,
                                                         .params = {}});
    const render::CompiledShader depth_nr_fs = compiled({.path = "shaders/fs_depth_nr.hlsl",
                                                         .code = R"(void fragment() {
    float d = depth_texture(SCREEN_UV);
    float4 nr = normal_roughness_texture(SCREEN_UV);
    COLOR = float4(nr.xyz * 0.5 + 0.5, 1.0) * (0.4 + 0.6 * saturate(d * 2.0));
}
)",
                                                         .type = render::ShaderType::Compositor,
                                                         .params = {}});
    auto dnr_cs_id = sw->create_shader(depth_nr_cs);
    auto dnr_fs_id = sw->create_shader(depth_nr_fs);
    REQUIRE(dnr_cs_id.ok());
    REQUIRE(dnr_fs_id.ok());
    {
        render::Scene3D s_cs = make_scene();
        render::CompositorEffect3D e;
        e.shader = dnr_cs_id.value();
        e.callback = render::EffectCallback::PostOpaque;
        e.normal_roughness = true;
        s_cs.effects = {e};
        render::Scene3D s_fs = s_cs;
        s_fs.effects[0].shader = dnr_fs_id.value();
        CHECK(same_image(render_scene(s_cs), render_scene(s_fs), 1));
    }

    const render::CompiledShader mrt4_cs = compiled({.path = "shaders/cs_mrt4.hlsl",
                                                     .code = R"(void compute() {
    COLOR = float4(0.9, 0.2, 0.1, 1.0);
    COLOR1 = float4(0.2, 0.8, 0.3, 1.0);
    COLOR2 = float4(0.7, 0.4, 0.0, 1.0);
    COLOR3 = float4(0.5, 0.0, 0.0, 1.0);
}
)",
                                                     .type = render::ShaderType::Compositor,
                                                     .params = {}});
    const render::CompiledShader read4_cs =
        compiled({.path = "shaders/cs_read4.hlsl",
                  .code = R"(void compute() {
    float4 a = texture(t0, SCREEN_UV);
    float4 b = texture(t1, SCREEN_UV);
    float4 c = texture(t2, SCREEN_UV);
    float4 d = texture(t3, SCREEN_UV);
    COLOR = float4(a.r * 0.5 + b.g * 0.5, c.r, d.r, 1.0);
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "t0", .components = 0, .slot = 0},
                             {.name = "t1", .components = 0, .slot = 1},
                             {.name = "t2", .components = 0, .slot = 2},
                             {.name = "t3", .components = 0, .slot = 3}}});
    const render::CompiledShader hist_cs =
        compiled({.path = "shaders/cs_hist.hlsl",
                  .code = R"(void compute() {
    float4 prev = texture(hist, SCREEN_UV);
    float4 next = float4(min(prev.r + 0.3, 1.0), prev.g, 0.0, 1.0);
    COLOR = next;
    COLOR1 = next;
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "hist", .components = 0, .slot = 0}}});
    auto mrt4_id = sw->create_shader(mrt4_cs);
    auto read4_id = sw->create_shader(read4_cs);
    auto hist_id = sw->create_shader(hist_cs);
    REQUIRE(mrt4_id.ok());
    REQUIRE(read4_id.ok());
    REQUIRE(hist_id.ok());
    {
        render::Scene3D s = make_scene();
        s.effect_textures = {
            {.name = "a", .format = render::CompositorTextureFormat::Rgba8},
            {.name = "b", .format = render::CompositorTextureFormat::Rg16f},
            {.name = "c", .format = render::CompositorTextureFormat::R16f},
            {.name = "d", .format = render::CompositorTextureFormat::R8},
        };
        render::CompositorEffect3D w;
        w.shader = mrt4_id.value();
        w.callback = render::EffectCallback::PostOpaque;
        w.outputs = {0, 1, 2, 3};
        w.output_count = 4;
        render::CompositorEffect3D r;
        r.shader = read4_id.value();
        r.callback = render::EffectCallback::PostOpaque;
        r.named_textures = {0, 1, 2, 3};
        r.outputs = {render::kCompositorOutputScreen, render::kCompositorOutputNone,
                     render::kCompositorOutputNone, render::kCompositorOutputNone};
        r.output_count = 1;
        s.effects = {w, r};
        const render::Image img = render_scene(s);
        const auto px = pixel(img, 10, 7);
        CHECK(px[0] > 180);
        CHECK(px[1] > 150);
        CHECK(px[2] > 110);
    }
    {
        render::Scene3D s = make_scene();
        s.effect_textures = {{.name = "h",
                              .format = render::CompositorTextureFormat::Rgba16f,
                              .size_space = render::CompositorSizeSpace::Output,
                              .scale = 1.0F,
                              .history = true}};
        render::CompositorEffect3D e;
        e.shader = hist_id.value();
        e.callback = render::EffectCallback::PostTonemap;
        e.named_textures = {0, -1, -1, -1};
        e.outputs = {render::kCompositorOutputScreen, 0, render::kCompositorOutputNone,
                     render::kCompositorOutputNone};
        e.output_count = 2;
        s.effects = {e};
        const render::Image f1 = render_scene(s);
        const render::Image f2 = render_scene(s);
        CHECK(pixel(f2, 5, 3)[0] > pixel(f1, 5, 3)[0]);
    }
    {
        render::Scene3D s = make_scene();
        s.effect_textures = {{.name = "small",
                              .format = render::CompositorTextureFormat::Rgba16f,
                              .width = 7,
                              .height = 5}};
        render::CompositorEffect3D write_small;
        write_small.shader = cs_id.value();
        write_small.callback = render::EffectCallback::PostOpaque;
        write_small.constants[0] = {1.0F, 1.0F, 1.0F, 1.0F};
        write_small.textures[0] = lut_tex.value();
        write_small.outputs = {0, render::kCompositorOutputNone, render::kCompositorOutputNone,
                               render::kCompositorOutputNone};
        write_small.output_count = 1;
        render::CompositorEffect3D read_small;
        read_small.shader = read4_id.value();
        read_small.callback = render::EffectCallback::PostOpaque;
        read_small.order = 1;
        read_small.named_textures = {0, 0, 0, 0};
        read_small.outputs = {render::kCompositorOutputScreen, render::kCompositorOutputNone,
                              render::kCompositorOutputNone, render::kCompositorOutputNone};
        read_small.output_count = 1;
        s.effects = {write_small, read_small};
        const render::Image img = render_scene(s);
        CHECK(pixel(img, 10, 7) != std::array<int, 3>{0, 0, 0});
    }
    {
        render::Scene3D s = make_scene();
        s.effect_textures = {{.name = "named", .format = render::CompositorTextureFormat::Rgba16f},
                             {.name = "alias", .format = render::CompositorTextureFormat::Rgba16f}};
        render::MeshPass3D mp;
        mp.callback = render::EffectCallback::PostOpaque;
        mp.output = 0;
        mp.clear_output = true;
        mp.clear_color = {.r = 0.0F, .g = 0.5F, .b = 0.0F, .a = 1.0F};
        mp.layer_mask = 1U;
        s.mesh_passes = {mp};

        render::CompositorEffect3D copy_cs;
        copy_cs.shader = read4_id.value();
        copy_cs.callback = render::EffectCallback::PostOpaque;
        copy_cs.order = 1;
        copy_cs.named_textures = {0, 0, 0, 0};
        copy_cs.outputs = {1, render::kCompositorOutputNone, render::kCompositorOutputNone,
                           render::kCompositorOutputNone};
        copy_cs.output_count = 1;

        render::CompositorEffect3D show_fs;
        show_fs.shader = fs_id.value();
        show_fs.callback = render::EffectCallback::PostTransparent;
        show_fs.constants[0] = {1.0F, 1.0F, 1.0F, 1.0F};
        show_fs.named_textures = {1, -1, -1, -1};
        s.effects = {copy_cs, show_fs};

        const render::Image img = render_scene(s);
        CHECK(pixel(img, 10, 7)[1] > 10);
    }

    sw->destroy_shader(hist_id.value());
    sw->destroy_shader(read4_id.value());
    sw->destroy_shader(mrt4_id.value());
    sw->destroy_shader(dnr_fs_id.value());
    sw->destroy_shader(dnr_cs_id.value());
    sw->destroy_shader(fs_id.value());
    sw->destroy_shader(cs_id.value());
    sw->destroy_texture(lut_tex.value());
    sw->destroy_mesh(mesh.value());
    sw->destroy_texture(target.value());
}

TEST_CASE("compute compositor matches SoftwareDevice across all GPU backends") {
    const render::CompiledShader grade_cs =
        compiled({.path = "shaders/gpu_cs_grade.hlsl",
                  .code = R"(void compute() {
    float4 s = screen_texture(SCREEN_UV);
    float4 lut = texture(lut_tex, SCREEN_UV);
    COLOR = float4(saturate(s.rgb * tint.rgb * lut.rgb + float3(0.05, 0.02, 0.0)), 1.0);
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "tint", .components = 4, .slot = 0},
                             {.name = "lut_tex", .components = 0, .slot = 0}}});
    const render::CompiledShader grade_fs =
        compiled({.path = "shaders/gpu_fs_grade.hlsl",
                  .code = R"(void fragment() {
    float4 s = screen_texture(SCREEN_UV);
    float4 lut = texture(lut_tex, SCREEN_UV);
    COLOR = float4(saturate(s.rgb * tint.rgb * lut.rgb + float3(0.05, 0.02, 0.0)), 1.0);
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "tint", .components = 4, .slot = 0},
                             {.name = "lut_tex", .components = 0, .slot = 0}}});
    const render::CompiledShader depth_nr_cs = compiled({.path = "shaders/gpu_cs_dnr.hlsl",
                                                         .code = R"(void compute() {
    float d = depth_texture(SCREEN_UV);
    float4 nr = normal_roughness_texture(SCREEN_UV);
    COLOR = float4(nr.xyz * 0.5 + 0.5, 1.0) * (0.4 + 0.6 * saturate(d * 2.0));
}
)",
                                                         .type = render::ShaderType::Compositor,
                                                         .params = {}});
    const render::CompiledShader mrt2_cs = compiled({.path = "shaders/gpu_cs_mrt2.hlsl",
                                                     .code = R"(void compute() {
    COLOR = float4(COLOR.r * 0.5 + 0.25, SCREEN_UV.x, 0.1, 1.0);
    COLOR1 = float4(0.2, SCREEN_UV.y, 0.6, 1.0);
}
)",
                                                     .type = render::ShaderType::Compositor,
                                                     .params = {}});
    const render::CompiledShader mrt4_cs = compiled({.path = "shaders/gpu_cs_mrt4.hlsl",
                                                     .code = R"(void compute() {
    COLOR = float4(0.9, 0.2, 0.1, 1.0);
    COLOR1 = float4(0.2, 0.8, 0.3, 1.0);
    COLOR2 = float4(0.7, 0.4, 0.0, 1.0);
    COLOR3 = float4(0.5, 0.0, 0.0, 1.0);
}
)",
                                                     .type = render::ShaderType::Compositor,
                                                     .params = {}});
    const render::CompiledShader combine4_cs =
        compiled({.path = "shaders/gpu_cs_combine4.hlsl",
                  .code = R"(void compute() {
    float4 a = texture(t0, SCREEN_UV);
    float4 b = texture(t1, SCREEN_UV);
    float4 c = texture(t2, SCREEN_UV);
    float4 d = texture(t3, SCREEN_UV);
    COLOR = float4(saturate(a.r * 0.5 + b.g * 0.5), saturate(c.r), saturate(d.r), 1.0);
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "t0", .components = 0, .slot = 0},
                             {.name = "t1", .components = 0, .slot = 1},
                             {.name = "t2", .components = 0, .slot = 2},
                             {.name = "t3", .components = 0, .slot = 3}}});
    const render::CompiledShader combine2_cs =
        compiled({.path = "shaders/gpu_cs_combine2.hlsl",
                  .code = R"(void compute() {
    float4 a = texture(t0, SCREEN_UV);
    float4 b = texture(t1, SCREEN_UV);
    COLOR = float4(a.r, b.g, a.g * 0.5 + b.b * 0.5, 1.0);
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "t0", .components = 0, .slot = 0},
                             {.name = "t1", .components = 0, .slot = 1}}});
    const render::CompiledShader hist_cs =
        compiled({.path = "shaders/gpu_cs_hist.hlsl",
                  .code = R"(void compute() {
    float4 prev = texture(hist, SCREEN_UV);
    float4 next = float4(min(prev.r + 0.3, 1.0), prev.g + 0.1, 0.2, 1.0);
    COLOR = next;
    COLOR1 = next;
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "hist", .components = 0, .slot = 0}}});
    const render::CompiledShader write_tint_cs =
        compiled({.path = "shaders/gpu_cs_write_tint.hlsl",
                  .code = R"(void compute() {
    COLOR = float4(tint.rgb, 1.0);
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "tint", .components = 4, .slot = 0}}});
    const render::CompiledShader write_half_cs = compiled({.path = "shaders/gpu_cs_write_half.hlsl",
                                                           .code = R"(void compute() {
    COLOR = float4(SCREEN_UV.x, SCREEN_UV.y, 0.4, 1.0);
}
)",
                                                           .type = render::ShaderType::Compositor,
                                                           .params = {}});

    const std::vector<std::uint8_t> lut_pixels{255, 220, 200, 255, 200, 255, 220, 255,
                                               220, 200, 255, 255, 240, 240, 240, 255};

    const auto run_device_suite = [&](render::RenderDevice& device) {
        constexpr std::uint32_t kW = 63;
        constexpr std::uint32_t kH = 47;
        auto target = device.create_texture(
            {.width = kW, .height = kH, .filter = render::Filter::Nearest, .render_target = true});
        REQUIRE(target.ok());
        auto lut = device.create_texture(
            {.width = 2, .height = 2, .filter = render::Filter::Linear}, lut_pixels);
        REQUIRE(lut.ok());
        auto mesh = device.create_mesh(cube(), {});
        REQUIRE(mesh.ok());

        auto s_grade_cs = device.create_shader(grade_cs);
        auto s_grade_fs = device.create_shader(grade_fs);
        auto s_dnr = device.create_shader(depth_nr_cs);
        auto s_mrt2 = device.create_shader(mrt2_cs);
        auto s_mrt4 = device.create_shader(mrt4_cs);
        auto s_comb4 = device.create_shader(combine4_cs);
        auto s_comb2 = device.create_shader(combine2_cs);
        auto s_hist = device.create_shader(hist_cs);
        auto s_wtint = device.create_shader(write_tint_cs);
        auto s_whalf = device.create_shader(write_half_cs);
        REQUIRE_MESSAGE(s_grade_cs.ok(), (s_grade_cs.ok() ? "" : s_grade_cs.error().message));
        REQUIRE_MESSAGE(s_grade_fs.ok(), (s_grade_fs.ok() ? "" : s_grade_fs.error().message));
        REQUIRE_MESSAGE(s_dnr.ok(), (s_dnr.ok() ? "" : s_dnr.error().message));
        REQUIRE_MESSAGE(s_mrt2.ok(), (s_mrt2.ok() ? "" : s_mrt2.error().message));
        REQUIRE_MESSAGE(s_mrt4.ok(), (s_mrt4.ok() ? "" : s_mrt4.error().message));
        REQUIRE_MESSAGE(s_comb4.ok(), (s_comb4.ok() ? "" : s_comb4.error().message));
        REQUIRE_MESSAGE(s_comb2.ok(), (s_comb2.ok() ? "" : s_comb2.error().message));
        REQUIRE_MESSAGE(s_hist.ok(), (s_hist.ok() ? "" : s_hist.error().message));
        REQUIRE_MESSAGE(s_wtint.ok(), (s_wtint.ok() ? "" : s_wtint.error().message));
        REQUIRE_MESSAGE(s_whalf.ok(), (s_whalf.ok() ? "" : s_whalf.error().message));

        const auto base_scene = [] {
            render::Scene3D scene = lit_scene(render::RenderMethod::ForwardPlus);
            scene.sky.kind = render::SkyKind::Color;
            scene.sky.color = {0.2F, 0.35F, 0.65F};
            scene.post.tonemapper = render::Tonemapper::Linear;
            return scene;
        };
        const auto capture = [&](const render::Scene3D& scene) {
            REQUIRE(device
                        .begin_frame({.target = target.value(),
                                      .clear = {0.08F, 0.12F, 0.18F, 1.0F},
                                      .scene = scene})
                        .ok());
            REQUIRE(device
                        .draw_mesh(mesh.value(), placed(25.0F, 0.0F, 0.0F, 0.0F),
                                   {.albedo = {0.7F, 0.55F, 0.4F, 1.0F}})
                        .ok());
            REQUIRE(device.end_frame().ok());
            auto img = device.read_texture(target.value());
            REQUIRE(img.ok());
            return std::move(img).value();
        };

        std::vector<std::pair<std::string, render::Image>> out;

        for (const auto& [name, cb] : std::array<std::pair<const char*, EffectCallback>, 5>{{
                 {"post_opaque", EffectCallback::PostOpaque},
                 {"post_sky", EffectCallback::PostSky},
                 {"post_transparent", EffectCallback::PostTransparent},
                 {"post_upscale", EffectCallback::PostUpscale},
                 {"post_tonemap", EffectCallback::PostTonemap},
             }}) {
            render::Scene3D s = base_scene();
            render::CompositorEffect3D e;
            e.shader = s_grade_cs.value();
            e.callback = cb;
            e.constants[0] = {0.8F, 1.1F, 0.9F, 1.0F};
            e.textures[0] = lut.value();
            s.effects = {e};
            out.emplace_back(name, capture(s));
        }

        {
            render::Scene3D s = base_scene();
            render::CompositorEffect3D e;
            e.shader = s_dnr.value();
            e.callback = EffectCallback::PostOpaque;
            e.normal_roughness = true;
            s.effects = {e};
            out.emplace_back("depth and normal_roughness", capture(s));
        }

        {
            render::Scene3D s = base_scene();
            s.effect_textures = {
                {.name = "a16", .format = render::CompositorTextureFormat::Rgba16f},
                {.name = "b16", .format = render::CompositorTextureFormat::Rgba16f},
            };
            render::CompositorEffect3D w;
            w.shader = s_mrt2.value();
            w.callback = EffectCallback::PostOpaque;
            w.outputs = {0, 1, render::kCompositorOutputNone, render::kCompositorOutputNone};
            w.output_count = 2;
            render::CompositorEffect3D r;
            r.shader = s_comb2.value();
            r.callback = EffectCallback::PostOpaque;
            r.order = 1;
            r.named_textures = {0, 1, -1, -1};
            s.effects = {w, r};
            out.emplace_back("mrt2 rgba16f", capture(s));
        }

        {
            render::Scene3D s = base_scene();
            s.effect_textures = {
                {.name = "t8", .format = render::CompositorTextureFormat::Rgba8},
                {.name = "t16rg", .format = render::CompositorTextureFormat::Rg16f},
                {.name = "t16r", .format = render::CompositorTextureFormat::R16f},
                {.name = "t8r", .format = render::CompositorTextureFormat::R8},
            };
            render::CompositorEffect3D w;
            w.shader = s_mrt4.value();
            w.callback = EffectCallback::PostOpaque;
            w.outputs = {0, 1, 2, 3};
            w.output_count = 4;
            render::CompositorEffect3D r;
            r.shader = s_comb4.value();
            r.callback = EffectCallback::PostOpaque;
            r.order = 1;
            r.named_textures = {0, 1, 2, 3};
            s.effects = {w, r};
            out.emplace_back("mrt4 non-rgba16f", capture(s));
        }

        {
            render::Scene3D s = base_scene();
            s.effect_textures = {
                {.name = "mp_out", .format = render::CompositorTextureFormat::Rgba16f},
                {.name = "half_out",
                 .format = render::CompositorTextureFormat::Rgba16f,
                 .scale = 0.5F},
                {.name = "alias_out", .format = render::CompositorTextureFormat::Rgba16f},
            };
            render::MeshPass3D mp;
            mp.callback = EffectCallback::PostOpaque;
            mp.output = 0;
            mp.clear_output = true;
            mp.clear_color = {.r = 0.0F, .g = 0.5F, .b = 0.25F, .a = 1.0F};
            mp.layer_mask = 1U;
            s.mesh_passes = {mp};

            render::CompositorEffect3D cs_half;
            cs_half.shader = s_whalf.value();
            cs_half.callback = EffectCallback::PostOpaque;
            cs_half.order = 1;
            cs_half.outputs = {1, render::kCompositorOutputNone, render::kCompositorOutputNone,
                               render::kCompositorOutputNone};
            cs_half.output_count = 1;

            render::CompositorEffect3D fs_mix;
            fs_mix.shader = s_grade_fs.value();
            fs_mix.callback = EffectCallback::PostOpaque;
            fs_mix.order = 2;
            fs_mix.constants[0] = {1.0F, 1.0F, 1.0F, 1.0F};
            fs_mix.named_textures = {1, -1, -1, -1};
            fs_mix.outputs = {2, render::kCompositorOutputNone, render::kCompositorOutputNone,
                              render::kCompositorOutputNone};
            fs_mix.output_count = 1;

            render::CompositorEffect3D cs_final;
            cs_final.shader = s_comb2.value();
            cs_final.callback = EffectCallback::PostTransparent;
            cs_final.named_textures = {0, 2, -1, -1};
            s.effects = {cs_half, fs_mix, cs_final};
            out.emplace_back("compute-fragment-compute-meshpass chain", capture(s));
        }

        {
            render::Scene3D s = base_scene();
            s.effect_textures = {
                {.name = "hist_hdr",
                 .format = render::CompositorTextureFormat::Rgba16f,
                 .size_space = render::CompositorSizeSpace::Output,
                 .scale = 1.0F,
                 .history = true},
            };
            render::CompositorEffect3D e;
            e.shader = s_hist.value();
            e.callback = EffectCallback::PostTonemap;
            e.named_textures = {0, -1, -1, -1};
            e.outputs = {render::kCompositorOutputScreen, 0, render::kCompositorOutputNone,
                         render::kCompositorOutputNone};
            e.output_count = 2;
            s.effects = {e};
            out.emplace_back("history frame 1", capture(s));
            out.emplace_back("history frame 2", capture(s));
        }

        {
            render::Scene3D s = base_scene();
            s.effect_textures = {
                {.name = "ind_a", .format = render::CompositorTextureFormat::Rgba16f},
                {.name = "ind_b", .format = render::CompositorTextureFormat::Rgba16f},
                {.name = "ind_c", .format = render::CompositorTextureFormat::Rgba16f},
            };
            render::CompositorEffect3D a;
            a.shader = s_wtint.value();
            a.callback = EffectCallback::PostOpaque;
            a.constants[0] = {0.8F, 0.2F, 0.1F, 1.0F};
            a.outputs = {0, render::kCompositorOutputNone, render::kCompositorOutputNone,
                         render::kCompositorOutputNone};
            a.output_count = 1;
            render::CompositorEffect3D b;
            b.shader = s_wtint.value();
            b.callback = EffectCallback::PostOpaque;
            b.order = 1;
            b.constants[0] = {0.1F, 0.9F, 0.3F, 1.0F};
            b.outputs = {1, render::kCompositorOutputNone, render::kCompositorOutputNone,
                         render::kCompositorOutputNone};
            b.output_count = 1;
            render::CompositorEffect3D merge;
            merge.shader = s_comb2.value();
            merge.callback = EffectCallback::PostOpaque;
            merge.order = 2;
            merge.named_textures = {0, 1, -1, -1};
            merge.outputs = {2, render::kCompositorOutputNone, render::kCompositorOutputNone,
                             render::kCompositorOutputNone};
            merge.output_count = 1;
            render::CompositorEffect3D show;
            show.shader = s_grade_fs.value();
            show.callback = EffectCallback::PostTransparent;
            show.constants[0] = {1.0F, 1.0F, 1.0F, 1.0F};
            show.named_textures = {2, -1, -1, -1};
            s.effects = {a, b, merge, show};
            out.emplace_back("independent compute group merge", capture(s));
        }

        for (const render::ShaderId id :
             {s_grade_cs.value(), s_grade_fs.value(), s_dnr.value(), s_mrt2.value(), s_mrt4.value(),
              s_comb4.value(), s_comb2.value(), s_hist.value(), s_wtint.value(), s_whalf.value()}) {
            device.destroy_shader(id);
        }
        device.destroy_mesh(mesh.value());
        device.destroy_texture(lut.value());
        device.destroy_texture(target.value());
        return out;
    };

    const auto software = render::create_software_device();
    const auto sw = run_device_suite(*software);
    CHECK(pixel(sw[9].second, 10, 10)[0] < pixel(sw[10].second, 10, 10)[0]);

    for (auto& device : slash::test::hardware_devices()) {
        if (device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        CAPTURE(render::backend_name(device->backend()));
        const auto hw = run_device_suite(*device);
        REQUIRE(hw.size() == sw.size());
        for (std::size_t i = 0; i < sw.size(); ++i) {
            CAPTURE(sw[i].first);
            const auto [count, first] = differences(hw[i].second, sw[i].second);
            CAPTURE(first);
            CHECK(count <= 24);
        }
    }
}

TEST_CASE("compatibility compositor effects match SoftwareDevice across features") {
    const render::CompiledShader tint_fs =
        compiled({.path = "shaders/compat_tint.hlsl",
                  .code = R"(
void fragment() {
    float4 base = screen_texture(SCREEN_UV);
    COLOR = float4(base.rgb * gain.rgb + add.rgb, 1.0);
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "gain", .components = 4, .slot = 0},
                             {.name = "add", .components = 4, .slot = 1}}});
    const render::CompiledShader depth_fs = compiled({.path = "shaders/compat_depth.hlsl",
                                                      .code = R"(
void fragment() {
    float d = depth_texture(SCREEN_UV);
    COLOR = float4(d * 4.0, d > 0.0 ? 1.0 : 0.0, 0.2, 1.0);
}
)",
                                                      .type = render::ShaderType::Compositor,
                                                      .params = {}});
    const render::CompiledShader normal_fs = compiled({.path = "shaders/compat_normal.hlsl",
                                                       .code = R"(
void fragment() {
    float4 n = normal_roughness_texture(SCREEN_UV);
    COLOR = float4(n.x * 0.5 + 0.5, n.y * 0.5 + 0.5, n.z, n.w);
}
)",
                                                       .type = render::ShaderType::Compositor,
                                                       .params = {}});
    const render::CompiledShader mrt_fs = compiled({.path = "shaders/compat_mrt.hlsl",
                                                    .code = R"(
void fragment() {
    float4 s = screen_texture(SCREEN_UV);
    COLOR = float4(s.r, 0.1, 0.2, 1.0);
    COLOR1 = float4(0.3, s.g, 0.7, 1.0);
}
)",
                                                    .type = render::ShaderType::Compositor,
                                                    .params = {}});
    const render::CompiledShader mix_fs =
        compiled({.path = "shaders/compat_mix.hlsl",
                  .code = R"(
void fragment() {
    float4 a = texture(src_a, SCREEN_UV);
    float4 b = texture(src_b, SCREEN_UV);
    COLOR = float4(a.r, b.g, b.b, 1.0);
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "src_a", .components = 0, .slot = 0},
                             {.name = "src_b", .components = 0, .slot = 1}}});
    const render::CompiledShader hist_fs =
        compiled({.path = "shaders/compat_hist.hlsl",
                  .code = R"(
void fragment() {
    float4 prev = texture(prev_tex, SCREEN_UV);
    float4 cur = float4(step_color.rgb, 1.0);
    COLOR = float4(prev.rgb + cur.rgb, 1.0);
    COLOR1 = COLOR;
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "step_color", .components = 4, .slot = 0},
                             {.name = "prev_tex", .components = 0, .slot = 0}}});
    const render::CompiledShader grade_cs =
        compiled({.path = "shaders/compat_grade_cs.hlsl",
                  .code = R"(
void compute() {
    float4 s = screen_texture(SCREEN_UV);
    COLOR = float4(s.rgb * gain.rgb + float3(0.05, 0.0, 0.1), 1.0);
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "gain", .components = 4, .slot = 0}}});
    const render::CompiledShader discard_fs = compiled({.path = "shaders/compat_discard.hlsl",
                                                        .code = R"(
void fragment() {
    if (SCREEN_UV.x < 0.5) {
        discard;
    }
    COLOR = float4(0.1, 0.8, 0.3, 1.0);
}
)",
                                                        .type = render::ShaderType::Compositor,
                                                        .params = {}});

    const auto make_scene = []() {
        render::Scene3D scene = lit_scene(render::RenderMethod::Compatibility);
        scene.sky.kind = render::SkyKind::Color;
        scene.sky.color = {0.1F, 0.25F, 0.7F};
        return scene;
    };

    const auto run_suite = [&](render::RenderDevice& device) {
        const auto s_tint = device.create_shader(tint_fs);
        const auto s_depth = device.create_shader(depth_fs);
        const auto s_normal = device.create_shader(normal_fs);
        const auto s_mrt = device.create_shader(mrt_fs);
        const auto s_mix = device.create_shader(mix_fs);
        const auto s_hist = device.create_shader(hist_fs);
        const auto s_cs = device.create_shader(grade_cs);
        const auto s_discard = device.create_shader(discard_fs);
        REQUIRE(s_tint.ok());
        REQUIRE(s_depth.ok());
        REQUIRE(s_normal.ok());
        REQUIRE(s_mrt.ok());
        REQUIRE(s_mix.ok());
        REQUIRE(s_hist.ok());
        REQUIRE(s_cs.ok());
        REQUIRE(s_discard.ok());

        const auto mesh =
            device.create_mesh(quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0F), {});
        REQUIRE(mesh.ok());
        const auto target =
            device.create_texture({.width = 64, .height = 64, .render_target = true});
        REQUIRE(target.ok());

        const auto moved = [](float x, float y, float z) {
            return render::Mat4{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                0.0F, 0.0F, 1.0F, 0.0F, x,    y,    z,    1.0F};
        };
        const auto render_one = [&](const render::Scene3D& scene, bool with_mesh = true,
                                    bool with_layer2 = false) {
            auto begun = device.begin_frame(
                {.target = target.value(), .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene});
            const std::string err = begun.ok() ? std::string{} : begun.error().message;
            INFO(err);
            REQUIRE(begun.ok());
            if (with_mesh) {
                render::Material3D mat;
                mat.albedo = {0.9F, 0.2F, 0.1F, 1.0F};
                mat.unshaded = true;
                REQUIRE(device.draw_mesh(mesh.value(), moved(0.0F, 0.0F, 0.0F), mat, 1U).ok());
            }
            if (with_layer2) {
                render::Material3D mat2;
                mat2.albedo = {0.1F, 0.9F, 0.2F, 1.0F};
                mat2.unshaded = true;
                REQUIRE(device.draw_mesh(mesh.value(), moved(0.35F, 0.0F, 0.2F), mat2, 2U).ok());
            }
            REQUIRE(device.end_frame().ok());
            auto out = device.read_texture(target.value());
            REQUIRE(out.ok());
            return out.value();
        };

        std::vector<std::pair<std::string, render::Image>> out;
        out.emplace_back("plain compat", render_one(make_scene()));

        for (const EffectCallback point :
             {EffectCallback::PreOpaque, EffectCallback::PostOpaque, EffectCallback::PostSky,
              EffectCallback::PreTransparent, EffectCallback::PostTransparent,
              EffectCallback::PostUpscale, EffectCallback::PostTonemap}) {
            render::Scene3D s = make_scene();
            render::CompositorEffect3D fx;
            fx.shader = s_tint.value();
            fx.callback = point;
            fx.constants[0] = {0.5F, 1.0F, 0.5F, 1.0F};
            fx.constants[1] = {0.2F, 0.1F, 0.0F, 0.0F};
            s.effects = {fx};
            out.emplace_back("callback_" + std::to_string(static_cast<int>(point)), render_one(s));
        }

        {
            render::Scene3D s = make_scene();
            render::CompositorEffect3D fx;
            fx.shader = s_depth.value();
            fx.callback = EffectCallback::PostTransparent;
            s.effects = {fx};
            out.emplace_back("compat depth", render_one(s));
        }
        {
            render::Scene3D s = make_scene();
            render::CompositorEffect3D fx;
            fx.shader = s_normal.value();
            fx.callback = EffectCallback::PostTransparent;
            fx.normal_roughness = true;
            s.effects = {fx};
            out.emplace_back("compat neutral normal", render_one(s));
        }
        {
            render::Scene3D s = make_scene();
            s.effect_textures = {{.name = "a",
                                  .format = render::CompositorTextureFormat::Rgba8,
                                  .size_space = render::CompositorSizeSpace::Scene,
                                  .filter = render::CompositorFilter::Nearest,
                                  .scale = 1.0F},
                                 {.name = "b",
                                  .format = render::CompositorTextureFormat::Rgba16f,
                                  .size_space = render::CompositorSizeSpace::Scene,
                                  .filter = render::CompositorFilter::Linear,
                                  .scale = 1.0F},
                                 {.name = "small",
                                  .format = render::CompositorTextureFormat::Rgba8,
                                  .size_space = render::CompositorSizeSpace::Scene,
                                  .filter = render::CompositorFilter::Nearest,
                                  .width = 16,
                                  .height = 16}};
            render::CompositorEffect3D split;
            split.shader = s_mrt.value();
            split.callback = EffectCallback::PostOpaque;
            split.output_count = 2;
            split.outputs = {0, 1, render::kCompositorOutputNone, render::kCompositorOutputNone};
            render::CompositorEffect3D shrink;
            shrink.shader = s_tint.value();
            shrink.callback = EffectCallback::PostOpaque;
            shrink.order = 1;
            shrink.constants[0] = {1.0F, 1.0F, 1.0F, 1.0F};
            shrink.outputs = {2, render::kCompositorOutputNone, render::kCompositorOutputNone,
                              render::kCompositorOutputNone};
            render::CompositorEffect3D join;
            join.shader = s_mix.value();
            join.callback = EffectCallback::PostTransparent;
            join.named_textures = {0, 2, -1, -1};
            s.effects = {split, shrink, join};
            out.emplace_back("compat named mrt", render_one(s));
        }
        {
            render::Scene3D s = make_scene();
            s.effect_textures = {{.name = "hist",
                                  .format = render::CompositorTextureFormat::Rgba16f,
                                  .size_space = render::CompositorSizeSpace::Scene,
                                  .filter = render::CompositorFilter::Nearest,
                                  .scale = 1.0F,
                                  .history = true}};
            render::CompositorEffect3D fx;
            fx.shader = s_hist.value();
            fx.callback = EffectCallback::PostTransparent;
            fx.constants[0] = {0.25F, 0.0F, 0.0F, 1.0F};
            fx.named_textures = {0, -1, -1, -1};
            fx.output_count = 2;
            fx.outputs = {render::kCompositorOutputScreen, 0, render::kCompositorOutputNone,
                          render::kCompositorOutputNone};
            s.effects = {fx};
            out.emplace_back("compat history f1", render_one(s));
            out.emplace_back("compat history f2", render_one(s));
        }
        {
            render::Scene3D s = make_scene();
            render::CompositorEffect3D fx;
            fx.shader = s_cs.value();
            fx.callback = EffectCallback::PostTransparent;
            fx.constants[0] = {0.5F, 0.8F, 1.0F, 1.0F};
            s.effects = {fx};
            out.emplace_back("compat compute", render_one(s));
        }
        {
            render::Scene3D s = make_scene();
            s.camera_layer_mask = 1U;
            render::MeshPass3D mp;
            mp.callback = EffectCallback::PostOpaque;
            mp.layer_mask = 2U;
            mp.queue = render::MeshPassQueue::Opaque;
            mp.depth_test = false;
            mp.depth_write = false;
            mp.output = render::kCompositorOutputScreen;
            s.mesh_passes = {mp};
            out.emplace_back("compat mesh pass", render_one(s, true, true));
        }
        {
            render::Scene3D s = make_scene();
            s.effect_textures = {{.name = "mp_depth",
                                  .format = render::CompositorTextureFormat::Rgba8,
                                  .size_space = render::CompositorSizeSpace::Scene,
                                  .filter = render::CompositorFilter::Nearest,
                                  .scale = 1.0F}};
            render::MeshPass3D mp;
            mp.callback = EffectCallback::PostOpaque;
            mp.layer_mask = 1U;
            mp.queue = render::MeshPassQueue::Opaque;
            mp.depth_test = true;
            mp.depth_write = false;
            mp.depth_compare = render::DepthCompare::LessEqual;
            mp.output = 0;
            mp.clear_output = true;
            mp.clear_color = {.r = 0.05F, .g = 0.1F, .b = 0.15F, .a = 1.0F};
            s.mesh_passes = {mp};
            render::CompositorEffect3D show;
            show.shader = s_mix.value();
            show.callback = EffectCallback::PostTransparent;
            show.named_textures = {0, 0, -1, -1};
            s.effects = {show};
            out.emplace_back("compat mesh pass named depth_test", render_one(s, true, false));
        }
        {
            render::Scene3D s = make_scene();
            render::CompositorEffect3D fx;
            fx.shader = s_tint.value();
            fx.callback = EffectCallback::PostOpaque;
            fx.constants[0] = {0.5F, 1.0F, 0.5F, 1.0F};
            fx.constants[1] = {0.2F, 0.0F, 0.1F, 0.0F};
            s.effects = {fx};
            out.emplace_back("compat no mesh sky effect", render_one(s, false, false));
        }
        {
            render::Scene3D s = make_scene();
            render::CompositorEffect3D fx;
            fx.shader = s_discard.value();
            fx.callback = EffectCallback::PostTransparent;
            s.effects = {fx};
            out.emplace_back("compat discard on screen", render_one(s));
        }
        {
            render::Scene3D s = make_scene();
            s.effect_textures = {{.name = "rg16",
                                  .format = render::CompositorTextureFormat::Rg16f,
                                  .size_space = render::CompositorSizeSpace::Scene,
                                  .filter = render::CompositorFilter::Nearest,
                                  .scale = 1.0F},
                                 {.name = "r16",
                                  .format = render::CompositorTextureFormat::R16f,
                                  .size_space = render::CompositorSizeSpace::Scene,
                                  .filter = render::CompositorFilter::Nearest,
                                  .scale = 1.0F},
                                 {.name = "r8",
                                  .format = render::CompositorTextureFormat::R8,
                                  .size_space = render::CompositorSizeSpace::Scene,
                                  .filter = render::CompositorFilter::Nearest,
                                  .scale = 1.0F}};
            render::CompositorEffect3D write_rg;
            write_rg.shader = s_mrt.value();
            write_rg.callback = EffectCallback::PostOpaque;
            write_rg.output_count = 2;
            write_rg.outputs = {0, 1, render::kCompositorOutputNone, render::kCompositorOutputNone};
            render::CompositorEffect3D write_r8;
            write_r8.shader = s_tint.value();
            write_r8.callback = EffectCallback::PostOpaque;
            write_r8.order = 1;
            write_r8.constants[0] = {1.0F, 0.0F, 0.0F, 1.0F};
            write_r8.outputs = {2, render::kCompositorOutputNone, render::kCompositorOutputNone,
                                render::kCompositorOutputNone};
            render::CompositorEffect3D show;
            show.shader = s_mix.value();
            show.callback = EffectCallback::PostTransparent;
            show.named_textures = {0, 2, -1, -1};
            s.effects = {write_rg, write_r8, show};
            out.emplace_back("compat rg16f r16f r8 formats", render_one(s));
        }
        {
            render::Scene3D s = make_scene();
            s.post.adjustments = true;
            s.post.brightness = 1.2F;
            render::CompositorEffect3D fx;
            fx.shader = s_tint.value();
            fx.callback = EffectCallback::PostTonemap;
            fx.constants[0] = {0.8F, 1.0F, 0.9F, 1.0F};
            fx.constants[1] = {0.0F, 0.05F, 0.1F, 0.0F};
            s.effects = {fx};
            out.emplace_back("compat post plus post_tonemap", render_one(s));
        }

        for (const render::ShaderId id :
             {s_tint.value(), s_depth.value(), s_normal.value(), s_mrt.value(), s_mix.value(),
              s_hist.value(), s_cs.value(), s_discard.value()}) {
            device.destroy_shader(id);
        }
        device.destroy_mesh(mesh.value());
        device.destroy_texture(target.value());
        return out;
    };

    const auto software = render::create_software_device();
    const auto sw = run_suite(*software);
    CHECK(pixel(sw[9].second, 10, 10) == std::array<int, 3>{128, 128, 255});
    CHECK(pixel(sw[9].second, 30, 30) == std::array<int, 3>{128, 128, 255});
    const std::size_t n_at = ((std::size_t{10} * sw[9].second.width) + 10) * 4 + 3;
    CHECK(sw[9].second.pixels[n_at] == 255);
    CHECK(pixel(sw[11].second, 10, 10)[0] == 64);
    CHECK(pixel(sw[12].second, 10, 10)[0] == 128);
    CHECK(pixel(sw[11].second, 10, 10)[0] < pixel(sw[12].second, 10, 10)[0]);
    CHECK(pixel(sw[2].second, 2, 2) == pixel(sw[0].second, 2, 2));
    CHECK(pixel(sw[3].second, 2, 2) != pixel(sw[0].second, 2, 2));
    CHECK(pixel(sw[5].second, 30, 30) != pixel(sw[0].second, 30, 30));
    CHECK(differences(sw[14].second, sw[0].second).first > 0);
    CHECK(differences(sw[15].second, sw[0].second).first > 0);
    CHECK(differences(sw[16].second, sw[0].second).first > 0);
    CHECK(differences(sw[17].second, sw[0].second).first > 0);

    for (auto& device : slash::test::hardware_devices()) {
        const bool opengl = device->backend() == render::Backend::OpenGl ||
                            device->backend() == render::Backend::OpenGlEs;
        CAPTURE(render::backend_name(device->backend()));
        const auto hw = run_suite(*device);
        REQUIRE(hw.size() == sw.size());
        for (std::size_t i = 0; i < sw.size(); ++i) {
            CAPTURE(sw[i].first);
            const render::Image& want =
                (opengl && sw[i].first == "compat compute") ? sw[0].second : sw[i].second;
            const auto [count, first] = differences(hw[i].second, want);
            CAPTURE(first);
            CHECK(count <= 24);
        }
    }
}

TEST_CASE("compatibility shadowed effects, AlphaHash override, and cluster mesh pass match "
          "SoftwareDevice") {
    const render::CompiledShader tint_fs =
        compiled({.path = "shaders/compat_shadow_tint.hlsl",
                  .code = R"(
void fragment() {
    float4 base = screen_texture(SCREEN_UV);
    COLOR = float4(base.rgb * gain.rgb + add.rgb, 1.0);
}
)",
                  .type = render::ShaderType::Compositor,
                  .params = {{.name = "gain", .components = 4, .slot = 0},
                             {.name = "add", .components = 4, .slot = 1}}});
    const render::CompiledShader disp_spatial =
        compiled({.path = "shaders/compat_cluster_override.hlsl",
                  .code = R"(
void vertex() {
    VERTEX.z += 0.1;
}
void fragment() {
    ALBEDO = float3(0.95, 0.2, 0.15);
}
)",
                  .type = render::ShaderType::Spatial,
                  .params = {}});

    const auto make_shadow_image = [&](render::RenderDevice& device, bool shadows) {
        const auto s_tint = device.create_shader(tint_fs);
        REQUIRE(s_tint.ok());
        const auto floor_mesh =
            device.create_mesh(quad({0, 0, 0}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}, 5.0F), {});
        const auto box_mesh = device.create_mesh(cube(), {});
        const auto target =
            device.create_texture({.width = 64, .height = 64, .render_target = true});
        REQUIRE(floor_mesh.ok());
        REQUIRE(box_mesh.ok());
        REQUIRE(target.ok());

        render::Scene3D scene = lit_scene(render::RenderMethod::Compatibility);
        scene.lights[0].shadow = shadows;
        scene.sky.kind = render::SkyKind::Color;
        scene.sky.color = {0.1F, 0.2F, 0.4F};
        render::CompositorEffect3D fx;
        fx.shader = s_tint.value();
        fx.callback = EffectCallback::PostTransparent;
        fx.constants[0] = {0.9F, 1.0F, 0.95F, 1.0F};
        fx.constants[1] = {0.0F, 0.0F, 0.02F, 0.0F};
        scene.effects = {fx};

        REQUIRE(
            device
                .begin_frame(
                    {.target = target.value(), .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                .ok());
        render::Material3D floor_mat;
        floor_mat.albedo = {0.85F, 0.85F, 0.85F, 1.0F};
        render::Material3D box_mat;
        box_mat.albedo = {0.9F, 0.3F, 0.2F, 1.0F};
        REQUIRE(device.draw_mesh(floor_mesh.value(), placed(0, 0, 0, 0), floor_mat, 1U).ok());
        REQUIRE(device.draw_mesh(box_mesh.value(), placed(0, 0.0F, 0.5F, 0.0F), box_mat, 1U).ok());
        REQUIRE(device.end_frame().ok());
        auto out = device.read_texture(target.value());
        REQUIRE(out.ok());

        device.destroy_texture(target.value());
        device.destroy_mesh(box_mesh.value());
        device.destroy_mesh(floor_mesh.value());
        device.destroy_shader(s_tint.value());
        return out.value();
    };

    const auto make_alpha_hash_override = [&](render::RenderDevice& device) {
        const auto mesh =
            device.create_mesh(quad({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 2.0F), {});
        const auto target =
            device.create_texture({.width = 32, .height = 32, .render_target = true});
        REQUIRE(mesh.ok());
        REQUIRE(target.ok());

        render::Scene3D scene;
        scene.method = render::RenderMethod::Compatibility;
        scene.camera = render::look_at({0.0F, 0.0F, 2.5F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
        scene.camera_layer_mask = 1U;
        render::Material3D override_mat;
        override_mat.albedo = {0.1F, 0.9F, 0.2F, 1.0F};
        override_mat.unshaded = true;
        override_mat.transparency = render::Transparency::AlphaHash;
        override_mat.alpha_hash_scale = 1.0F;
        scene.mesh_passes.push_back({.callback = EffectCallback::PostOpaque,
                                     .layer_mask = 2U,
                                     .queue = render::MeshPassQueue::Opaque,
                                     .output = render::kCompositorOutputScreen,
                                     .depth_test = false,
                                     .depth_write = false,
                                     .override_material = override_mat});

        REQUIRE(
            device
                .begin_frame(
                    {.target = target.value(), .clear = {0.05F, 0.05F, 0.1F, 1.0F}, .scene = scene})
                .ok());
        render::Material3D opaque_mat;
        opaque_mat.albedo = {0.8F, 0.1F, 0.1F, 1.0F};
        opaque_mat.unshaded = true;
        REQUIRE(device.draw_mesh(mesh.value(), placed(0, 0, 0, 0), opaque_mat, 2U).ok());
        REQUIRE(device.end_frame().ok());
        auto out = device.read_texture(target.value());
        REQUIRE(out.ok());

        device.destroy_texture(target.value());
        device.destroy_mesh(mesh.value());
        return out.value();
    };

    const auto make_cluster_override = [&](render::RenderDevice& device, bool spatial_override) {
        const auto back_quad = quad({0, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, 0, -1}, 2.0F);
        const std::vector<std::uint32_t> indices{0, 1, 2, 3, 4, 5};
        const render::ClusterGroupDesc group{
            .center = {0, 0, 0}, .radius = 2.0F, .error = std::numeric_limits<float>::max()};
        const render::ClusterDesc cluster{.first_index = 0,
                                          .index_count = 6,
                                          .center = {0, 0, 0},
                                          .radius = 2.0F,
                                          .cone_apex = {0, 0, 0},
                                          .cone_axis = {0, 0, -1},
                                          .cone_cutoff = 0.25F,
                                          .refined = -1,
                                          .group = 0};
        const auto cmesh = device.create_cluster_mesh({.vertices = back_quad,
                                                       .indices = indices,
                                                       .groups = std::span(&group, 1),
                                                       .clusters = std::span(&cluster, 1),
                                                       .low = {-1, -1, -0.1F},
                                                       .high = {1, 1, 0.1F}});
        const auto target =
            device.create_texture({.width = 32, .height = 32, .render_target = true});
        REQUIRE(cmesh.ok());
        REQUIRE(target.ok());

        render::ShaderId sh = render::ShaderId::None;
        if (spatial_override) {
            const auto made = device.create_shader(disp_spatial);
            REQUIRE(made.ok());
            sh = made.value();
        }

        render::Scene3D scene;
        scene.method = render::RenderMethod::Compatibility;
        scene.camera = render::look_at({0.0F, 0.0F, 2.5F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
        scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
        scene.camera_layer_mask = 1U;
        render::MeshPass3D mp;
        mp.callback = EffectCallback::PostOpaque;
        mp.layer_mask = 2U;
        mp.queue = render::MeshPassQueue::Opaque;
        mp.depth_test = false;
        mp.depth_write = false;
        mp.output = render::kCompositorOutputScreen;
        mp.override_cull = render::CullMode::Front;
        if (spatial_override) {
            render::Material3D override_mat;
            override_mat.shader = sh;
            override_mat.unshaded = true;
            override_mat.cull = render::CullMode::Front;
            mp.override_material = override_mat;
        }
        scene.mesh_passes = {mp};

        render::ClusterDrawView cull_view;
        cull_view.camera = {0.0F, 0.0F, 2.5F};
        cull_view.projection = 16.0F;
        cull_view.height = 2.0F;
        cull_view.near = 0.1F;
        cull_view.scale = 1.0F;
        cull_view.enable_culling = true;
        cull_view.cull_back_faces = true;

        REQUIRE(
            device
                .begin_frame(
                    {.target = target.value(), .clear = {0.05F, 0.05F, 0.1F, 1.0F}, .scene = scene})
                .ok());
        render::Material3D mat;
        mat.albedo = {0.1F, 0.3F, 0.9F, 1.0F};
        mat.unshaded = true;
        REQUIRE(
            device.draw_cluster_mesh(cmesh.value(), placed(0, 0, 0, 0), mat, cull_view, 2U).ok());
        REQUIRE(device.end_frame().ok());
        auto out = device.read_texture(target.value());
        REQUIRE(out.ok());

        if (sh != render::ShaderId::None) {
            device.destroy_shader(sh);
        }
        device.destroy_texture(target.value());
        device.destroy_cluster_mesh(cmesh.value());
        return out.value();
    };

    const auto software = render::create_software_device();
    const render::Image sw_shadowed = make_shadow_image(*software, true);
    const render::Image sw_unshadowed = make_shadow_image(*software, false);
    CHECK(differences(sw_shadowed, sw_unshadowed).first > 20);
    const render::Image sw_alpha_hash = make_alpha_hash_override(*software);
    CHECK(pixel(sw_alpha_hash, 16, 16)[1] > 180);
    const render::Image sw_cluster_front = make_cluster_override(*software, false);
    CHECK(pixel(sw_cluster_front, 16, 16)[2] > 180);
    const render::Image sw_cluster_spatial = make_cluster_override(*software, true);
    CHECK(pixel(sw_cluster_spatial, 16, 16)[0] > 180);

    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const auto [s_diff, s_first] =
            differences(make_shadow_image(*device, true), sw_shadowed, 3);
        CAPTURE(s_first);
        CHECK(s_diff <= 40);

        const auto [h_diff, h_first] =
            differences(make_alpha_hash_override(*device), sw_alpha_hash);
        CAPTURE(h_first);
        CHECK(h_diff <= 24);

        const auto [cf_diff, cf_first] =
            differences(make_cluster_override(*device, false), sw_cluster_front);
        CAPTURE(cf_first);
        CHECK(cf_diff <= 24);

        const auto [cs_diff, cs_first] =
            differences(make_cluster_override(*device, true), sw_cluster_spatial);
        CAPTURE(cs_first);
        CHECK(cs_diff <= 24);
    }
}
