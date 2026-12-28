#ifdef SLASH_RENDER_TEST_HOOKS
#include "../engine/render/src/gpu_device.hpp"
#endif
#include "../engine/render/src/fsr2.hpp"
#include "../engine/render/src/taa.hpp"
#include "upscale_square.hpp"

#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace render = slash::render;
namespace detail = render::detail;
using render::Image;
using namespace slash::test::upscale;

TEST_CASE("FSR 2 draws at its render size with its jitter phases") {
    render::Scene3D scene;
    scene.fsr2 = render::Fsr2Scaling{.scale = 0.77F, .sharpness = 0.2F};
    CHECK(detail::fsr2_render_size(scene, 1920, 1080) == std::array<std::uint32_t, 2>{1478, 831});
    scene.fsr2->scale = 0.0001F;
    CHECK(detail::fsr2_render_size(scene, 100, 100) == std::array<std::uint32_t, 2>{1, 1});
    CHECK(detail::fsr2_phase_count(1920, 1920) == 8);
    CHECK(detail::fsr2_phase_count(960, 1920) == 32);
    CHECK(detail::fsr2_phase_count(1478, 1920) == 13);
    for (std::uint64_t frame = 0; frame < 40; ++frame) {
        const std::array<float, 2> jitter = detail::camera_jitter(frame, 32, 16, 8);
        CHECK(std::abs(jitter[0]) <= 1.0F / 16.0F);
        CHECK(std::abs(jitter[1]) <= 1.0F / 8.0F);
        CHECK(jitter == detail::camera_jitter(frame + 32, 32, 16, 8));
    }
    CHECK(detail::camera_jitter(1, 32, 16, 8)[0] == 0.0F);
    CHECK(detail::fsr2_luma_mip_size(1478, 831) == std::array<std::uint32_t, 2>{46, 25});
    CHECK(detail::fsr2_luma_mip_size(16, 16) == std::array<std::uint32_t, 2>{1, 1});

    scene.fsr2->scale = 0.5F;
    scene.use_taa = true;
    CHECK(detail::uses_fsr2(scene));
    CHECK_FALSE(detail::uses_taa(scene));
    CHECK(detail::uses_motion_vectors(scene, render::TextureId::None));
    scene.fsr2->scale = 1.0F;
    CHECK_FALSE(detail::uses_fsr2(scene));
    CHECK(detail::uses_taa(scene));
    scene.fsr2->scale = 0.5F;
    scene.method = render::RenderMethod::Compatibility;
    CHECK_FALSE(detail::uses_fsr2(scene));
    scene.method = render::RenderMethod::ForwardPlus;
    scene.capture = render::ProbeCapture{};
    CHECK_FALSE(detail::uses_fsr2(scene));
}

TEST_CASE("FSR 2's uniforms follow AMD's dispatch from the settings") {
    const std::array<float, 16> projection = render::perspective(60.0F, 2.0F, 0.1F, 100.0F);
    const detail::Fsr2Uniforms uniforms =
        detail::fsr2_uniforms({.render_width = 64,
                               .render_height = 32,
                               .display_width = 128,
                               .display_height = 64,
                               .jitter = {0.5F / 64.0F, -0.25F / 32.0F},
                               .projection = projection,
                               .sharpness = 0.2F,
                               .frame_index = 3,
                               .phases = 32.0F});
    CHECK(uniforms.sizes == std::array<std::int32_t, 4>{64, 32, 128, 64});
    CHECK(uniforms.jitter_scale[0] == doctest::Approx(0.25F));
    CHECK(uniforms.jitter_scale[1] == doctest::Approx(0.125F));
    CHECK(uniforms.jitter_scale[2] == 0.5F);
    CHECK(uniforms.jitter_scale[3] == 0.5F);
    const auto distance = [&](float depth) {
        return uniforms.view_depth[1] / (depth - uniforms.view_depth[0]);
    };
    CHECK(distance(1.0F) == doctest::Approx(0.1F));
    CHECK(distance(0.0F) == doctest::Approx(100.0F));
    CHECK(uniforms.view_depth[2] == doctest::Approx(1.0F / projection[0]));
    CHECK(uniforms.view_depth[3] == doctest::Approx(1.0F / projection[5]));
    CHECK(uniforms.options[3] == 0);
    CHECK(uniforms.frame[1] == 32.0F);
    CHECK(uniforms.frame[2] == 3.0F);
    CHECK(uniforms.frame[3] == doctest::Approx(std::exp2(-0.2F)));
    CHECK(uniforms.options[2] == 0);
    CHECK(detail::fsr2_uniforms({.render_width = 64,
                                 .render_height = 32,
                                 .display_width = 128,
                                 .display_height = 64,
                                 .projection = projection,
                                 .sharpness = 2.0F})
              .options[2] == 1);
    const detail::Fsr2Uniforms ortho =
        detail::fsr2_uniforms({.render_width = 8,
                               .render_height = 8,
                               .display_width = 16,
                               .display_height = 16,
                               .projection = render::orthogonal(3.0F, 1.0F, 0.1F, 20.0F)});
    CHECK(ortho.options[3] == 1);
}

TEST_CASE("FSR 2's jitter phases follow a change of size one a frame, as AMD's") {
    detail::Fsr2Clock clock;
    clock.advance(32);
    CHECK(clock.frames == 0);
    CHECK(clock.phases == 32.0F);
    clock.advance(32);
    CHECK(clock.frames == 1);
    clock.advance(29);
    clock.advance(29);
    CHECK(clock.phases == 30.0F);
    clock.advance(29);
    clock.advance(29);
    CHECK(clock.phases == 29.0F);
    CHECK(clock.frames == 5);
}

TEST_CASE("the clustered renderer's FSR 2 rebuilds a still square's edges at the full size over "
          "its frames") {
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image plain = draw_square(*device, {.fsr2 = std::nullopt, .frames = 32});
        const Image taa = draw_square(*device, {.fsr2 = std::nullopt, .taa = true, .frames = 32});
        const Image first = draw_square(*device, {});
        const Image upscaled = draw_square(*device, {.frames = 32});
        CHECK(red(upscaled, 16, 16) > 250);
        CHECK(red(upscaled, 1, 1) == red(plain, 1, 1));
        CHECK(blended(upscaled) > 20);
        CHECK(differing(upscaled, taa, 40) < differing(first, taa, 40));
        CHECK(differing(upscaled, taa, 60) < 300);
        CHECK(difference(draw_square(*device, {.taa = true, .frames = 6}),
                         draw_square(*device, {.frames = 6})) == 0);
        const auto compatibility = render::RenderMethod::Compatibility;
        CHECK(difference(
                  draw_square(*device, {.method = compatibility, .frames = 3}),
                  draw_square(*device,
                              {.fsr2 = std::nullopt, .method = compatibility, .frames = 3})) == 0);
        CHECK(difference(
                  draw_square(*device, {.fsr2 = render::Fsr2Scaling{.scale = 1.0F}, .frames = 3}),
                  draw_square(*device, {.fsr2 = std::nullopt, .frames = 3})) == 0);
    }
}

TEST_CASE("the clustered renderer's FSR 2 follows moving meshes and a moving camera by their "
          "motion vectors") {
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image still = draw_square(*device, {.frames = 32});
        const Image moved = draw_square(*device, {.frames = 32, .step = 0.07F});
        CHECK(red(moved, 16, 16) > 250);
        CHECK(blended(moved) > 20);
        CHECK(differing(moved, still, 60) < 200);
        const Image panned = draw_square(*device, {.frames = 32, .turn = 0.05F});
        const Image taa_panned =
            draw_square(*device, {.fsr2 = std::nullopt, .taa = true, .frames = 32, .turn = 0.05F});
        CHECK(blended(panned) > 20);
        CHECK(differing(panned, taa_panned, 60) < 300);
        const Image seen = draw_square(*device, {.frames = 32, .perspective = true});
        CHECK(red(seen, 16, 16) > 250);
    }
}

TEST_CASE("FSR 2 works out the sky's motion vectors from the depth") {
    const std::array<float, 16> projection = render::perspective(60.0F, 2.0F, 0.1F, 100.0F);
    const std::array<float, 16> before = render::look_at({0, 0, 0}, {0, 0, -1}, {0, 1, 0});
    const std::array<float, 16> now = render::look_at({0.5F, 0.2F, 0}, {0.3F, 0.2F, -1}, {0, 1, 0});
    const auto multiply = [](const std::array<float, 16>& a, const std::array<float, 16>& b) {
        std::array<float, 16> m{};
        for (std::size_t c = 0; c < 4; ++c) {
            for (std::size_t r = 0; r < 4; ++r) {
                for (std::size_t k = 0; k < 4; ++k) {
                    m.at((c * 4) + r) += a.at((k * 4) + r) * b.at((c * 4) + k);
                }
            }
        }
        return m;
    };
    const auto clip = [](const std::array<float, 16>& m, const std::array<float, 4>& p) {
        std::array<float, 4> out{};
        for (std::size_t r = 0; r < 4; ++r) {
            for (std::size_t k = 0; k < 4; ++k) {
                out.at(r) += m.at((k * 4) + r) * p.at(k);
            }
        }
        return out;
    };
    const std::array<float, 16> view_projection = multiply(projection, now);
    const std::array<float, 16> previous = multiply(projection, before);
    const detail::Fsr2Uniforms uniforms = detail::fsr2_uniforms({.render_width = 64,
                                                                 .render_height = 32,
                                                                 .display_width = 128,
                                                                 .display_height = 64,
                                                                 .projection = projection,
                                                                 .view_projection = view_projection,
                                                                 .previous = previous});
    for (const std::array<float, 4>& point :
         {std::array<float, 4>{0.2F, 0.1F, -2.0F, 1.0F}, std::array<float, 4>{-3, 2, -40, 1},
          std::array<float, 4>{0.6F, 0.2F, -99.9F, 1.0F}}) {
        CAPTURE(point[2]);
        const std::array<float, 4> c = clip(view_projection, point);
        const std::array<float, 2> uv{(c[0] / c[3] * 0.5F) + 0.5F, 0.5F - (c[1] / c[3] * 0.5F)};
        const std::array<float, 2> derived =
            detail::derive_motion_vector(uniforms.reprojection, uv, c[2] / c[3]);
        const std::array<float, 2> expected = detail::motion_vector(c, clip(previous, point));
        CHECK(derived[0] == doctest::Approx(expected[0]).epsilon(1e-3));
        CHECK(derived[1] == doctest::Approx(expected[1]).epsilon(1e-3));
    }
    const detail::Fsr2Uniforms still = detail::fsr2_uniforms({.render_width = 64,
                                                              .render_height = 32,
                                                              .display_width = 128,
                                                              .display_height = 64,
                                                              .projection = projection,
                                                              .view_projection = previous,
                                                              .previous = previous});
    const std::array<float, 2> none =
        detail::derive_motion_vector(still.reprojection, {0.3F, 0.7F}, 0.0F);
    CHECK(std::abs(none[0]) < 1e-6F);
    CHECK(std::abs(none[1]) < 1e-6F);

    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image still_sky =
            draw_square(*device, {.frames = 16, .perspective = true, .sky = true});
        const Image turned =
            draw_square(*device, {.frames = 16, .perspective = true, .yaw = 0.03F, .sky = true});
        CHECK(differing(turned, still_sky, 40) < 400);
    }
}

TEST_CASE("GPUs draw FSR 2 as the software device does") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        MESSAGE("no GPU backend; skipped");
        return;
    }
    const auto software = render::create_software_device();
    const std::vector<Square> squares{
        {},
        {.frames = 2},
        {.frames = 16},
        {.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .sharpness = 2.0F}, .frames = 8},
        {.frames = 12, .step = 0.07F},
        {.frames = 12, .turn = 0.05F},
        {.fsr2 = render::Fsr2Scaling{.scale = 0.77F, .sharpness = 0.0F},
         .frames = 8,
         .perspective = true},
        {.frames = 10, .perspective = true, .yaw = 0.03F, .sky = true},
    };
    for (std::size_t i = 0; i < squares.size(); ++i) {
        CAPTURE(i);
        const Image expected = draw_square(*software, squares[i]);
        const Image drawn = draw_square(*gpu, squares[i]);
        CHECK(differing(drawn, expected, 3) <= drawn.pixels.size() / 50);
        CHECK(difference(drawn, expected) <= 24);
    }
}

namespace {

std::size_t differing_pixels(const Image& a, const Image& b, int tol) {
    REQUIRE(a.pixels.size() == b.pixels.size());
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.pixels.size(); i += 4U) {
        for (std::size_t c = 0; c < 4U; ++c) {
            if (std::abs(int{a.pixels[i + c]} - int{b.pixels[i + c]}) > tol) {
                ++count;
                break;
            }
        }
    }
    return count;
}

render::Mat4 translation_mat(float x, float y, float z) {
    return {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, x, y, z, 1.0F};
}

render::Material3D unshaded_solid(std::array<float, 4> color) {
    render::Material3D mat;
    mat.albedo = color;
    mat.unshaded = true;
    mat.cull = render::CullMode::Disabled;
    return mat;
}

struct DisocclusionStep {
    float occluder_x = 0.0F;
    std::optional<float> previous_x;
    float scale = 0.5F;
};

struct FrameRun {
    Image image;
    render::Stats stats;
    std::uint32_t created_textures = 0;
};

std::vector<FrameRun> run_disocclusion(render::RenderDevice& dev, render::MeshId quad,
                                       render::TextureId target, std::uint32_t width,
                                       std::uint32_t height, const render::Mat4& camera,
                                       render::Color clear, std::array<float, 4> bg_color,
                                       const std::vector<DisocclusionStep>& steps,
                                       bool fsr3 = false) {
    const render::Material3D bg_mat = unshaded_solid(bg_color);
    const render::Material3D occ_mat = unshaded_solid({0.12F, 0.12F, 0.16F, 1.0F});
    const render::Mat4 bg_model = translation_mat(0.0F, 0.0F, -4.0F);
    std::vector<FrameRun> out;
    out.reserve(steps.size());
#ifdef SLASH_RENDER_TEST_HOOKS
    render::detail::GpuGraphProbe probe;
#endif
    for (const DisocclusionStep& step : steps) {
#ifdef SLASH_RENDER_TEST_HOOKS
        const auto creations = probe.texture_creations;
#endif
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera = camera;
        scene.projection = render::orthogonal(
            1.5F, static_cast<float>(width) / static_cast<float>(height), 0.1F, 10.0F);
        scene.fsr2 = render::Fsr2Scaling{.scale = step.scale, .sharpness = 0.2F, .fsr3 = fsr3};
        scene.lights.push_back(render::Light3D{.type = render::LightType::Directional,
                                               .color = {1.0F, 1.0F, 1.0F},
                                               .energy = 1.0F,
                                               .direction = {0.0F, 0.0F, -1.0F}});
        REQUIRE(dev.begin_frame({.target = target, .clear = clear, .scene = scene}).ok());
        REQUIRE(
            dev.draw_mesh(quad, bg_model, bg_mat, 1U, render::ShadowCasting::Off, bg_model).ok());
        const render::Mat4 occ_model = translation_mat(step.occluder_x, 0.0F, -2.0F);
        const std::optional<render::Mat4> occ_prev =
            step.previous_x.has_value()
                ? std::optional<render::Mat4>(translation_mat(*step.previous_x, 0.0F, -2.0F))
                : std::nullopt;
        REQUIRE(
            dev.draw_mesh(quad, occ_model, occ_mat, 1U, render::ShadowCasting::Off, occ_prev).ok());
        REQUIRE(dev.end_frame().ok());
#ifdef SLASH_RENDER_TEST_HOOKS
        if (dev.backend() != render::Backend::Software) {
            if (!out.empty() && step.scale == steps[out.size() - 1U].scale) {
                CHECK(probe.texture_creations == creations);
            }
        }
#endif
        const render::Stats st = dev.stats();
        auto image = dev.read_texture(target);
        REQUIRE(image.ok());
        out.push_back({.image = std::move(image).value(), .stats = st});
#ifdef SLASH_RENDER_TEST_HOOKS
        out.back().created_textures = probe.texture_creations - creations;
#endif
    }
    return out;
}

std::vector<render::Vertex3D> unit_quad(float half_w, float half_h) {
    return {
        {.position = {-half_w, -half_h, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {half_w, -half_h, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {1.0F, 0.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {half_w, half_h, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {1.0F, 1.0F},
         .rgba = {255, 255, 255, 255}},
        {.position = {-half_w, half_h, 0.0F},
         .normal = {0.0F, 0.0F, 1.0F},
         .tangent = {1.0F, 0.0F, 0.0F, 1.0F},
         .uv = {0.0F, 1.0F},
         .rgba = {255, 255, 255, 255}},
    };
}

struct QuadCluster {
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3};
    std::vector<render::ClusterGroupDesc> groups;
    std::vector<render::ClusterDesc> clusters;

    QuadCluster(float half_w, float half_h) : vertices(unit_quad(half_w, half_h)) {
        const float r = std::sqrt((half_w * half_w) + (half_h * half_h));
        groups = {{.center = {0.0F, 0.0F, 0.0F},
                   .radius = r,
                   .error = std::numeric_limits<float>::max()}};
        clusters = {{.first_index = 0,
                     .index_count = 6,
                     .center = {0.0F, 0.0F, 0.0F},
                     .radius = r,
                     .cone_apex = {0.0F, 0.0F, 0.0F},
                     .cone_axis = {0.0F, 0.0F, -1.0F},
                     .cone_cutoff = 1.0F,
                     .refined = -1,
                     .group = 0}};
    }

    [[nodiscard]] render::ClusterMeshDesc desc() const {
        return {.vertices = vertices, .indices = indices, .groups = groups, .clusters = clusters};
    }
};

FrameRun render_cluster_fsr(render::RenderDevice& dev, render::TextureId target,
                            std::uint32_t width, std::uint32_t height, render::MeshId wall,
                            float wall_x, render::ClusterMeshId back_cluster,
                            std::array<float, 4> back_color, render::Color clear,
                            bool enable_culling, bool fsr3 = false) {
    render::Scene3D scene;
    scene.method = render::RenderMethod::ForwardPlus;
    scene.projection = render::perspective(60.0F, 1.0F, 0.5F, 50.0F);
    scene.camera = translation_mat(0.0F, 0.0F, 0.0F);
    scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .sharpness = 0.2F, .fsr3 = fsr3};
    scene.ambient = {0.4F, 0.4F, 0.4F};
    scene.ambient_energy = 1.0F;
    scene.lights.push_back(render::Light3D{.type = render::LightType::Directional,
                                           .color = {1.0F, 1.0F, 1.0F},
                                           .energy = 1.0F,
                                           .direction = {0.0F, 0.0F, -1.0F}});
    const std::array<std::uint32_t, 2> render_sz = detail::fsr2_render_size(scene, width, height);
    const render::ClusterDrawView view{.camera = {0.0F, 0.0F, 0.0F},
                                       .projection = 1.0F,
                                       .height = static_cast<float>(render_sz[1]),
                                       .near = 0.5F,
                                       .threshold = 1.0F,
                                       .scale = 1.0F,
                                       .plane_count = 0,
                                       .cull_back_faces = false,
                                       .enable_culling = enable_culling};
    const render::Mat4 back_model = translation_mat(0.0F, 0.0F, -6.0F);
    REQUIRE(dev.begin_frame({.target = target, .clear = clear, .scene = scene}).ok());
    REQUIRE(dev.draw_mesh(wall, translation_mat(wall_x, 0.0F, -2.0F),
                          unshaded_solid({0.2F, 0.2F, 0.2F, 1.0F}), 1U, render::ShadowCasting::Off)
                .ok());
    REQUIRE(dev.draw_cluster_mesh(back_cluster, back_model, unshaded_solid(back_color), view, 1U,
                                  render::ShadowCasting::Off, back_model)
                .ok());
    REQUIRE(dev.end_frame().ok());
    const render::Stats st = dev.stats();
    auto img = dev.read_texture(target);
    REQUIRE(img.ok());
    return {.image = std::move(img).value(), .stats = st};
}

}

TEST_CASE("FSR 2 runs inside the unified frame graph with aliasing, steady pool, resize, and "
          "multi-target isolation") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        return;
    }
    CAPTURE(render::backend_name(gpu->backend()));
    const auto software = render::create_software_device();
    const render::Mat4 identity = translation_mat(0.0F, 0.0F, 0.0F);
    const render::Mat4 camera_b = translation_mat(0.25F, 0.0F, 0.0F);
    const std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3};
    const auto gpu_quad = gpu->create_mesh(unit_quad(0.5F, 0.5F), indices);
    const auto sw_quad = software->create_mesh(unit_quad(0.5F, 0.5F), indices);
    REQUIRE(gpu_quad.ok());
    REQUIRE(sw_quad.ok());

    const render::Color clear_a{0.03F, 0.04F, 0.12F, 1.0F};
    const std::array<float, 4> color_a{0.95F, 0.15F, 0.1F, 1.0F};
    const render::Color clear_b{0.12F, 0.08F, 0.02F, 1.0F};
    const std::array<float, 4> color_b{0.1F, 0.45F, 0.95F, 1.0F};
    const std::vector<DisocclusionStep> steps_a{
        {.occluder_x = 0.0F, .previous_x = std::nullopt, .scale = 0.5F},
        {.occluder_x = 0.25F, .previous_x = 0.0F, .scale = 0.5F},
        {.occluder_x = 1.6F, .previous_x = 0.25F, .scale = 0.5F},
        {.occluder_x = 1.6F, .previous_x = 1.6F, .scale = 0.5F},
    };
    const std::vector<DisocclusionStep> steps_b{
        {.occluder_x = 0.35F, .previous_x = std::nullopt, .scale = 0.5F},
        {.occluder_x = -0.35F, .previous_x = 0.35F, .scale = 0.5F},
        {.occluder_x = -1.6F, .previous_x = -0.35F, .scale = 0.5F},
    };

    const auto iso_t = gpu->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    const auto sw_t =
        software->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    REQUIRE(iso_t.ok());
    REQUIRE(sw_t.ok());

    const auto iso_a = run_disocclusion(*gpu, gpu_quad.value(), iso_t.value(), 64, 64, identity,
                                        clear_a, color_a, steps_a);
    const auto sw_a = run_disocclusion(*software, sw_quad.value(), sw_t.value(), 64, 64, identity,
                                       clear_a, color_a, steps_a);
    REQUIRE(iso_a.size() == 4);
    REQUIRE(sw_a.size() == 4);

    CHECK(iso_a[0].stats.graph_passes > 0);
    CHECK(iso_a[0].stats.graph_passes + 1U == iso_a[1].stats.graph_passes);
    CHECK(iso_a[0].stats.transient_bytes > 0);
    CHECK(iso_a[0].stats.transient_allocated_bytes < iso_a[0].stats.transient_bytes);
    CHECK(iso_a[0].stats.graph_groups == iso_a[0].stats.graph_passes);
    for (std::size_t f = 1; f < iso_a.size(); ++f) {
        CAPTURE(f);
        CHECK(iso_a[f].stats.graph_passes == iso_a[1].stats.graph_passes);
        CHECK(iso_a[f].stats.graph_groups == iso_a[f].stats.graph_passes);
        CHECK(iso_a[f].stats.graph_culled == 0);
        CHECK(iso_a[f].stats.transient_bytes == iso_a[1].stats.transient_bytes);
        CHECK(iso_a[f].stats.transient_allocated_bytes == iso_a[1].stats.transient_allocated_bytes);
        CHECK(iso_a[f].stats.transient_allocated_bytes < iso_a[f].stats.transient_bytes);
        CHECK(iso_a[f].stats.textures == iso_a[1].stats.textures);
        CHECK(iso_a[f].stats.texture_bytes == iso_a[1].stats.texture_bytes);
        CHECK(iso_a[f].stats.graph_passes == sw_a[f].stats.graph_passes);
        CHECK(iso_a[f].stats.graph_groups == sw_a[f].stats.graph_groups);
        CHECK(iso_a[f].stats.graph_culled == sw_a[f].stats.graph_culled);
    }
    CHECK(red(iso_a[0].image, 32, 32) < 80);
    CHECK(red(iso_a[2].image, 32, 32) > 200);
    CHECK(difference(iso_a[0].image, iso_a[2].image) > 120);
    for (std::size_t f = 0; f < iso_a.size(); ++f) {
        CAPTURE(f);
        CHECK(differing(iso_a[f].image, sw_a[f].image, 3) <= iso_a[f].image.pixels.size() / 50);
        CHECK(difference(iso_a[f].image, sw_a[f].image) <= 24);
    }

    const auto int_a_t =
        gpu->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    const auto int_b_t =
        gpu->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    REQUIRE(int_a_t.ok());
    REQUIRE(int_b_t.ok());
    std::vector<FrameRun> int_a;
    std::vector<FrameRun> int_b;
    for (std::size_t f = 0; f < 3; ++f) {
        int_a.push_back(run_disocclusion(*gpu, gpu_quad.value(), int_a_t.value(), 64, 64, identity,
                                         clear_a, color_a, {steps_a[f]})[0]);
        int_b.push_back(run_disocclusion(*gpu, gpu_quad.value(), int_b_t.value(), 64, 64, camera_b,
                                         clear_b, color_b, {steps_b[f]})[0]);
    }
    for (std::size_t f = 0; f < 3; ++f) {
        CAPTURE(f);
        CHECK(int_a[f].stats.graph_passes == iso_a[f].stats.graph_passes);
#ifdef SLASH_RENDER_TEST_HOOKS
        if (f > 0) {
            CHECK(int_a[f].created_textures == 0U);
            CHECK(int_b[f].created_textures == 0U);
        }
#endif
        CHECK(int_a[f].stats.graph_groups == int_a[f].stats.graph_passes);
        CHECK(difference(int_a[f].image, iso_a[f].image) == 0);
        CHECK(difference(int_a[f].image, int_b[f].image) > 120);
        CHECK(differing(int_a[f].image, sw_a[f].image, 3) <= int_a[f].image.pixels.size() / 50);
        CHECK(difference(int_a[f].image, sw_a[f].image) <= 24);
    }
    CHECK(int_b[0].stats.graph_passes == iso_a[0].stats.graph_passes);
    CHECK(int_b[1].stats.graph_passes == iso_a[1].stats.graph_passes);
    CHECK(int_b[2].stats.graph_passes == iso_a[1].stats.graph_passes);

    const std::vector<DisocclusionStep> scaled_steps{
        {.occluder_x = 0.0F, .previous_x = std::nullopt, .scale = 0.77F},
        {.occluder_x = 0.25F, .previous_x = 0.0F, .scale = 0.77F},
    };
    const auto fresh_77_t =
        gpu->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    const auto sw_77_t =
        software->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    REQUIRE(fresh_77_t.ok());
    REQUIRE(sw_77_t.ok());
    const auto fresh_77 = run_disocclusion(*gpu, gpu_quad.value(), fresh_77_t.value(), 64, 64,
                                           identity, clear_a, color_a, scaled_steps);
    const auto sw_77 = run_disocclusion(*software, sw_quad.value(), sw_77_t.value(), 64, 64,
                                        identity, clear_a, color_a, scaled_steps);
    const auto same_77 = run_disocclusion(*gpu, gpu_quad.value(), int_a_t.value(), 64, 64, identity,
                                          clear_a, color_a, scaled_steps);
    CHECK(same_77[0].stats.graph_passes == iso_a[0].stats.graph_passes);
    CHECK(same_77[0].stats.graph_groups == same_77[0].stats.graph_passes);
    CHECK(same_77[0].stats.transient_allocated_bytes < same_77[0].stats.transient_bytes);
    CHECK(same_77[1].stats.graph_passes == iso_a[1].stats.graph_passes);
    CHECK(same_77[1].stats.transient_allocated_bytes == same_77[0].stats.transient_allocated_bytes);
    CHECK(difference(same_77[0].image, fresh_77[0].image) == 0);
    CHECK(difference(same_77[1].image, fresh_77[1].image) == 0);
    CHECK(differing(same_77[0].image, sw_77[0].image, 3) <= same_77[0].image.pixels.size() / 50);
    CHECK(difference(same_77[0].image, sw_77[0].image) <= 24);

    const auto returned = run_disocclusion(*gpu, gpu_quad.value(), int_a_t.value(), 64, 64,
                                           identity, clear_a, color_a, {steps_a[0]});
    CHECK(returned[0].stats.graph_passes == iso_a[0].stats.graph_passes);
    CHECK(returned[0].stats.graph_groups == returned[0].stats.graph_passes);
    CHECK(returned[0].stats.transient_bytes == iso_a[0].stats.transient_bytes);
    CHECK(returned[0].stats.transient_allocated_bytes == iso_a[0].stats.transient_allocated_bytes);
    CHECK(difference(returned[0].image, iso_a[0].image) == 0);
    CHECK(differing(returned[0].image, sw_a[0].image, 3) <= returned[0].image.pixels.size() / 50);
    CHECK(difference(returned[0].image, sw_a[0].image) <= 24);

    const auto resized =
        gpu->create_texture({.width = 48, .height = 48, .render_target = true}, {});
    const auto sw_resized =
        software->create_texture({.width = 48, .height = 48, .render_target = true}, {});
    REQUIRE(resized.ok());
    REQUIRE(sw_resized.ok());
    const auto sr = run_disocclusion(*gpu, gpu_quad.value(), resized.value(), 48, 48, identity,
                                     clear_a, color_a, {steps_a[0], steps_a[1]});
    const auto sw_sr = run_disocclusion(*software, sw_quad.value(), sw_resized.value(), 48, 48,
                                        identity, clear_a, color_a, {steps_a[0], steps_a[1]});
    CHECK(sr[0].stats.graph_passes == iso_a[0].stats.graph_passes);
    CHECK(sr[1].stats.graph_passes == iso_a[1].stats.graph_passes);
    CHECK(sr[1].stats.graph_groups == sr[1].stats.graph_passes);
    CHECK(sr[1].stats.transient_allocated_bytes < sr[1].stats.transient_bytes);
    CHECK(differing(sr[1].image, sw_sr[1].image, 3) <= sr[1].image.pixels.size() / 50);
    CHECK(difference(sr[1].image, sw_sr[1].image) <= 24);

    gpu->destroy_texture(iso_t.value());
    gpu->destroy_texture(int_a_t.value());
    gpu->destroy_texture(int_b_t.value());
    gpu->destroy_texture(fresh_77_t.value());
    gpu->destroy_texture(resized.value());
    gpu->destroy_mesh(gpu_quad.value());
    software->destroy_texture(sw_t.value());
    software->destroy_texture(sw_77_t.value());
    software->destroy_texture(sw_resized.value());
    software->destroy_mesh(sw_quad.value());
}

TEST_CASE("FSR 2 isolates HZB disocclusion history across interleaved targets") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        return;
    }
    CAPTURE(render::backend_name(gpu->backend()));
    const auto software = render::create_software_device();
    const QuadCluster back(0.8F, 0.8F);
    const QuadCluster front(4.0F, 4.0F);
    const auto gpu_wall = gpu->create_mesh(front.vertices, front.indices);
    const auto gpu_back = gpu->create_cluster_mesh(back.desc());
    const auto sw_wall = software->create_mesh(front.vertices, front.indices);
    const auto sw_back = software->create_cluster_mesh(back.desc());
    REQUIRE(gpu_wall.ok());
    REQUIRE(gpu_back.ok());
    REQUIRE(sw_wall.ok());
    REQUIRE(sw_back.ok());

    const render::Color clear_a{0.02F, 0.03F, 0.08F, 1.0F};
    const std::array<float, 4> color_a{0.92F, 0.1F, 0.1F, 1.0F};
    const render::Color clear_b{0.08F, 0.05F, 0.02F, 1.0F};
    const std::array<float, 4> color_b{0.1F, 0.5F, 0.95F, 1.0F};
    const std::array<float, 3> walls_a{0.0F, 0.0F, 10.0F};
    const std::array<float, 3> walls_b{10.0F, 0.0F, 10.0F};

    const auto iso_a_t =
        gpu->create_texture({.width = 65, .height = 49, .render_target = true}, {});
    const auto ref_a_t =
        gpu->create_texture({.width = 65, .height = 49, .render_target = true}, {});
    const auto int_a_t =
        gpu->create_texture({.width = 65, .height = 49, .render_target = true}, {});
    const auto int_b_t =
        gpu->create_texture({.width = 65, .height = 49, .render_target = true}, {});
    const auto iso_b_t =
        gpu->create_texture({.width = 65, .height = 49, .render_target = true}, {});
    const auto sw_a_t =
        software->create_texture({.width = 65, .height = 49, .render_target = true}, {});
    REQUIRE(iso_a_t.ok());
    REQUIRE(ref_a_t.ok());
    REQUIRE(int_a_t.ok());
    REQUIRE(int_b_t.ok());
    REQUIRE(iso_b_t.ok());
    REQUIRE(sw_a_t.ok());

    std::vector<FrameRun> iso_a;
    std::vector<FrameRun> ref_a;
    std::vector<FrameRun> iso_b;
    std::vector<FrameRun> sw_a;
    for (std::size_t f = 0; f < 3; ++f) {
        iso_a.push_back(render_cluster_fsr(*gpu, iso_a_t.value(), 65, 49, gpu_wall.value(),
                                           walls_a[f], gpu_back.value(), color_a, clear_a, true));
        ref_a.push_back(render_cluster_fsr(*gpu, ref_a_t.value(), 65, 49, gpu_wall.value(),
                                           walls_a[f], gpu_back.value(), color_a, clear_a, false));
        iso_b.push_back(render_cluster_fsr(*gpu, iso_b_t.value(), 65, 49, gpu_wall.value(),
                                           walls_b[f], gpu_back.value(), color_b, clear_b, true));
        sw_a.push_back(render_cluster_fsr(*software, sw_a_t.value(), 65, 49, sw_wall.value(),
                                          walls_a[f], sw_back.value(), color_a, clear_a, true));
    }

    std::vector<FrameRun> int_a;
    std::vector<FrameRun> int_b;
    for (std::size_t f = 0; f < 3; ++f) {
        int_a.push_back(render_cluster_fsr(*gpu, int_a_t.value(), 65, 49, gpu_wall.value(),
                                           walls_a[f], gpu_back.value(), color_a, clear_a, true));
        int_b.push_back(render_cluster_fsr(*gpu, int_b_t.value(), 65, 49, gpu_wall.value(),
                                           walls_b[f], gpu_back.value(), color_b, clear_b, true));
    }

    CHECK(red(iso_a[0].image, 32, 24) < 80);
    CHECK(red(iso_a[2].image, 32, 24) > 150);
    for (std::size_t f = 0; f < 3; ++f) {
        CAPTURE(f);
        CHECK(difference(iso_a[f].image, ref_a[f].image) == 0);
        CHECK(difference(int_a[f].image, iso_a[f].image) == 0);
        CHECK(difference(int_b[f].image, iso_b[f].image) == 0);
        CHECK(int_a[f].stats.graph_groups == int_a[f].stats.graph_passes);
        CHECK(int_a[f].stats.graph_culled == 0);
        CHECK(int_a[f].stats.transient_allocated_bytes < int_a[f].stats.transient_bytes);
        CHECK(differing(int_a[f].image, sw_a[f].image, 3) <= int_a[f].image.pixels.size() / 50);
        CHECK(difference(int_a[f].image, sw_a[f].image) <= 24);
    }
    CHECK(differing_pixels(int_a[2].image, int_b[2].image, 16) > 200);

    gpu->destroy_texture(iso_a_t.value());
    gpu->destroy_texture(ref_a_t.value());
    gpu->destroy_texture(int_a_t.value());
    gpu->destroy_texture(int_b_t.value());
    gpu->destroy_texture(iso_b_t.value());
    gpu->destroy_cluster_mesh(gpu_back.value());
    gpu->destroy_mesh(gpu_wall.value());
    software->destroy_texture(sw_a_t.value());
    software->destroy_cluster_mesh(sw_back.value());
    software->destroy_mesh(sw_wall.value());
}
