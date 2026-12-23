#include "../engine/render/src/subsurface.hpp"
#include "devices.hpp"

#include "slash/core/json.hpp"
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
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace render = slash::render;
namespace detail = render::detail;
namespace json = slash::json;
using render::Image;
using render::Material3D;
using render::RenderDevice;
using render::Vertex3D;
using Float3 = std::array<float, 3>;
using Mat4 = std::array<float, 16>;

namespace {

std::vector<std::unique_ptr<RenderDevice>> forward_devices() {
    std::vector<std::unique_ptr<RenderDevice>> devices;
    devices.push_back(render::create_software_device());
    if (auto gpu = slash::test::gpu_device(); gpu != nullptr) {
        devices.push_back(std::move(gpu));
    }
    return devices;
}

std::array<int, 4> pixel(const Image& image, std::uint32_t x, std::uint32_t y) {
    const std::size_t at = (std::size_t{y} * image.width + x) * 4;
    return {image.pixels.at(at), image.pixels.at(at + 1), image.pixels.at(at + 2),
            image.pixels.at(at + 3)};
}

std::pair<int, int> differing(const Image& a, const Image& b, int by) {
    int count = 0;
    int worst = 0;
    for (std::uint32_t y = 0; y < a.height; ++y) {
        for (std::uint32_t x = 0; x < a.width; ++x) {
            const std::array<int, 4> p = pixel(a, x, y);
            const std::array<int, 4> q = pixel(b, x, y);
            int most = 0;
            for (std::size_t c = 0; c < 4; ++c) {
                most = std::max(most, std::abs(p.at(c) - q.at(c)));
            }
            count += most > by ? 1 : 0;
            worst = std::max(worst, most);
        }
    }
    return {count, worst};
}

std::vector<Vertex3D> sphere(float radius) {
    constexpr int kRings = 16;
    constexpr int kSegments = 24;
    const auto corner = [&](int ring, int segment) {
        const double theta = std::numbers::pi * ring / kRings;
        const double phi = 2.0 * std::numbers::pi * segment / kSegments;
        const Float3 n{static_cast<float>(std::sin(theta) * std::cos(phi)),
                       static_cast<float>(std::cos(theta)),
                       static_cast<float>(std::sin(theta) * std::sin(phi))};
        return Vertex3D{
            .position = {n[0] * radius, n[1] * radius, n[2] * radius},
            .normal = n,
            .tangent = {static_cast<float>(-std::sin(phi)), 0.0F, static_cast<float>(std::cos(phi)),
                        1.0F},
            .uv = {static_cast<float>(segment) / kSegments, static_cast<float>(ring) / kRings}};
    };
    std::vector<Vertex3D> out;
    for (int ring = 0; ring < kRings; ++ring) {
        for (int segment = 0; segment < kSegments; ++segment) {
            const Vertex3D a = corner(ring, segment);
            const Vertex3D b = corner(ring, segment + 1);
            const Vertex3D c = corner(ring + 1, segment + 1);
            const Vertex3D d = corner(ring + 1, segment);
            out.insert(out.end(), {a, b, c, a, c, d});
        }
    }
    return out;
}

std::vector<Vertex3D> cube() {
    struct Face {
        Float3 n;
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
    for (const Face& f : faces) {
        const auto corner = [&](float s, float t) {
            return Vertex3D{.position = {(f.n[0] * 0.5F) + ((f.u[0] * s) + (f.up[0] * t)) * 0.5F,
                                         (f.n[1] * 0.5F) + ((f.u[1] * s) + (f.up[1] * t)) * 0.5F,
                                         (f.n[2] * 0.5F) + ((f.u[2] * s) + (f.up[2] * t)) * 0.5F},
                            .normal = f.n,
                            .tangent = {f.u[0], f.u[1], f.u[2], 1.0F},
                            .uv = {(s + 1.0F) * 0.5F, (1.0F - t) * 0.5F}};
        };
        const Vertex3D a = corner(-1, 1);
        const Vertex3D b = corner(1, 1);
        const Vertex3D c = corner(1, -1);
        const Vertex3D d = corner(-1, -1);
        out.insert(out.end(), {a, b, c, a, c, d});
    }
    return out;
}

detail::SubsurfaceUniforms uniforms(std::uint32_t width, std::uint32_t height, bool down,
                                    float scale, std::uint32_t samples = 6) {
    detail::SubsurfaceUniforms out;
    out.size = {width, height, down ? 1U : 0U, 1U};
    out.params = {0.0F, scale, 0.0F, static_cast<float>(samples)};
    out.projection = {1.0F, 0.0F, 0.0F, 1.0F};
    return out;
}

std::vector<float> row(std::size_t width, const std::array<float, 4>& color) {
    std::vector<float> out;
    for (std::size_t i = 0; i < width; ++i) {
        out.insert(out.end(), color.begin(), color.end());
    }
    return out;
}

struct Ball {
    render::RenderMethod method = render::RenderMethod::ForwardPlus;
    render::SubsurfaceQuality quality = render::SubsurfaceQuality::Medium;
    float subsurface = 1.0F;
    bool skin = false;
    std::uint32_t size = 48;
};

Image draw_ball(RenderDevice& device, const Ball& ball) {
    auto target =
        device.create_texture({.width = ball.size, .height = ball.size, .render_target = true});
    REQUIRE(target.ok());
    auto mesh = device.create_mesh(sphere(0.8F), {});
    REQUIRE(mesh.ok());
    auto box = device.create_mesh(cube(), {});
    REQUIRE(box.ok());
    render::Scene3D scene;
    scene.method = ball.method;
    scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(50.0F, 1.0F, 0.1F, 20.0F);
    scene.ambient = {0.05F, 0.05F, 0.05F};
    scene.lights = {{.type = render::LightType::Directional,
                     .color = {1.0F, 0.95F, 0.9F},
                     .direction = {-1.0F, 0.0F, 0.0F}}};
    scene.subsurface = {.quality = ball.quality, .scale = 0.2F, .depth_scale = 0.0F};
    REQUIRE(
        device.begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene}).ok());
    constexpr Mat4 kBehind{2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0.2F, 0, 0, 0, -2, 1};
    REQUIRE(device.draw_mesh(box.value(), kBehind, {.albedo = {0.2F, 0.5F, 0.3F, 1.0F}}).ok());
    constexpr Mat4 kHere{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    REQUIRE(device
                .draw_mesh(mesh.value(), kHere,
                           {.albedo = {0.9F, 0.75F, 0.65F, 1.0F},
                            .roughness = 0.8F,
                            .subsurface = ball.subsurface,
                            .subsurface_skin = ball.skin})
                .ok());
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target.value());
    REQUIRE(image.ok());
    device.destroy_mesh(mesh.value());
    device.destroy_mesh(box.value());
    device.destroy_texture(target.value());
    return image.value();
}

std::array<int, 4> through_slab(RenderDevice& device, float thickness, bool transmittance,
                                bool shadow) {
    auto target = device.create_texture({.width = 15, .height = 15, .render_target = true});
    REQUIRE(target.ok());
    auto box = device.create_mesh(cube(), {});
    REQUIRE(box.ok());
    render::Scene3D scene;
    scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(40.0F, 1.0F, 0.1F, 20.0F);
    scene.lights = {{.type = render::LightType::Directional,
                     .direction = {0.0F, 0.0998F, 0.995F},
                     .up = {0.0F, 1.0F, 0.0F},
                     .shadow = shadow,
                     .shadow_normal_bias = 0.0F}};
    scene.shadows = {.directional_size = 2048, .positional_size = 2048};
    REQUIRE(device.begin_frame({.target = target.value(), .clear = {}, .scene = scene}).ok());
    const Mat4 slab{2, 0, 0, 0, 0, 2, 0, 0, 0, 0, thickness, 0, 0, 0, 0, 1};
    const auto drawn = device.draw_mesh(box.value(), slab,
                                        {.albedo = {1.0F, 1.0F, 1.0F, 1.0F},
                                         .subsurface = 1.0F,
                                         .transmittance = transmittance,
                                         .transmittance_color = {1.0F, 1.0F, 1.0F, 1.0F},
                                         .transmittance_depth = 1.0F});
    REQUIRE(drawn.ok());
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target.value());
    REQUIRE(image.ok());
    device.destroy_mesh(box.value());
    device.destroy_texture(target.value());
    return pixel(image.value(), 7, 7);
}

}

TEST_CASE("subsurface scattering settings read project.json's") {
    const render::SubsurfaceSettings defaults;
    CHECK(defaults.quality == render::SubsurfaceQuality::Low);
    CHECK(defaults.scale == 0.05F);
    CHECK(defaults.depth_scale == 0.01F);
    auto parsed = json::parse(R"({"quality": "high", "scale": 0.2, "depth_scale": 0.5})");
    REQUIRE(parsed.ok());
    const render::SubsurfaceSettings read = render::subsurface_settings_from_json(parsed.value());
    CHECK(read.quality == render::SubsurfaceQuality::High);
    CHECK(read.scale == 0.2F);
    CHECK(read.depth_scale == 0.5F);
    auto bad = json::parse(R"({"quality": "ultra", "scale": 3, "depth_scale": "x"})");
    REQUIRE(bad.ok());
    CHECK(render::subsurface_settings_from_json(bad.value()) == defaults);
    CHECK(detail::subsurface_samples(render::SubsurfaceQuality::Low) == 6);
    CHECK(detail::subsurface_samples(render::SubsurfaceQuality::Medium) == 9);
    CHECK(detail::subsurface_samples(render::SubsurfaceQuality::High) == 13);
}

TEST_CASE("only lit, opaque materials in clustered-renderer frames scatter under their surface") {
    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    CHECK(detail::uses_subsurface(scene));
    scene.subsurface.quality = render::SubsurfaceQuality::Disabled;
    CHECK(!detail::uses_subsurface(scene));
    scene.subsurface.quality = render::SubsurfaceQuality::High;
    scene.method = render::RenderMethod::Compatibility;
    CHECK(!detail::uses_subsurface(scene));
    scene.method = render::RenderMethod::ForwardPlus;
    scene.path_trace = render::PathTrace3D{};
    CHECK(!detail::uses_subsurface(scene));

    Material3D material{.subsurface = 0.5F};
    CHECK(detail::draws_subsurface(material));
    material.transparency = render::Transparency::Alpha;
    CHECK(!detail::draws_subsurface(material));
    material.transparency = render::Transparency::AlphaScissor;
    CHECK(detail::draws_subsurface(material));
    material.unshaded = true;
    CHECK(!detail::draws_subsurface(material));
    CHECK(!detail::draws_subsurface({}));
}

TEST_CASE("the subsurface blur spreads light by Jimenez's kernels") {
    constexpr std::uint32_t kWidth = 32;
    const std::vector<float> depth(kWidth, 0.5F);

    const std::vector<float> even = row(kWidth, {0.4F, 0.3F, 0.2F, 0.6F});
    const std::vector<float> across =
        detail::run_subsurface_pass(uniforms(kWidth, 1, false, 0.4F), even, depth, even);
    for (std::size_t i = 0; i < across.size(); ++i) {
        CHECK(across[i] == doctest::Approx(even[i]).epsilon(1e-5));
    }
    const std::vector<float> change =
        detail::run_subsurface_pass(uniforms(1, kWidth, true, 0.4F), even, depth, even);
    for (const float value : change) {
        CHECK(value == doctest::Approx(0.0F).epsilon(1e-5));
    }

    std::vector<float> spot = row(kWidth, {0.0F, 0.0F, 0.0F, 1.0F});
    std::ranges::fill(std::span(spot).subspan(16 * 4, 3), 1.0F);
    const std::vector<float> spread =
        detail::run_subsurface_pass(uniforms(kWidth, 1, false, 0.4F), spot, depth, spot);
    CHECK(spread[16 * 4] < 0.9F);
    CHECK(spread[17 * 4] > 0.01F);
    CHECK(spread[15 * 4] > 0.01F);
    CHECK(spread[17 * 4] == doctest::Approx(spread[15 * 4]));
    CHECK(spread[17 * 4 + 3] == 1.0F);

    std::vector<float> skin = spot;
    for (std::size_t i = 0; i < kWidth; ++i) {
        skin[(i * 4) + 3] = -1.0F;
    }
    const std::vector<float> skinned =
        detail::run_subsurface_pass(uniforms(kWidth, 1, false, 0.4F), skin, depth, skin);
    CHECK(skinned[17 * 4] > skinned[(17 * 4) + 2] * 1.2F);
    CHECK(skinned[16 * 4] < skinned[(16 * 4) + 2]);

    std::vector<float> walled = spot;
    walled[(18 * 4) + 3] = 0.0F;
    walled[(18 * 4)] = 5.0F;
    const std::vector<float> stopped =
        detail::run_subsurface_pass(uniforms(kWidth, 1, false, 0.4F), walled, depth, walled);
    CHECK(stopped[18 * 4] == 5.0F);
    const std::vector<float> nothing =
        detail::run_subsurface_pass(uniforms(1, kWidth, true, 0.4F), walled, depth, walled);
    CHECK(nothing[18 * 4] == 0.0F);

    const std::vector<float> wide =
        detail::run_subsurface_pass(uniforms(kWidth, 1, false, 0.4F, 13), spot, depth, spot);
    CHECK(wide[(16 + 11) * 4] > 0.0F);
    CHECK(spread[(16 + 11) * 4] == 0.0F);
}

TEST_CASE("every clustered-renderer device scatters light under a material's surface") {
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image plain = draw_ball(*device, {.subsurface = 0.0F});
        const Image scattered = draw_ball(*device, {});
        const auto [count, worst] = differing(plain, scattered, 2);
        CAPTURE(worst);
        CHECK(count > 10);
        const std::array<int, 4> before = pixel(plain, 22, 24);
        const std::array<int, 4> after = pixel(scattered, 22, 24);
        CAPTURE(before);
        CAPTURE(after);
        CHECK(after[0] > before[0]);
        CHECK(pixel(scattered, 2, 2) == pixel(plain, 2, 2));
        const std::array<int, 4> skin = pixel(draw_ball(*device, {.skin = true}), 22, 24);
        CAPTURE(skin);
        CHECK(std::abs(skin[0] - after[0]) <= 1);
        CHECK(skin[2] - before[2] < after[2] - before[2]);
        CHECK(differing(draw_ball(*device, {.quality = render::SubsurfaceQuality::Disabled}), plain,
                        0)
                  .first == 0);
        CHECK(differing(draw_ball(*device, {.method = render::RenderMethod::Compatibility}),
                        draw_ball(*device, {.method = render::RenderMethod::Compatibility,
                                            .subsurface = 0.0F}),
                        0)
                  .first == 0);
    }
}

TEST_CASE("light passes through thin meshes by their transmittance, measured in shadow maps") {
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const std::array<int, 4> thin = through_slab(*device, 0.1F, true, true);
        const std::array<int, 4> thick = through_slab(*device, 1.0F, true, true);
        const std::array<int, 4> off = through_slab(*device, 0.1F, false, true);
        const std::array<int, 4> unshadowed = through_slab(*device, 0.1F, true, false);
        CAPTURE(thin);
        CAPTURE(thick);
        CHECK(thin[0] > 150);
        CHECK(thin[0] < 225);
        CHECK(thick[0] < 10);
        CHECK(off[0] == 0);
        CHECK(unshadowed[0] < 2);
    }
}

TEST_CASE("GPUs scatter light under a surface as the software device does") {
    const auto software = render::create_software_device();
    const Image expected = draw_ball(*software, {.quality = render::SubsurfaceQuality::High});
    const Image skin = draw_ball(*software, {.skin = true});
    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        if (device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        const auto [count, worst] = differing(
            draw_ball(*device, {.quality = render::SubsurfaceQuality::High}), expected, 2);
        CAPTURE(worst);
        CHECK(count <= 20);
        const auto [skin_count, skin_worst] =
            differing(draw_ball(*device, {.skin = true}), skin, 2);
        CAPTURE(skin_worst);
        CHECK(skin_count <= 20);
    }
}

TEST_CASE("the GPU device scatters light as a frame graph whose textures the pool keeps") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        return;
    }
    CAPTURE(render::backend_name(gpu->backend()));
    draw_ball(*gpu, {.quality = render::SubsurfaceQuality::High});
    const render::Stats stats = gpu->stats();
    CHECK(stats.graph_passes == 4);
    CHECK(stats.graph_culled == 0);
    CHECK(stats.transient_bytes > 0);
    draw_ball(*gpu, {.quality = render::SubsurfaceQuality::High});
    CHECK(gpu->stats().transient_allocated_bytes == stats.transient_allocated_bytes);
}

namespace {

float reversed_depth(const Mat4& m, float view_z) {
    const float clip_z = (m[10] * view_z) + m[14];
    const float clip_w = (m[11] * view_z) + m[15];
    return clip_z / clip_w;
}

Image draw_overlap(RenderDevice& device, bool sss) {
    constexpr std::uint32_t kSize = 48;
    auto target = device.create_texture({.width = kSize, .height = kSize, .render_target = true});
    REQUIRE(target.ok());
    auto box = device.create_mesh(cube(), {});
    REQUIRE(box.ok());
    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.camera = render::look_at({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::perspective(50.0F, 1.0F, 0.1F, 20.0F);
    scene.ambient = {0.05F, 0.05F, 0.05F};
    scene.lights = {{.type = render::LightType::Directional,
                     .color = {1.0F, 1.0F, 1.0F},
                     .energy = 2.0F,
                     .direction = {0.0F, 0.0F, -1.0F}}};
    scene.subsurface = {.quality = sss ? render::SubsurfaceQuality::High
                                       : render::SubsurfaceQuality::Disabled,
                        .scale = 0.25F,
                        .depth_scale = 0.0F};
    REQUIRE(
        device.begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene}).ok());
    constexpr Mat4 kBack{6, 0, 0, 0, 0, 6, 0, 0, 0, 0, 0.2F, 0, 0, 0, -2.0F, 1};
    REQUIRE(device
                .draw_mesh(
                    box.value(), kBack,
                    {.albedo = {0.03F, 0.03F, 0.03F, 1.0F}, .roughness = 0.9F, .subsurface = 1.0F})
                .ok());
    constexpr Mat4 kFront{2, 0, 0, 0, 0, 4, 0, 0, 0, 0, 0.2F, 0, -1.0F, 0, 1.0F, 1};
    REQUIRE(
        device
            .draw_mesh(box.value(), kFront,
                       {.albedo = {1.0F, 0.9F, 0.8F, 1.0F}, .roughness = 0.9F, .subsurface = 1.0F})
            .ok());
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target.value());
    REQUIRE(image.ok());
    device.destroy_mesh(box.value());
    device.destroy_texture(target.value());
    return image.value();
}

}

TEST_CASE("the subsurface blur rejects samples across depth discontinuities") {
    constexpr std::uint32_t kWidth = 32;
    const Mat4 persp = render::perspective(50.0F, 1.0F, 0.1F, 20.0F);
    const Mat4 ortho = render::orthogonal(4.0F, 1.0F, 0.1F, 20.0F);

    const auto make_uni_scaled = [](const Mat4& m, std::uint32_t w, std::uint32_t h, bool down,
                                    float scale, float depth_scale = 0.0F) {
        detail::SubsurfaceUniforms out;
        out.size = {w, h, down ? 1U : 0U, m[11] == 0.0F ? 1U : 0U};
        const float x = m[0] - m[8] + m[12];
        const float denom = m[3] - m[11] + m[15];
        const float unit_size = denom != 0.0F ? x / denom : 0.0F;
        out.params = {unit_size, scale, depth_scale, 13.0F};
        out.projection = {m[10], m[11], m[14], m[15]};
        return out;
    };
    const auto make_uni = [&](const Mat4& m, std::uint32_t w, std::uint32_t h, bool down) {
        return make_uni_scaled(m, w, h, down, 0.25F, 0.0F);
    };

    std::vector<float> source(std::size_t{kWidth} * 4, 0.0F);
    std::vector<float> depth(kWidth, 0.0F);
    for (std::uint32_t x = 0; x < kWidth; ++x) {
        const bool fore = x < 16;
        const float value = fore ? 10.0F : 0.0F;
        source[x * 4] = value;
        source[x * 4 + 1] = value;
        source[x * 4 + 2] = value;
        source[x * 4 + 3] = 1.0F;
        depth[x] = reversed_depth(persp, fore ? -2.0F : -10.0F);
    }

    const std::vector<float> across =
        detail::run_subsurface_pass(make_uni(persp, kWidth, 1, false), source, depth, source);
    CHECK(across[14 * 4] == doctest::Approx(10.0F).epsilon(1e-4));
    CHECK(across[15 * 4] == doctest::Approx(10.0F).epsilon(1e-4));
    CHECK(across[16 * 4] == doctest::Approx(0.0F).epsilon(1e-4));
    CHECK(across[17 * 4] == doctest::Approx(0.0F).epsilon(1e-4));

    const std::vector<float> down =
        detail::run_subsurface_pass(make_uni(persp, 1, kWidth, true), source, depth, source);
    CHECK(down[15 * 4] == doctest::Approx(0.0F).epsilon(1e-4));
    CHECK(down[16 * 4] == doctest::Approx(0.0F).epsilon(1e-4));

    std::vector<float> ortho_depth(kWidth, 0.0F);
    for (std::uint32_t x = 0; x < kWidth; ++x) {
        ortho_depth[x] = reversed_depth(ortho, x < 16 ? -2.0F : -10.0F);
    }
    const std::vector<float> ortho_out =
        detail::run_subsurface_pass(make_uni(ortho, kWidth, 1, false), source, ortho_depth, source);
    CHECK(ortho_out[15 * 4] == doctest::Approx(10.0F).epsilon(1e-4));
    CHECK(ortho_out[16 * 4] == doctest::Approx(0.0F).epsilon(1e-4));

    std::vector<float> slope_src = row(kWidth, {0.0F, 0.0F, 0.0F, 1.0F});
    std::ranges::fill(std::span(slope_src).subspan(16 * 4, 3), 1.0F);
    std::vector<float> slope_depth(kWidth, 0.0F);
    for (std::uint32_t x = 0; x < kWidth; ++x) {
        slope_depth[x] = reversed_depth(persp, -2.0F - (static_cast<float>(x) * 0.02F));
    }
    const std::vector<float> sloped = detail::run_subsurface_pass(
        make_uni(persp, kWidth, 1, false), slope_src, slope_depth, slope_src);
    CHECK(sloped[15 * 4] > 0.01F);
    CHECK(sloped[17 * 4] > 0.01F);

    detail::SubsurfaceUniforms inf_uni = make_uni(persp, kWidth, 1, false);
    inf_uni.projection[0] = 0.0F;
    std::vector<float> edge_depth(kWidth, 0.0F);
    edge_depth[0] = 1.0F;
    const std::vector<float> edge_out =
        detail::run_subsurface_pass(inf_uni, source, edge_depth, source);
    for (const float v : edge_out) {
        CHECK(std::isfinite(v));
    }
    const std::vector<float> ortho_edge =
        detail::run_subsurface_pass(make_uni(ortho, kWidth, 1, false), source, edge_depth, source);
    for (const float v : ortho_edge) {
        CHECK(std::isfinite(v));
    }

    const auto check_inactive_axis = [&](bool transpose) {
        const std::uint32_t w = transpose ? 11U : 32U;
        const std::uint32_t h = transpose ? 32U : 11U;
        std::vector<float> img(std::size_t{w} * h * 4U, 0.0F);
        std::vector<float> d(std::size_t{w} * h, reversed_depth(persp, -10.0F));
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::size_t idx = (std::size_t{y} * w) + x;
                img[(idx * 4U) + 3U] = 1.0F;
                const bool on_bright_row = transpose ? (x == 6U && y < 16U) : (y == 6U && x < 16U);
                if (on_bright_row) {
                    img[(idx * 4U)] = 10.0F;
                    img[(idx * 4U) + 1U] = 10.0F;
                    img[(idx * 4U) + 2U] = 10.0F;
                    d[idx] = reversed_depth(persp, -2.0F);
                }
            }
        }
        const std::vector<float> out =
            detail::run_subsurface_pass(make_uni(persp, w, h, transpose), img, d, img);
        const std::size_t edge_dark = transpose ? ((16U * w) + 6U) : ((6U * w) + 16U);
        const std::size_t adj_dark = transpose ? ((16U * w) + 5U) : ((5U * w) + 16U);
        const std::size_t edge_bright = transpose ? ((15U * w) + 6U) : ((6U * w) + 15U);
        CHECK(out[edge_dark * 4U] == doctest::Approx(0.0F).epsilon(1e-5));
        CHECK(out[adj_dark * 4U] == doctest::Approx(0.0F).epsilon(1e-5));
        if (!transpose) {
            CHECK(out[edge_bright * 4U] == doctest::Approx(10.0F).epsilon(1e-4));
        }
    };
    check_inactive_axis(false);
    check_inactive_axis(true);

    {
        const float tiny_scale = 0.00005F / static_cast<float>(kWidth);
        for (const float far_z : {-2.0F, -10.0F}) {
            std::vector<float> hdr_src(std::size_t{kWidth} * 4U, 0.0F);
            std::vector<float> hdr_depth(kWidth, reversed_depth(persp, -2.0F));
            for (std::uint32_t x = 0; x < kWidth; ++x) {
                hdr_src[(x * 4U) + 3U] = 1.0F;
                if (x == 15U) {
                    hdr_src[(x * 4U)] = 65504.0F;
                    hdr_depth[x] = reversed_depth(persp, far_z);
                }
            }
            const std::vector<float> hdr_out = detail::run_subsurface_pass(
                make_uni_scaled(persp, kWidth, 1, false, tiny_scale), hdr_src, hdr_depth, hdr_src);
            CHECK(hdr_out[16U * 4U] == 0.0F);
            CHECK(hdr_out[14U * 4U] == 0.0F);
        }
    }

    const auto check_symmetric_step = [&](const Mat4& proj, float z_near, float z_far, float scale,
                                          float strength, float depth_scale) {
        for (const bool flip : {false, true}) {
            std::vector<float> s(std::size_t{kWidth} * 4U, 0.0F);
            std::vector<float> d(kWidth, 0.0F);
            for (std::uint32_t x = 0; x < kWidth; ++x) {
                const bool left = x < 16U;
                const bool bright = flip ? !left : left;
                const float z = left ? z_near : z_far;
                if (bright) {
                    s[x * 4U] = 10.0F;
                    s[(x * 4U) + 1U] = 10.0F;
                    s[(x * 4U) + 2U] = 10.0F;
                }
                s[(x * 4U) + 3U] = strength;
                d[x] = reversed_depth(proj, z);
            }
            const std::vector<float> out = detail::run_subsurface_pass(
                make_uni_scaled(proj, kWidth, 1, false, scale, depth_scale), s, d, s);
            CAPTURE(z_near);
            CAPTURE(z_far);
            CAPTURE(scale);
            CAPTURE(strength);
            CAPTURE(flip);
            if (!flip) {
                CHECK(out[15U * 4U] == doctest::Approx(10.0F).epsilon(1e-4));
                CHECK(out[16U * 4U] == doctest::Approx(0.0F).epsilon(1e-4));
            } else {
                CHECK(out[15U * 4U] == doctest::Approx(0.0F).epsilon(1e-4));
                CHECK(out[16U * 4U] == doctest::Approx(10.0F).epsilon(1e-4));
            }
        }
    };

    for (const float scale : {0.05F, 0.25F, 0.8F}) {
        for (const float strength : {0.5F, 1.0F}) {
            check_symmetric_step(persp, -2.0F, -2.32F, scale, strength, 0.0F);
            check_symmetric_step(persp, -2.0F, -2.2F, scale, strength, 0.0F);
        }
    }

    const Mat4 wide_persp = render::perspective(50.0F, 1.0F, 0.001F, 4000.0F);
    check_symmetric_step(wide_persp, -1500.0F, -3000.0F, 0.25F, 1.0F, 0.5F);
    {
        std::vector<float> s = row(kWidth, {0.0F, 0.0F, 0.0F, 1.0F});
        std::ranges::fill(std::span(s).subspan(16U * 4U, 3U), 1.0F);
        const std::vector<float> d(kWidth, reversed_depth(wide_persp, -1500.0F));
        const std::vector<float> out = detail::run_subsurface_pass(
            make_uni_scaled(wide_persp, kWidth, 1, false, 0.25F, 0.5F), s, d, s);
        CHECK(out[15U * 4U] > 0.01F);
        CHECK(out[17U * 4U] > 0.01F);
    }

    const Mat4 wide_ortho = render::orthogonal(2000000.0F, 1.0F, -1000000.0F, 1000000.0F);
    check_symmetric_step(wide_ortho, -2.0F, -10.0F, 0.25F, 1.0F, 0.5F);
    {
        std::vector<float> s = row(kWidth, {0.0F, 0.0F, 0.0F, 1.0F});
        std::ranges::fill(std::span(s).subspan(16U * 4U, 3U), 1.0F);
        const std::vector<float> d(kWidth, reversed_depth(wide_ortho, -2.0F));
        const std::vector<float> out = detail::run_subsurface_pass(
            make_uni_scaled(wide_ortho, kWidth, 1, false, 0.25F, 0.5F), s, d, s);
        CHECK(out[15U * 4U] > 0.01F);
        CHECK(out[17U * 4U] > 0.01F);
    }

    {
        std::vector<float> s(std::size_t{kWidth} * 4U, 0.0F);
        std::vector<float> d(kWidth, 0.0F);
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            if (x < 16U) {
                s[x * 4U] = 10.0F;
                d[x] = reversed_depth(persp, -2.0F);
            }
            s[(x * 4U) + 3U] = 1.0F;
        }
        const std::vector<float> out =
            detail::run_subsurface_pass(make_uni(persp, kWidth, 1, false), s, d, s);
        CHECK(out[16U * 4U] == doctest::Approx(0.0F).epsilon(1e-4));
    }

    {
        constexpr std::uint32_t kStripW = 4U;
        constexpr std::uint32_t kStripH = 4096U;
        const Mat4 extreme = render::perspective(1.0F, 1.0F / 16.0F, 0.001F, 4000.0F);
        const float plane_d = reversed_depth(extreme, -0.002F);
        const std::size_t v_count = std::size_t{kStripW} * kStripH;
        std::vector<float> v_src(v_count * 4U, 0.0F);
        std::vector<float> v_depth(v_count, plane_d);
        for (std::uint32_t y = 0; y < kStripH; ++y) {
            for (std::uint32_t x = 0; x < kStripW; ++x) {
                const std::size_t idx = (std::size_t{y} * kStripW) + x;
                v_src[(idx * 4U) + 3U] = 1.0F;
                if (y == 0U) {
                    v_src[idx * 4U] = 10.0F;
                } else if (y + 1U == kStripH) {
                    v_src[(idx * 4U) + 2U] = 10.0F;
                }
            }
        }
        const detail::SubsurfaceUniforms v_uni =
            make_uni_scaled(extreme, kStripW, kStripH, true, 1.0F, 1.0F);
        const std::vector<float> v_out = detail::run_subsurface_pass(v_uni, v_src, v_depth, v_src);
        const std::size_t mid_v = (std::size_t{kStripH / 2U} * kStripW) + 1U;
        CHECK(std::isfinite(v_out[mid_v * 4U]));
        CHECK(std::isfinite(v_out[(mid_v * 4U) + 2U]));
        CHECK(v_out[mid_v * 4U] > 0.1F);
        CHECK(v_out[(mid_v * 4U) + 2U] > 0.1F);
        CHECK(v_out[mid_v * 4U] == doctest::Approx(v_out[(mid_v * 4U) + 2U]).epsilon(1e-4));

        std::vector<float> h_src(v_count * 4U, 0.0F);
        for (std::uint32_t y = 0; y < kStripW; ++y) {
            for (std::uint32_t x = 0; x < kStripH; ++x) {
                const std::size_t idx = (std::size_t{y} * kStripH) + x;
                h_src[(idx * 4U) + 3U] = 1.0F;
                if (x == 0U) {
                    h_src[idx * 4U] = 10.0F;
                } else if (x + 1U == kStripH) {
                    h_src[(idx * 4U) + 2U] = 10.0F;
                }
            }
        }
        const detail::SubsurfaceUniforms h_uni =
            make_uni_scaled(extreme, kStripH, kStripW, false, 1.0F, 1.0F);
        const std::vector<float> h_out = detail::run_subsurface_pass(h_uni, h_src, v_depth, h_src);
        const std::size_t mid_h = std::size_t{kStripH} + (kStripH / 2U);
        CHECK(std::isfinite(h_out[mid_h * 4U]));
        CHECK(std::isfinite(h_out[(mid_h * 4U) + 2U]));
        CHECK(h_out[mid_h * 4U] > 0.1F);
        CHECK(h_out[(mid_h * 4U) + 2U] > 0.1F);
        CHECK(h_out[mid_h * 4U] == doctest::Approx(h_out[(mid_h * 4U) + 2U]).epsilon(1e-4));
    }
}

TEST_CASE("overlapping subsurface meshes do not bleed across silhouettes") {
    const auto software = render::create_software_device();
    const Image sw_off = draw_overlap(*software, false);
    const Image sw_on = draw_overlap(*software, true);
    const auto check_edge = [](const Image& off, const Image& on) {
        std::uint32_t edge_x = 0;
        for (std::uint32_t x = 0; x + 2 < off.width; ++x) {
            if (pixel(off, x, 24)[0] > 100 && pixel(off, x + 1, 24)[0] < 60) {
                edge_x = x + 1;
                break;
            }
        }
        REQUIRE(edge_x > 0);
        for (std::uint32_t dx = 0; dx < 3; ++dx) {
            const auto before = pixel(off, edge_x + dx, 24);
            const auto after = pixel(on, edge_x + dx, 24);
            CAPTURE(edge_x + dx);
            CAPTURE(before);
            CAPTURE(after);
            for (std::size_t c = 0; c < 3; ++c) {
                CHECK(std::abs(after.at(c) - before.at(c)) <= 2);
            }
        }
    };
    check_edge(sw_off, sw_on);

    for (auto& device : slash::test::hardware_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        if (device->backend() == render::Backend::OpenGl ||
            device->backend() == render::Backend::OpenGlEs) {
            continue;
        }
        const Image gpu_off = draw_overlap(*device, false);
        const Image gpu_on = draw_overlap(*device, true);
        check_edge(gpu_off, gpu_on);
        const auto [count, worst] = differing(gpu_on, sw_on, 2);
        CAPTURE(worst);
        CHECK(count <= 20);
    }
}

namespace {

Image draw_flat_pattern(RenderDevice& device, render::SubsurfaceQuality quality, bool skin) {
    constexpr std::uint32_t kSize = 64;
    std::vector<std::uint8_t> texels(std::size_t{kSize} * kSize * 4U, 0);
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const std::size_t at = ((std::size_t{y} * kSize) + x) * 4U;
            const bool v_stripe = (x >= 10U && x <= 13U) || (x >= 50U && x <= 53U);
            const bool h_stripe = (y >= 10U && y <= 13U) || (y >= 50U && y <= 53U);
            const bool mid_cross = (x >= 30U && x <= 33U) || (y >= 30U && y <= 33U);
            const auto r = static_cast<std::uint8_t>(
                v_stripe ? 255 : (mid_cross ? 220 : (16 + ((x * 2) % 48))));
            const auto g = static_cast<std::uint8_t>(
                h_stripe ? 255 : (mid_cross ? 180 : (16 + ((y * 2) % 48))));
            const auto b =
                static_cast<std::uint8_t>((v_stripe && h_stripe) ? 255 : (h_stripe ? 200 : 24));
            texels[at] = r;
            texels[at + 1U] = g;
            texels[at + 2U] = b;
            texels[at + 3U] = 255;
        }
    }
    auto albedo = device.create_texture(
        {.width = kSize, .height = kSize, .filter = render::Filter::Nearest}, texels);
    REQUIRE(albedo.ok());
    auto target = device.create_texture({.width = kSize, .height = kSize, .render_target = true});
    REQUIRE(target.ok());
    auto plane = device.create_mesh(cube(), {});
    REQUIRE(plane.ok());

    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.camera = render::look_at({0.0F, 0.0F, 2.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
    scene.projection = render::orthogonal(2.0F, 1.0F, 0.1F, 10.0F);
    scene.ambient = {0.05F, 0.05F, 0.05F};
    scene.lights = {{.type = render::LightType::Directional,
                     .color = {1.0F, 1.0F, 1.0F},
                     .energy = 1.5F,
                     .direction = {0.0F, 0.0F, -1.0F}}};
    scene.subsurface = {.quality = quality, .scale = 0.45F, .depth_scale = 0.0F};
    REQUIRE(
        device.begin_frame({.target = target.value(), .clear = {0, 0, 0, 1}, .scene = scene}).ok());
    constexpr Mat4 kWall{4, 0, 0, 0, 0, 4, 0, 0, 0, 0, 0.2F, 0, 0, 0, 0, 1};
    Material3D mat;
    mat.albedo_texture = {.texture = albedo.value()};
    mat.roughness = 0.9F;
    mat.subsurface = 1.0F;
    mat.subsurface_skin = skin;
    REQUIRE(device.draw_mesh(plane.value(), kWall, mat).ok());
    REQUIRE(device.end_frame().ok());
    auto image = device.read_texture(target.value());
    REQUIRE(image.ok());
    device.destroy_mesh(plane.value());
    device.destroy_texture(target.value());
    device.destroy_texture(albedo.value());
    return image.value();
}

}

TEST_CASE("medium and high subsurface outer taps match software on both axes and signs") {
    constexpr std::uint32_t kSize = 64;
    const std::vector<float> flat_depth(std::size_t{kSize} * kSize, 0.5F);
    for (const bool vertical : {false, true}) {
        for (const float strength : {1.0F, -1.0F}) {
            std::vector<float> pattern(std::size_t{kSize} * kSize * 4U, 0.0F);
            for (std::uint32_t y = 0; y < kSize; ++y) {
                for (std::uint32_t x = 0; x < kSize; ++x) {
                    const std::size_t at = ((std::size_t{y} * kSize) + x) * 4U;
                    const std::uint32_t axis = vertical ? y : x;
                    if (axis == 12U || axis == 51U) {
                        pattern[at] = 10.0F;
                        pattern[at + 1U] = 6.0F;
                        pattern[at + 2U] = 4.0F;
                    }
                    pattern[at + 3U] = strength;
                }
            }
            const auto low = detail::run_subsurface_pass(uniforms(kSize, kSize, vertical, 0.45F, 6),
                                                         pattern, flat_depth, pattern);
            const auto med = detail::run_subsurface_pass(uniforms(kSize, kSize, vertical, 0.45F, 9),
                                                         pattern, flat_depth, pattern);
            const auto high = detail::run_subsurface_pass(
                uniforms(kSize, kSize, vertical, 0.45F, 13), pattern, flat_depth, pattern);
            const std::size_t probe = ((std::size_t{32} * kSize) + 32U) * 4U;
            CAPTURE(vertical);
            CAPTURE(strength);
            CHECK(std::isfinite(med[probe]));
            CHECK(std::isfinite(high[probe]));
            CHECK(med[probe] != doctest::Approx(low[probe]).epsilon(1e-4));
            CHECK(high[probe] != doctest::Approx(med[probe]).epsilon(1e-4));
        }
    }

    const auto software = render::create_software_device();
    for (const bool skin : {false, true}) {
        CAPTURE(skin);
        const Image sw_low = draw_flat_pattern(*software, render::SubsurfaceQuality::Low, skin);
        const Image sw_med = draw_flat_pattern(*software, render::SubsurfaceQuality::Medium, skin);
        const Image sw_high = draw_flat_pattern(*software, render::SubsurfaceQuality::High, skin);
        CHECK(differing(sw_med, sw_low, 0).first > 20);
        CHECK(differing(sw_high, sw_med, 0).first > 20);

        for (auto& device : slash::test::hardware_devices()) {
            CAPTURE(render::backend_name(device->backend()));
            if (device->backend() == render::Backend::OpenGl ||
                device->backend() == render::Backend::OpenGlEs) {
                continue;
            }
            const Image gpu_med =
                draw_flat_pattern(*device, render::SubsurfaceQuality::Medium, skin);
            const Image gpu_high =
                draw_flat_pattern(*device, render::SubsurfaceQuality::High, skin);
            const auto [med_count, med_worst] = differing(gpu_med, sw_med, 2);
            CAPTURE(med_worst);
            CHECK(med_count <= 20);
            const auto [high_count, high_worst] = differing(gpu_high, sw_high, 2);
            CAPTURE(high_worst);
            CHECK(high_count <= 20);
        }
    }
}
