#include "../engine/render/src/mesh_shading.hpp"
#include "devices.hpp"

#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace render = slash::render;
using render::Image;
using render::Light3D;
using render::LightType;
using render::RenderDevice;
using render::ShadowCasting;
using render::Vertex3D;
using Mat4 = std::array<float, 16>;
using Float3 = std::array<float, 3>;

namespace {

template <typename T>
std::string error_of(const slash::Result<T>& result) {
    return result.ok() ? "(succeeded)" : result.error().message;
}

Float3 scaled(const Float3& v, float s) {
    return {v[0] * s, v[1] * s, v[2] * s};
}
Float3 sum(const Float3& a, const Float3& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}

std::vector<Vertex3D> quad(const Float3& center, const Float3& u, const Float3& up,
                           const Float3& normal, float size) {
    const auto corner = [&](float s, float t) {
        return Vertex3D{
            .position = sum(center, sum(scaled(u, s * size * 0.5F), scaled(up, t * size * 0.5F))),
            .normal = normal,
            .tangent = {u[0], u[1], u[2], 1.0F},
            .uv = {(s + 1.0F) * 0.5F, (1.0F - t) * 0.5F}};
    };
    const Vertex3D top_left = corner(-1.0F, 1.0F);
    const Vertex3D top_right = corner(1.0F, 1.0F);
    const Vertex3D bottom_right = corner(1.0F, -1.0F);
    const Vertex3D bottom_left = corner(-1.0F, -1.0F);
    return {top_left, top_right, bottom_right, top_left, bottom_right, bottom_left};
}

std::vector<Vertex3D> cube() {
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
    std::vector<Vertex3D> out;
    for (const Face& face : faces) {
        const std::vector<Vertex3D> side =
            quad(scaled(face.normal, 0.5F), face.u, face.up, face.normal, 1.0F);
        out.insert(out.end(), side.begin(), side.end());
    }
    return out;
}

Mat4 moved(float x, float y, float z) {
    return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1};
}

std::array<int, 4> pixel(const Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = (std::size_t{y} * image.width + x) * 4;
    return {image.pixels.at(at), image.pixels.at(at + 1), image.pixels.at(at + 2),
            image.pixels.at(at + 3)};
}

Light3D shadowed(LightType type) {
    Light3D light{.type = type, .shadow = true};
    if (type == LightType::Directional) {
        light.direction = {0.70710677F, -0.70710677F, 0.0F};
        light.up = {0.70710677F, 0.70710677F, 0.0F};
        light.shadow_normal_bias = 3.0F;
    } else {
        light.position = {-1.5F, 3.0F, 0.0F};
        light.energy = 4.0F;
        light.range = 10.0F;
        light.attenuation = 0.5F;
        light.direction = {0.6401844F, -0.7682213F, 0.0F};
        light.up = {0.7682213F, 0.6401844F, 0.0F};
        light.spot_angle = 50.0F;
        light.shadow_bias = type == LightType::Spot ? 0.03F : 0.1F;
    }
    return light;
}

render::Scene3D above(const Light3D& light) {
    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 6.0F, 0.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F});
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 20.0F);
    scene.ambient = {0.3F, 0.3F, 0.3F};
    scene.lights = {light};
    scene.shadows = {.directional_size = 2048, .positional_size = 2048};
    return scene;
}

struct Caster {
    ShadowCasting shadows = ShadowCasting::On;
    std::uint32_t layers = 1;
};

Image draw_shadow(RenderDevice& device, const render::Scene3D& scene, const Caster& caster,
                  std::uint32_t size = 32) {
    auto target = device.create_texture({.width = size, .height = size, .render_target = true});
    REQUIRE(target.ok());
    auto box = device.create_mesh(cube(), {});
    REQUIRE(box.ok());
    auto floor = device.create_mesh(quad({0, 0, 0}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}, 8.0F), {});
    REQUIRE(floor.ok());
    const auto begun = device.begin_frame({.target = target.value(), .clear = {}, .scene = scene});
    REQUIRE_MESSAGE(begun.ok(), error_of(begun));
    const auto floor_drawn =
        device.draw_mesh(floor.value(), moved(0, 0, 0), {.albedo = {0.8F, 0.8F, 0.8F, 1.0F}});
    REQUIRE_MESSAGE(floor_drawn.ok(), error_of(floor_drawn));
    const auto box_drawn =
        device.draw_mesh(box.value(), moved(0, 1.0F, 0), {.albedo = {0.9F, 0.2F, 0.2F, 1.0F}},
                         caster.layers, caster.shadows);
    REQUIRE_MESSAGE(box_drawn.ok(), error_of(box_drawn));
    const auto ended = device.end_frame();
    REQUIRE_MESSAGE(ended.ok(), error_of(ended));
    auto image = device.read_texture(target.value());
    REQUIRE_MESSAGE(image.ok(), error_of(image));
    device.destroy_mesh(box.value());
    device.destroy_mesh(floor.value());
    device.destroy_texture(target.value());
    return image.value();
}

constexpr std::array<std::uint32_t, 2> kShaded{23, 16};
constexpr std::array<std::uint32_t, 2> kLit{8, 16};
constexpr std::array<std::uint32_t, 2> kTop{16, 16};

int at(const Image& image, const std::array<std::uint32_t, 2>& where) {
    return pixel(image, where[0], where[1])[1];
}

}

TEST_CASE("lights with shadows take slots, directional and positional apart") {
    render::Scene3D scene;
    scene.lights = {shadowed(LightType::Omni),
                    {.type = LightType::Directional},
                    shadowed(LightType::Directional),
                    shadowed(LightType::Spot)};
    const std::vector<int> slots = render::detail::shadow_slots(scene);
    CHECK(slots == std::vector<int>{0, -1, 0, 1});
    scene.lights.assign(render::kMaxDirectionalShadows + 1, shadowed(LightType::Directional));
    CHECK(render::detail::shadow_slots(scene)[render::kMaxDirectionalShadows] == -1);
}

TEST_CASE("shadow plans split the atlases") {
    render::Scene3D scene = above(shadowed(LightType::Directional));
    scene.lights.push_back(shadowed(LightType::Omni));
    scene.lights.push_back(shadowed(LightType::Spot));
    scene.shadows = {};
    const render::detail::ShadowPlan plan = render::detail::plan_shadows(scene, 1024);
    CHECK(plan.directional_size == 1024);
    CHECK(plan.positional_size == 1024);
    REQUIRE(plan.passes.size() == 11);
    const std::array<std::array<std::uint32_t, 2>, 4> cascades{
        {{0, 0}, {512, 0}, {0, 512}, {512, 512}}};
    for (std::size_t i = 0; i < 4; ++i) {
        CAPTURE(i);
        const render::detail::ShadowPass& pass = plan.passes[i];
        CHECK_FALSE(pass.positional);
        CHECK(pass.light == 0);
        CHECK(pass.rect.x == cascades.at(i)[0]);
        CHECK(pass.rect.y == cascades.at(i)[1]);
        CHECK(pass.rect.width == 512);
    }
    for (std::size_t i = 0; i < 7; ++i) {
        CAPTURE(i);
        const render::detail::ShadowPass& pass = plan.passes[4 + i];
        CHECK(pass.positional);
        CHECK(pass.light == (i < 6 ? 1 : 2));
        CHECK(pass.rect.x == (i % 4) * 256);
        CHECK(pass.rect.y == (i / 4) * 256);
        CHECK(pass.rect.width == 256);
    }
    const render::detail::MeshDirectionalShadowUniforms& directional =
        plan.uniforms->directional[0];
    CHECK(directional.splits[0] == doctest::Approx(0.1F + (0.1F * 19.9F)));
    CHECK(directional.splits[3] == doctest::Approx(20.0F));
    CHECK(directional.params[3] == 4.0F);
    CHECK(plan.uniforms->positional[0].params[3] == 6.0F);
    CHECK(plan.uniforms->positional[1].params[3] == 1.0F);
    CHECK(plan.uniforms->filters[0] == 5.0F);
    scene.shadows.directional_quality = render::ShadowQuality::Hard;
    scene.shadows.positional_quality = render::ShadowQuality::SoftUltra;
    const render::detail::ShadowPlan sharper = render::detail::plan_shadows(scene, 1024);
    CHECK(sharper.uniforms->filters[0] == 1.0F);
    CHECK(sharper.uniforms->filters[1] == 13.0F);

    scene.lights = {shadowed(LightType::Directional), shadowed(LightType::Directional)};
    scene.lights[0].shadow_mode = render::DirectionalShadowMode::Parallel2Splits;
    scene.lights[1].shadow_mode = render::DirectionalShadowMode::Orthogonal;
    const render::detail::ShadowPlan two = render::detail::plan_shadows(scene, 1024);
    REQUIRE(two.passes.size() == 3);
    CHECK(two.positional_size == 0);
    CHECK(two.passes[0].rect.width == 512);
    CHECK(two.passes[0].rect.height == 512);
    CHECK(two.passes[1].rect.y == 512);
    CHECK(two.passes[2].rect.x == 512);
    CHECK(two.passes[2].rect.height == 1024);

    scene.lights[0].shadow = false;
    scene.lights[1].shadow = false;
    const render::detail::ShadowPlan none = render::detail::plan_shadows(scene, 1024);
    CHECK(none.passes.empty());
    CHECK(none.directional_size == 0);
}

TEST_CASE("shadow passes skip meshes that don't cast for their light") {
    render::Scene3D scene = above(shadowed(LightType::Directional));
    scene.lights[0].shadow_mode = render::DirectionalShadowMode::Orthogonal;
    const render::detail::ShadowPlan plan = render::detail::plan_shadows(scene, 512);
    REQUIRE_FALSE(plan.passes.empty());
    const render::detail::ShadowPass& pass = plan.passes[0];
    const render::detail::Bounds unit{.low = {-0.5F, -0.5F, -0.5F}, .high = {0.5F, 0.5F, 0.5F}};
    render::detail::MeshDraw draw;
    draw.transform = moved(0, 1, 0);
    CHECK(render::detail::shadow_pass_draws(pass, draw, unit));
    draw.shadows = ShadowCasting::Off;
    CHECK_FALSE(render::detail::shadow_pass_draws(pass, draw, unit));
    draw.shadows = ShadowCasting::ShadowsOnly;
    CHECK(render::detail::shadow_pass_draws(pass, draw, unit));
    draw.material.transparency = render::Transparency::Alpha;
    CHECK_FALSE(render::detail::shadow_pass_draws(pass, draw, unit));
    draw.material.transparency = render::Transparency::AlphaScissor;
    CHECK(render::detail::shadow_pass_draws(pass, draw, unit));
    draw.layers = 2;
    scene.lights[0].shadow_caster_mask = 1;
    const render::detail::ShadowPlan masked = render::detail::plan_shadows(scene, 512);
    CHECK_FALSE(render::detail::shadow_pass_draws(masked.passes[0], draw, unit));
    draw.layers = 1;
    draw.transform = moved(500, 0, 0);
    CHECK_FALSE(render::detail::shadow_pass_draws(pass, draw, unit));

    render::detail::MeshDraw culled;
    CHECK(render::detail::shadow_cull(pass, culled) == render::CullMode::Back);
    culled.shadows = ShadowCasting::DoubleSided;
    CHECK(render::detail::shadow_cull(pass, culled) == render::CullMode::Disabled);
    culled.shadows = ShadowCasting::On;
    render::detail::ShadowPass reversed = pass;
    reversed.reverse_cull = true;
    CHECK(render::detail::shadow_cull(reversed, culled) == render::CullMode::Front);
}

TEST_CASE("every device darkens what a cube shades from each kind of light") {
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        for (const LightType type : {LightType::Directional, LightType::Omni, LightType::Spot}) {
            CAPTURE(static_cast<int>(type));
            const Light3D light = shadowed(type);
            const render::Scene3D scene = above(light);
            render::Scene3D unshadowed = scene;
            unshadowed.lights[0].shadow = false;
            const Image with = draw_shadow(*device, scene, {});
            const Image without = draw_shadow(*device, unshadowed, {});
            CAPTURE(at(with, kShaded));
            CAPTURE(at(without, kShaded));
            CHECK(at(with, kShaded) + 30 < at(without, kShaded));
            CHECK(std::abs(at(with, kLit) - at(without, kLit)) <= 1);
            CHECK(std::abs(at(with, kTop) - at(without, kTop)) <= 1);

            render::Scene3D half = scene;
            half.lights[0].shadow_opacity = 0.5F;
            const int between = at(draw_shadow(*device, half, {}), kShaded);
            CHECK(between > at(with, kShaded) + 5);
            CHECK(between + 5 < at(without, kShaded));
            half.lights[0].shadow_opacity = 0.0F;
            CHECK(std::abs(at(draw_shadow(*device, half, {}), kShaded) - at(without, kShaded)) <=
                  1);
            CHECK(
                std::abs(at(draw_shadow(*device, scene, {.shadows = ShadowCasting::Off}), kShaded) -
                         at(without, kShaded)) <= 1);
            render::Scene3D masked = scene;
            masked.lights[0].shadow_caster_mask = 2;
            CHECK(std::abs(at(draw_shadow(*device, masked, {.layers = 1}), kShaded) -
                           at(without, kShaded)) <= 1);
            const Image only = draw_shadow(*device, scene, {.shadows = ShadowCasting::ShadowsOnly});
            CHECK(at(only, kShaded) == at(with, kShaded));
            CHECK(pixel(only, kTop[0], kTop[1])[0] == pixel(only, kTop[0], kTop[1])[1]);
            CHECK(pixel(with, kTop[0], kTop[1])[0] > pixel(with, kTop[0], kTop[1])[1] + 50);
        }
    }
}

TEST_CASE("GPUs draw shadows as the software device does") {
    render::Scene3D scene = above(shadowed(LightType::Directional));
    scene.lights.push_back(shadowed(LightType::Omni));
    scene.lights.push_back(shadowed(LightType::Spot));
    scene.lights[2].position = {1.5F, 3.0F, 1.0F};
    scene.lights[2].direction = {-0.4472136F, -0.8944272F, 0.0F};
    scene.lights[2].up = {-0.8944272F, 0.4472136F, 0.0F};
    scene.shadows.directional_quality = render::ShadowQuality::SoftHigh;
    scene.shadows.positional_quality = render::ShadowQuality::Hard;
    const Image expected = draw_shadow(*render::create_software_device(), scene, {}, 64);
    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image image = draw_shadow(*device, scene, {}, 64);
        int differing = 0;
        int worst = 0;
        for (std::uint32_t y = 0; y < image.height; ++y) {
            for (std::uint32_t x = 0; x < image.width; ++x) {
                const std::array<int, 4> a = pixel(image, x, y);
                const std::array<int, 4> b = pixel(expected, x, y);
                int most = 0;
                for (std::size_t c = 0; c < 4; ++c) {
                    most = std::max(most, std::abs(a.at(c) - b.at(c)));
                }
                differing += most > 3 ? 1 : 0;
                worst = std::max(worst, most);
            }
        }
        CAPTURE(worst);
        CHECK(differing <= 40);
    }
}

TEST_CASE("devices check shadow settings and light numbers") {
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        auto target = device->create_texture({.width = 4, .height = 4, .render_target = true});
        REQUIRE(target.ok());
        render::Scene3D scene = above(shadowed(LightType::Directional));
        scene.shadows.directional_size = 300;
        auto began = device->begin_frame({.target = target.value(), .clear = {}, .scene = scene});
        REQUIRE_FALSE(began.ok());
        CHECK(began.error().message.find("powers of two") != std::string::npos);
        scene.shadows.directional_size = 512;
        scene.lights[0].shadow_bias = std::nanf("");
        began = device->begin_frame({.target = target.value(), .clear = {}, .scene = scene});
        REQUIRE_FALSE(began.ok());
        CHECK(began.error().message.find("shadow numbers are finite") != std::string::npos);
        device->destroy_texture(target.value());
    }
}

TEST_CASE("project settings name the shadow atlases' sizes and filters") {
    auto parsed = slash::json::parse(R"({"shadows": {
        "directional_size": 8192, "directional_softness": "hard",
        "positional_atlas_size": 1024, "positional_softness": "soft_ultra"
    }})");
    REQUIRE(parsed.ok());
    const render::ShadowSettings settings = render::shadow_settings_from_json(parsed.value());
    CHECK(settings.directional_size == 8192);
    CHECK(settings.directional_quality == render::ShadowQuality::Hard);
    CHECK(settings.positional_size == 1024);
    CHECK(settings.positional_quality == render::ShadowQuality::SoftUltra);
    auto odd = slash::json::parse(R"({"shadows": {"directional_size": 1000,
        "directional_softness": "blurry"}})");
    REQUIRE(odd.ok());
    CHECK(render::shadow_settings_from_json(odd.value()) == render::ShadowSettings{});
    CHECK(render::valid_shadow_atlas_size(256));
    CHECK(render::valid_shadow_atlas_size(16384));
    CHECK_FALSE(render::valid_shadow_atlas_size(128));
    CHECK_FALSE(render::valid_shadow_atlas_size(32768));
    CHECK_FALSE(render::valid_shadow_atlas_size(3000));
}

TEST_CASE("GPUs draw the last positional shadow slots as the software device does") {
    render::Scene3D scene = above(shadowed(LightType::Directional));
    for (int i = 0; i < 6; ++i) {
        Light3D far = shadowed(LightType::Omni);
        far.position = {40.0F + (static_cast<float>(i) * 10.0F), 3.0F, 40.0F};
        far.energy = 0.01F;
        scene.lights.push_back(far);
    }
    scene.lights.push_back(shadowed(LightType::Omni));
    const Image expected = draw_shadow(*render::create_software_device(), scene, {}, 64);
    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image image = draw_shadow(*device, scene, {}, 64);
        int differing = 0;
        for (std::uint32_t y = 0; y < image.height; ++y) {
            for (std::uint32_t x = 0; x < image.width; ++x) {
                const std::array<int, 4> a = pixel(image, x, y);
                const std::array<int, 4> b = pixel(expected, x, y);
                int most = 0;
                for (std::size_t c = 0; c < 4; ++c) {
                    most = std::max(most, std::abs(a.at(c) - b.at(c)));
                }
                differing += most > 3 ? 1 : 0;
            }
        }
        CHECK(differing <= 40);
    }
}

TEST_CASE("omni shadows honor positional PCF softness settings") {
    const auto edge_mask = [](const Image& hard_img, const Image& soft_img) {
        std::vector<std::uint8_t> mask(std::size_t{hard_img.width} * hard_img.height, 0);
        for (std::uint32_t y = 0; y < hard_img.height; ++y) {
            for (std::uint32_t x = 0; x < hard_img.width; ++x) {
                const auto h = pixel(hard_img, x, y);
                if (h[0] > h[1] + 40) {
                    continue;
                }
                const auto s = pixel(soft_img, x, y);
                if (std::abs(h[1] - s[1]) > 2) {
                    mask[(std::size_t{y} * hard_img.width) + x] = 1;
                }
            }
        }
        return mask;
    };
    const auto count_penumbra = [](const Image& image, const std::vector<std::uint8_t>& mask) {
        int lit = 0;
        int shadowed_px = 0;
        int mid = 0;
        for (std::uint32_t y = 0; y < image.height; ++y) {
            for (std::uint32_t x = 0; x < image.width; ++x) {
                if (mask[(std::size_t{y} * image.width) + x] == 0) {
                    continue;
                }
                const auto p = pixel(image, x, y);
                const int g = p[1];
                if (g >= 180) {
                    ++lit;
                } else if (g <= 115) {
                    ++shadowed_px;
                } else {
                    ++mid;
                }
            }
        }
        CAPTURE(lit);
        CAPTURE(shadowed_px);
        CAPTURE(mid);
        return mid;
    };
    const auto diff_count = [](const Image& a, const Image& b, int tol) {
        int differing = 0;
        for (std::uint32_t y = 0; y < a.height; ++y) {
            for (std::uint32_t x = 0; x < a.width; ++x) {
                const auto pa = pixel(a, x, y);
                const auto pb = pixel(b, x, y);
                int most = 0;
                for (std::size_t c = 0; c < 4; ++c) {
                    most = std::max(most, std::abs(pa.at(c) - pb.at(c)));
                }
                differing += most > tol ? 1 : 0;
            }
        }
        return differing;
    };
    const auto make_omni_scene = [](render::ShadowQuality quality) {
        Light3D omni = shadowed(LightType::Omni);
        omni.position = {-1.8F, 2.2F, 0.2F};
        omni.energy = 6.0F;
        omni.shadow_bias = 0.05F;
        render::Scene3D scene = above(omni);
        scene.shadows = {
            .directional_size = 256, .positional_size = 256, .positional_quality = quality};
        return scene;
    };
    const auto software = render::create_software_device();
    const Image hard = draw_shadow(*software, make_omni_scene(render::ShadowQuality::Hard), {}, 96);
    const Image soft_low =
        draw_shadow(*software, make_omni_scene(render::ShadowQuality::SoftLow), {}, 96);
    const Image soft_high =
        draw_shadow(*software, make_omni_scene(render::ShadowQuality::SoftHigh), {}, 96);
    const std::vector<std::uint8_t> sw_mask = edge_mask(hard, soft_high);
    const int hard_mid = count_penumbra(hard, sw_mask);
    const int low_mid = count_penumbra(soft_low, sw_mask);
    const int high_mid = count_penumbra(soft_high, sw_mask);
    CHECK(low_mid > hard_mid);
    CHECK(high_mid > hard_mid);
    CHECK(high_mid > low_mid);

    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image gpu_hard =
            draw_shadow(*device, make_omni_scene(render::ShadowQuality::Hard), {}, 96);
        const Image gpu_low =
            draw_shadow(*device, make_omni_scene(render::ShadowQuality::SoftLow), {}, 96);
        const Image gpu_high =
            draw_shadow(*device, make_omni_scene(render::ShadowQuality::SoftHigh), {}, 96);
        const std::vector<std::uint8_t> gpu_mask = edge_mask(gpu_hard, gpu_high);
        CHECK(count_penumbra(gpu_low, gpu_mask) > count_penumbra(gpu_hard, gpu_mask));
        CHECK(count_penumbra(gpu_high, gpu_mask) > count_penumbra(gpu_hard, gpu_mask));
        CHECK(count_penumbra(gpu_high, gpu_mask) > count_penumbra(gpu_low, gpu_mask));
        CHECK(diff_count(gpu_low, soft_low, 4) <= 80);
        CHECK(diff_count(gpu_high, soft_high, 4) <= 80);
    }
}

namespace {

bool page_drawn(const render::detail::MeshShadowUniforms& uniforms, std::size_t level,
                std::size_t x, std::size_t y) {
    const std::size_t entry = (level * 256) + (y * 16) + x;
    return ((uniforms.virtual_mask.at(entry / 128).at((entry / 32) % 4) >> (entry % 32)) & 1U) != 0;
}

std::array<float, 2> level_uv(const render::detail::MeshDirectionalShadowUniforms& shadow,
                              std::size_t level, const Float3& p) {
    const Mat4& m = shadow.matrices.at(level);
    const float w = (m[3] * p[0]) + (m[7] * p[1]) + (m[11] * p[2]) + m[15];
    return {((m[0] * p[0]) + (m[4] * p[1]) + (m[8] * p[2]) + m[12]) / w,
            ((m[1] * p[0]) + (m[5] * p[1]) + (m[9] * p[2]) + m[13]) / w};
}

}

TEST_CASE("virtual shadow maps draw only the pages the view reaches") {
    render::Scene3D scene = above(shadowed(LightType::Directional));
    scene.lights[0].shadow_mode = render::DirectionalShadowMode::Virtual;
    scene.lights[0].shadow_max_distance = 16.0F;
    const render::detail::ShadowPlan plan = render::detail::plan_shadows(scene, 1024);
    const render::detail::MeshShadowUniforms& uniforms = *plan.uniforms;
    const render::detail::MeshDirectionalShadowUniforms& shadow = uniforms.directional[0];
    CHECK(uniforms.virtual_shadow[0] == 1.0F);
    CHECK(uniforms.virtual_shadow[1] == doctest::Approx(64.0F / 1024.0F));
    CHECK(uniforms.virtual_shadow[2] == 16.0F);
    CHECK(uniforms.virtual_shadow[3] == 0.0F);
    CHECK(shadow.params[3] == 4.0F);
    CHECK(shadow.splits[0] == doctest::Approx(2.0F));
    CHECK(shadow.splits[3] == doctest::Approx(16.0F));
    REQUIRE_FALSE(plan.passes.empty());
    CHECK(plan.passes.size() < 4 * 256);
    std::vector<std::array<std::uint32_t, 2>> tiles;
    for (const render::detail::ShadowPass& pass : plan.passes) {
        CHECK_FALSE(pass.positional);
        CHECK(pass.rect.width == 64);
        CHECK(pass.rect.x % 64 == 0);
        tiles.push_back({pass.rect.x, pass.rect.y});
    }
    std::ranges::sort(tiles);
    CHECK(std::ranges::adjacent_find(tiles) == tiles.end());

    const std::array<float, 2> uv = level_uv(shadow, 0, {0.0F, 6.0F, 0.0F});
    CHECK(uv[0] == doctest::Approx(0.5F).epsilon(0.1));
    CHECK(uv[1] == doctest::Approx(0.5F).epsilon(0.1));
    CHECK(page_drawn(uniforms, 0, 8, 8));
    CHECK_FALSE(page_drawn(uniforms, 1, 8, 8));
    CHECK_FALSE(page_drawn(uniforms, 3, 0, 0));
    std::size_t drawn = 0;
    for (std::size_t level = 0; level < 4; ++level) {
        for (std::size_t i = 0; i < 256; ++i) {
            drawn += page_drawn(uniforms, level, i % 16, i / 16) ? 1U : 0U;
        }
    }
    CHECK(drawn == plan.passes.size());

    const auto near = render::detail::virtual_shadow_at(uniforms, 0, {0, 5.5F, 0}, {0, 0, 0});
    REQUIRE(near.has_value());
    CHECK(near->level == 0);
    CHECK(near->u >= near->clamp[0]);
    CHECK(near->u <= near->clamp[2]);
    for (std::size_t level = 0; level < 4; ++level) {
        for (std::size_t i = 0; i < 256; ++i) {
            if (!page_drawn(uniforms, level, i % 16, i / 16)) {
                continue;
            }
            const Mat4& m = shadow.matrices.at(level);
            const auto inverse = render::detail::inverse_matrix(m);
            const double u = (static_cast<double>(i % 16) + 0.5) / 16.0;
            const double v = (static_cast<double>(i / 16) + 0.5) / 16.0;
            const double z = 0.5;
            std::array<double, 4> world{};
            for (std::size_t r = 0; r < 4; ++r) {
                world.at(r) = (inverse.at(r) * u) + (inverse.at(4 + r) * v) +
                              (inverse.at(8 + r) * z) + inverse.at(12 + r);
            }
            const Float3 at{static_cast<float>(world[0] / world[3]),
                            static_cast<float>(world[1] / world[3]),
                            static_cast<float>(world[2] / world[3])};
            const auto hit = render::detail::virtual_shadow_at(uniforms, 0, at, {0, 0, 0});
            REQUIRE(hit.has_value());
            if (hit->level != level) {
                continue;
            }
            const auto x = static_cast<std::uint32_t>(hit->u * 1024.0F) / 64 * 64;
            const auto y = static_cast<std::uint32_t>(hit->v * 1024.0F) / 64 * 64;
            CHECK(std::ranges::any_of(plan.passes, [&](const render::detail::ShadowPass& pass) {
                return pass.rect.x == x && pass.rect.y == y;
            }));
        }
    }
    const auto below = render::detail::virtual_shadow_at(uniforms, 0, {0, 0, 0}, {0, 0, 0});
    REQUIRE(below.has_value());
    CHECK(below->level >= 1);
    CHECK_FALSE(render::detail::virtual_shadow_at(uniforms, 0, {0, 0, 60}, {0, 0, 0}).has_value());

    render::Scene3D nudged = scene;
    nudged.camera = render::look_at({0.0F, 6.0F, 0.01F}, {0.0F, 0.0F, 0.01F}, {0.0F, 0.0F, -1.0F});
    const render::detail::ShadowPlan still = render::detail::plan_shadows(nudged, 1024);
    CHECK(still.uniforms->directional[0].matrices == shadow.matrices);

    scene.lights.push_back(scene.lights[0]);
    scene.lights[0].shadow_max_distance = 200.0F;
    scene.projection = render::perspective(60.0F, 1.0F, 0.1F, 400.0F);
    const render::detail::ShadowPlan shared = render::detail::plan_shadows(scene, 1024);
    std::size_t first = 0;
    for (const render::detail::ShadowPass& pass : shared.passes) {
        first += pass.light == 0 ? 1U : 0U;
    }
    CHECK(first <= 128);
    CHECK(shared.passes.size() - first == 4);
    CHECK(shared.uniforms->virtual_shadow[0] == 1.0F);

    const render::detail::ShadowPlan cascaded = render::detail::plan_shadows(scene, 1024, false);
    CHECK(cascaded.passes.size() == 8);
    CHECK(cascaded.uniforms->virtual_shadow[0] == 0.0F);
    CHECK(cascaded.uniforms->directional[0].params[3] == 4.0F);
}

TEST_CASE("every device shades with virtual shadow maps as with cascades") {
    Light3D light = shadowed(LightType::Directional);
    light.shadow_mode = render::DirectionalShadowMode::Virtual;
    light.shadow_max_distance = 16.0F;
    const render::Scene3D scene = above(light);
    render::Scene3D unshadowed = scene;
    unshadowed.lights[0].shadow = false;
    render::Scene3D cascaded = scene;
    cascaded.lights[0].shadow_mode = render::DirectionalShadowMode::Parallel4Splits;
    const Image expected = draw_shadow(*render::create_software_device(), scene, {}, 64);
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image with = draw_shadow(*device, scene, {});
        const Image without = draw_shadow(*device, unshadowed, {});
        CHECK(at(with, kShaded) + 30 < at(without, kShaded));
        CHECK(std::abs(at(with, kLit) - at(without, kLit)) <= 1);
        CHECK(std::abs(at(with, kTop) - at(without, kTop)) <= 1);
        CHECK(std::abs(at(with, kShaded) - at(draw_shadow(*device, cascaded, {}), kShaded)) <= 2);

        const Image image = draw_shadow(*device, scene, {}, 64);
        int differing = 0;
        for (std::uint32_t y = 0; y < image.height; ++y) {
            for (std::uint32_t x = 0; x < image.width; ++x) {
                const std::array<int, 4> a = pixel(image, x, y);
                const std::array<int, 4> b = pixel(expected, x, y);
                int most = 0;
                for (std::size_t c = 0; c < 4; ++c) {
                    most = std::max(most, std::abs(a.at(c) - b.at(c)));
                }
                differing += most > 3 ? 1 : 0;
            }
        }
        CHECK(differing <= 40);
    }
}

TEST_CASE("every device draws shadowed meshes into the post-processed world") {
    render::Scene3D plain = above(shadowed(LightType::Directional));
    plain.method = render::RenderMethod::Compatibility;
    render::Scene3D adjusted = plain;
    adjusted.post = {.adjustments = true};
    for (auto& device : slash::test::drawing_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image without = draw_shadow(*device, plain, {});
        const Image with = draw_shadow(*device, adjusted, {});
        for (const auto& where : {kLit, kShaded, kTop}) {
            CHECK(std::abs(at(with, where) - at(without, where)) <= 6);
        }
        CHECK(at(with, kLit) > 40);
    }
}
