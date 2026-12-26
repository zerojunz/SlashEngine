#include "../engine/render/src/fsr2.hpp"
#include "../engine/render/src/fsr3.hpp"
#include "upscale_square.hpp"

#include "slash/render/device.hpp"
#include "slash/render/image.hpp"
#include "slash/render/mesh.hpp"
#include "slash/render/upscaler.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace render = slash::render;
namespace detail = render::detail;
using render::Image;
using namespace slash::test::upscale;

namespace {

const render::Fsr2Scaling kFsr3{.scale = 0.5F, .sharpness = 0.2F, .fsr3 = true};

}

TEST_CASE("FSR 3 is a scaling mode that runs where FSR 2 does") {
    CHECK(render::scaling_mode_problem("fsr3").empty());
    const auto software = render::create_software_device();
    render::Scaling scaling{.mode = "fsr3", .scale = 0.5F, .fsr_sharpness = 0.2F, .upscaler = {}};
    CHECK(render::uses_fsr2(scaling, render::RenderMethod::ForwardPlus, *software));
    CHECK_FALSE(render::uses_fsr2(scaling, render::RenderMethod::Compatibility, *software));
    CHECK(render::choose_upscaler(scaling, *software) == "bilinear");
    scaling.scale = 1.0F;
    CHECK_FALSE(render::uses_fsr2(scaling, render::RenderMethod::ForwardPlus, *software));
    CHECK(render::choose_upscaler(scaling, *software).empty());

    render::Scene3D scene;
    scene.fsr2 = kFsr3;
    CHECK(detail::uses_fsr2(scene));
    CHECK(detail::uses_fsr3(scene));
    scene.fsr2->fsr3 = false;
    CHECK_FALSE(detail::uses_fsr3(scene));

    CHECK(detail::fsr3_half_size(1478, 831) == std::array<std::uint32_t, 2>{739, 415});
    CHECK(detail::fsr3_half_size(1, 1) == std::array<std::uint32_t, 2>{1, 1});
    CHECK(detail::fsr3_level_size(1478, 831, 2) == std::array<std::uint32_t, 2>{184, 103});
    CHECK(detail::fsr3_level_size(4, 4, 2) == std::array<std::uint32_t, 2>{1, 1});

    const detail::Fsr2Frame frame{.render_width = 64,
                                  .render_height = 32,
                                  .display_width = 128,
                                  .display_height = 64,
                                  .jitter = {0.5F / 64.0F, -0.25F / 32.0F},
                                  .projection = render::perspective(60.0F, 2.0F, 0.1F, 100.0F)};
    const detail::Fsr3Uniforms uniforms =
        detail::fsr3_uniforms(frame, {-0.25F / 64.0F, 0.5F / 32.0F});
    const detail::Fsr2Uniforms fsr2 = detail::fsr2_uniforms(frame);
    CHECK(uniforms.fsr2.sizes == fsr2.sizes);
    CHECK(uniforms.fsr2.jitter_scale == fsr2.jitter_scale);
    CHECK(uniforms.fsr2.view_depth == fsr2.view_depth);
    CHECK(uniforms.previous[0] == doctest::Approx(-0.125F));
    CHECK(uniforms.previous[1] == doctest::Approx(-0.25F));
}

TEST_CASE("the clustered renderer's FSR 3 rebuilds a still square's edges at the full size over "
          "its frames") {
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image taa = draw_square(*device, {.fsr2 = std::nullopt, .taa = true, .frames = 32});
        const Image plain = draw_square(*device, {.fsr2 = std::nullopt, .frames = 32});
        const Image first = draw_square(*device, {.fsr2 = kFsr3});
        const Image upscaled = draw_square(*device, {.fsr2 = kFsr3, .frames = 32});
        CHECK(red(upscaled, 16, 16) > 250);
        CHECK(red(upscaled, 1, 1) == red(plain, 1, 1));
        CHECK(blended(upscaled) > 20);
        CHECK(differing(upscaled, taa, 40) < differing(first, taa, 40));
        CHECK(differing(upscaled, taa, 60) < 300);
        CHECK(difference(upscaled, draw_square(*device, {.frames = 32})) > 0);
        CHECK(difference(
                  draw_square(*device, {.fsr2 = render::Fsr2Scaling{.scale = 1.0F, .fsr3 = true},
                                        .frames = 3}),
                  draw_square(*device, {.fsr2 = std::nullopt, .frames = 3})) == 0);
    }
}

TEST_CASE("the clustered renderer's FSR 3 follows moving meshes, a moving camera and the sky") {
    for (auto& device : forward_devices()) {
        CAPTURE(render::backend_name(device->backend()));
        const Image still = draw_square(*device, {.fsr2 = kFsr3, .frames = 32});
        const Image moved = draw_square(*device, {.fsr2 = kFsr3, .frames = 32, .step = 0.07F});
        CHECK(red(moved, 16, 16) > 250);
        CHECK(blended(moved) > 20);
        CHECK(differing(moved, still, 60) < 200);
        const Image panned = draw_square(*device, {.fsr2 = kFsr3, .frames = 32, .turn = 0.05F});
        const Image taa_panned =
            draw_square(*device, {.fsr2 = std::nullopt, .taa = true, .frames = 32, .turn = 0.05F});
        CHECK(blended(panned) > 20);
        CHECK(differing(panned, taa_panned, 60) < 300);
        const Image plain = draw_square(
            *device, {.fsr2 = std::nullopt, .frames = 16, .perspective = true, .sky = true});
        const Image first = draw_square(*device, {.fsr2 = kFsr3, .perspective = true, .sky = true});
        const Image still_sky =
            draw_square(*device, {.fsr2 = kFsr3, .frames = 16, .perspective = true, .sky = true});
        const Image turned = draw_square(
            *device, {.fsr2 = kFsr3, .frames = 16, .perspective = true, .yaw = 0.03F, .sky = true});
        CHECK(differing(turned, plain, 40) < differing(first, plain, 40) * 3 / 4);
        CHECK(differing(turned, still_sky, 40) < 700);
    }
}

TEST_CASE("GPUs draw FSR 3 as the software device does") {
    auto gpu = slash::test::gpu_device();
    if (gpu == nullptr) {
        MESSAGE("no GPU backend; skipped");
        return;
    }
    const auto software = render::create_software_device();
    const std::vector<Square> squares{
        {.fsr2 = kFsr3},
        {.fsr2 = kFsr3, .frames = 2},
        {.fsr2 = kFsr3, .frames = 16},
        {.fsr2 = render::Fsr2Scaling{.scale = 0.5F, .sharpness = 2.0F, .fsr3 = true}, .frames = 8},
        {.fsr2 = kFsr3, .frames = 12, .step = 0.07F},
        {.fsr2 = kFsr3, .frames = 12, .turn = 0.05F},
        {.fsr2 = render::Fsr2Scaling{.scale = 0.77F, .sharpness = 0.0F, .fsr3 = true},
         .frames = 8,
         .perspective = true},
        {.fsr2 = kFsr3, .frames = 10, .perspective = true, .yaw = 0.03F, .sky = true},
    };
    for (std::size_t i = 0; i < squares.size(); ++i) {
        CAPTURE(i);
        const Image expected = draw_square(*software, squares[i]);
        const Image drawn = draw_square(*gpu, squares[i]);
        CHECK(differing(drawn, expected, 3) <= drawn.pixels.size() / 50);
        CHECK(difference(drawn, expected) <= 24);
    }
}

TEST_CASE("FSR 3 runs inside the unified frame graph with aliasing, steady pool, resize, and "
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
        scene.fsr2 = kFsr3;
        scene.lights.push_back(render::Light3D{.type = render::LightType::Directional,
                                               .color = {1.0F, 1.0F, 1.0F},
                                               .energy = 1.0F,
                                               .direction = {0.0F, 0.0F, -1.0F}});
        render::Material3D mat;
        mat.albedo = {0.2F, 0.8F, 0.3F, 1.0F};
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
