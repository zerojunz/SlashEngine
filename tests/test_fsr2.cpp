#include "../engine/render/src/fsr2.hpp"
#include "../engine/render/src/taa.hpp"
#include "upscale_square.hpp"

#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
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
    CHECK(detail::uses_motion_vectors(scene));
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

TEST_CASE("FSR 2 runs inside the unified frame graph with aliasing, steady pool, resize, and "
          "multi-target isolation") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        return;
    }
    CAPTURE(render::backend_name(gpu->backend()));
    const auto software = render::create_software_device();
    const render::Mat4 identity{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    const auto make_translation = [identity](float x, float y, float z) {
        render::Mat4 m = identity;
        m[12] = x;
        m[13] = y;
        m[14] = z;
        return m;
    };
    const auto run_sequence = [&](render::RenderDevice& dev, std::uint32_t width,
                                  std::uint32_t height, std::size_t frames,
                                  const render::Mat4& cam_transform, render::TextureId target) {
        const std::vector<render::Vertex3D> verts{
            {.position = {-0.5F, -0.5F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {0.0F, 0.0F}},
            {.position = {0.5F, -0.5F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {1.0F, 0.0F}},
            {.position = {0.5F, 0.5F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {1.0F, 1.0F}},
            {.position = {-0.5F, 0.5F, 0.0F}, .normal = {0.0F, 0.0F, 1.0F}, .uv = {0.0F, 1.0F}},
        };
        const std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3};
        const auto mesh = dev.create_mesh(verts, indices);
        REQUIRE(mesh.ok());
        render::Scene3D scene;
        scene.method = render::RenderMethod::ForwardPlus;
        scene.camera = cam_transform;
        scene.projection = render::orthogonal(
            1.0F, static_cast<float>(width) / static_cast<float>(height), 0.1F, 10.0F);
        scene.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .sharpness = 0.2F};
        scene.lights.push_back(render::Light3D{.type = render::LightType::Directional,
                                               .color = {1.0F, 1.0F, 1.0F},
                                               .energy = 1.0F,
                                               .direction = {0.0F, 0.0F, -1.0F}});
        render::Material3D mat;
        mat.albedo = {0.9F, 0.2F, 0.1F, 1.0F};
        mat.unshaded = true;
        mat.cull = render::CullMode::Disabled;
        std::vector<render::Stats> out;
        for (std::size_t f = 0; f < frames; ++f) {
            REQUIRE(dev.begin_frame(
                           {.target = target, .clear = {0.0F, 0.0F, 0.0F, 1.0F}, .scene = scene})
                        .ok());
            REQUIRE(dev.draw_mesh(mesh.value(), make_translation(0.0F, 0.0F, -2.0F), mat).ok());
            REQUIRE(dev.end_frame().ok());
            out.push_back(dev.stats());
        }
        dev.destroy_mesh(mesh.value());
        return out;
    };
    const auto t1 = gpu->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    const auto t2 = gpu->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    const auto sw_t =
        software->create_texture({.width = 64, .height = 64, .render_target = true}, {});
    REQUIRE(t1.ok());
    REQUIRE(t2.ok());
    REQUIRE(sw_t.ok());
    const auto s1 = run_sequence(*gpu, 64, 64, 3, identity, t1.value());
    const auto s_sw = run_sequence(*software, 64, 64, 3, identity, sw_t.value());
    CHECK(s1[0].graph_passes > 0);
    CHECK(s1[0].transient_bytes > 0);
    CHECK(s1[0].transient_allocated_bytes < s1[0].transient_bytes);
    CHECK(s1[2].transient_allocated_bytes == s1[1].transient_allocated_bytes);
    CHECK(s1[2].graph_passes == s_sw[2].graph_passes);
    CHECK(s1[2].graph_culled == 0);
    const auto s2 = run_sequence(*gpu, 64, 64, 2, make_translation(0.25F, 0.0F, 0.0F), t2.value());
    CHECK(s2[1].graph_passes == s1[1].graph_passes);
    const auto img1 = gpu->read_texture(t1.value());
    const auto img2 = gpu->read_texture(t2.value());
    REQUIRE(img1.ok());
    REQUIRE(img2.ok());
    CHECK(difference(img1.value(), img2.value()) > 0);
    const auto resized =
        gpu->create_texture({.width = 48, .height = 48, .render_target = true}, {});
    REQUIRE(resized.ok());
    const auto sr = run_sequence(*gpu, 48, 48, 2, identity, resized.value());
    CHECK(sr[1].graph_passes == s1[1].graph_passes);
    CHECK(sr[1].transient_allocated_bytes < sr[1].transient_bytes);
    gpu->destroy_texture(t1.value());
    gpu->destroy_texture(t2.value());
    gpu->destroy_texture(resized.value());
    software->destroy_texture(sw_t.value());
}
